// =============================================================================
// SYNWAVE - include/synwave/recorder.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "synwave/audio_codec.hpp"

namespace synwave::media::record {

// The recorder of what goes on the air: audio, ETI and EDI in segments, one folder a day, with alarm marks, retention, a
// quota and a free-space floor. It never fills the disk: the oldest goes first, marked segments last, and when nothing
// can go the recording stops and says so. Audio is compressed (Opus by default) and falls back to WAV. Time (Unix milliseconds, UTC) and free space come from the caller, so both can
// be simulated. See docs/RECORDER.md.

enum class Kind { Audio16, AudioFloat, Eti, Edi };

using codec::AudioCodec;

struct Stream {
    std::string name;  // letters, digits, '-'
    Kind kind = Kind::Edi;
    std::uint32_t rate_hz = 48000;  // audio only, two channels
};

struct Settings {
    std::string directory;
    std::uint32_t segment_s = 60;
    std::uint32_t retention_days = 30;
    std::uint32_t marked_retention_days = 90;
    std::uint64_t max_bytes = 32768ULL << 20;
    std::uint64_t min_free_bytes = 512ULL << 20;
    std::uint32_t mark_before_s = 60;  // a mark protects what was recorded this long before and after it
    std::uint32_t mark_after_s = 60;
    AudioCodec audio_codec = AudioCodec::Opus;
    std::uint32_t audio_bitrate_kbps = 96;  // Opus only
};

struct Segment {
    std::string day;
    std::string file;  // name inside the day folder
    std::string stream;
    std::int64_t start_ms = 0;
    std::int64_t end_ms = 0;
    std::uint64_t bytes = 0;
    bool complete = true;  // false: cut by a power loss or a kill; its end is not known
};

struct Mark {
    std::int64_t t_ms = 0;
    std::string source;
    std::string text;
};

using FreeSpace = std::function<std::uint64_t(const std::string&)>;
// Whether a codec can be used here; a test can say no.
using CodecCheck = std::function<bool(AudioCodec)>;

inline std::uint64_t real_free_space(const std::string& directory) {
    std::error_code error;
    const auto space = std::filesystem::space(directory, error);
    return error ? 0 : static_cast<std::uint64_t>(space.available);
}

// "YYYY-MM-DD" in UTC (the civil-from-days algorithm of Howard Hinnant, public domain).
inline std::string day_of(std::int64_t ms) {
    std::int64_t days = ms / 86400000 - (ms % 86400000 < 0 ? 1 : 0);
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const std::int64_t doe = days - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const std::int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;
    char text[48];
    std::snprintf(text, sizeof text, "%04lld-%02lld-%02lld", static_cast<long long>(yoe + era * 400 + (month <= 2 ? 1 : 0)),
                  static_cast<long long>(month), static_cast<long long>(day));
    return text;
}

// Text that can stand in a JSON string and in one line: quotes, backslashes and control characters become blanks.
inline std::string clean_text(const std::string& value, std::size_t limit = 120) {
    std::string out;
    for (const char c : value.substr(0, limit)) {
        out += c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7F ? ' ' : c;
    }
    return out;
}

inline bool safe_name(const std::string& name) {
    return !name.empty() && name.size() <= 40 &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == std::string::npos;
}

class Recorder {
public:
    static constexpr std::size_t kMarkLimit = 5000;

    static constexpr std::size_t kStartRoom = 256;  // the headers of a compressed file

    explicit Recorder(const Settings& settings, FreeSpace free_space = real_free_space, const CodecCheck& usable = codec::available)
        : settings_(settings), free_space_(std::move(free_space)), codec_(settings.audio_codec) {
        if (codec_ != AudioCodec::Wav && !usable(codec_)) {
            warning_ = std::string("cannot record as ") + codec::name(codec_) + ": install " + codec::package(codec_) +
                       "; audio is recorded as WAV, which fills the quota many times faster";
            codec_ = AudioCodec::Wav;
        }
    }

    // How new audio segments are written; WAV when the codec asked for cannot be used.
    AudioCodec codec() const { return codec_; }
    bool fallback() const { return codec_ != settings_.audio_codec || !warning_.empty(); }
    // Empty, or why audio is not recorded as asked.
    const std::string& warning() const { return warning_; }

    // Makes the folder and reads what is in it. An empty string on success.
    std::string open(const std::vector<Stream>& streams) {
        for (const Stream& one : streams) {
            if (!safe_name(one.name)) {
                return "bad stream name";
            }
            open_.push_back({one, {}, {}, 0, false, nullptr, 0});
        }
        std::error_code error;
        std::filesystem::create_directories(settings_.directory, error);
        if (error || !std::filesystem::is_directory(settings_.directory)) {
            return "cannot use " + settings_.directory;
        }
        scan();
        return std::string();
    }

    ~Recorder() { close(); }
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    // Appends bytes to the stream. False when they were dropped (no space, or the disk refused them).
    bool write(std::size_t index, const std::uint8_t* data, std::size_t size, std::int64_t now_ms) {
        if (index >= open_.size() || size == 0) {
            return false;
        }
        Open& one = open_[index];
        if (one.running &&
            (now_ms < one.segment.start_ms || now_ms - one.segment.start_ms >= static_cast<std::int64_t>(settings_.segment_s) * 1000 ||
             day_of(now_ms) != one.segment.day)) {
            finish(one);
        }
        const bool compressed = one.running ? one.encoder != nullptr : is_audio(one.stream.kind) && codec_ != AudioCodec::Wav;
        if (!make_room(!compressed ? size + 44 : one.running ? 0 : kStartRoom, now_ms)) {
            stopped_ = true;
            dropped_ += size;
            return false;
        }
        if (!one.running && !start(one, now_ms)) {
            ++errors_;
            dropped_ += size;
            return false;
        }
        if (one.encoder) {
            return write_encoded(one, data, size, now_ms);
        }
        stopped_ = false;
        one.out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        one.data_bytes += size;
        one.segment.bytes += size;
        total_ += size;
        one.segment.end_ms = now_ms;
        if (is_audio(one.stream.kind)) {
            header(one);
        }
        one.out.flush();
        if (!one.out) {
            ++errors_;
            finish(one);
            return false;
        }
        return true;
    }

    // Closes a segment whose time is over, also when its stream went quiet.
    void roll(std::int64_t now_ms) {
        for (Open& one : open_) {
            if (one.running && now_ms - one.segment.start_ms >= static_cast<std::int64_t>(settings_.segment_s) * 1000) {
                finish(one);
            }
        }
    }

    // Closes the open segments; the next write starts new ones.
    void close() {
        for (Open& one : open_) {
            finish(one);
        }
    }

    // An alarm mark: it is kept and protects the recordings around it.
    bool mark(std::int64_t t_ms, const std::string& source, const std::string& text) {
        if (marks_.size() >= kMarkLimit) {
            marks_.erase(marks_.begin());
        }
        marks_.push_back({t_ms, clean_text(source, 40), clean_text(text)});
        return save_marks();
    }

    // Removes what is past its retention. Called by write() when it needs room; a service also calls it once a minute.
    void prune(std::int64_t now_ms) {
        for (std::size_t i = 0; i < closed_.size();) {
            const Segment& s = closed_[i];
            const std::int64_t days = marked(s) ? settings_.marked_retention_days : settings_.retention_days;
            if (now_ms - s.end_ms > days * 86400000LL) {
                remove(i);
            } else {
                ++i;
            }
        }
        const std::int64_t keep = static_cast<std::int64_t>(std::max(settings_.retention_days, settings_.marked_retention_days)) * 86400000LL;
        const auto old = std::remove_if(marks_.begin(), marks_.end(), [&](const Mark& m) { return now_ms - m.t_ms > keep; });
        if (old != marks_.end()) {
            marks_.erase(old, marks_.end());
            save_marks();
        }
    }

    // Closed and open segments that overlap the interval, oldest first; an empty stream name means all of them.
    std::vector<Segment> list(std::int64_t from_ms, std::int64_t to_ms, const std::string& stream = {}) const {
        std::vector<Segment> out;
        const auto take = [&](const Segment& s) {
            if (s.start_ms <= to_ms && s.end_ms >= from_ms && (stream.empty() || s.stream == stream)) {
                out.push_back(s);
            }
        };
        for (const Segment& s : closed_) {
            take(s);
        }
        for (const Open& one : open_) {
            if (one.running) {
                take(one.segment);
            }
        }
        std::sort(out.begin(), out.end(), [](const Segment& a, const Segment& b) { return a.start_ms < b.start_ms; });
        return out;
    }

    bool marked(const Segment& s) const {
        const std::int64_t before = static_cast<std::int64_t>(settings_.mark_before_s) * 1000;
        const std::int64_t after = static_cast<std::int64_t>(settings_.mark_after_s) * 1000;
        return std::any_of(marks_.begin(), marks_.end(),
                           [&](const Mark& m) { return s.start_ms <= m.t_ms + after && s.end_ms >= m.t_ms - before; });
    }

    // Copies the closed segments of an interval and a manifest to export/<name>. An empty string on success. An export
    // counts in the quota and is the first thing removed when room is needed.
    std::string export_range(std::int64_t from_ms, std::int64_t to_ms, const std::string& stream, const std::string& name) {
        if (!safe_name(name)) {
            return "bad name";
        }
        const std::filesystem::path target = root() / "export" / name;
        std::error_code error;
        if (std::filesystem::exists(target, error)) {
            return "that name exists";
        }
        std::vector<Segment> chosen;
        std::uint64_t need = 0;
        for (const Segment& s : closed_) {
            if (s.start_ms <= to_ms && s.end_ms >= from_ms && (stream.empty() || s.stream == stream)) {
                chosen.push_back(s);
                need += s.bytes;
            }
        }
        if (chosen.empty()) {
            return "nothing recorded there";
        }
        if (total_ + need > settings_.max_bytes || free_space_(settings_.directory) < need + settings_.min_free_bytes) {
            return "not enough room";
        }
        std::filesystem::create_directories(target, error);
        std::ostringstream manifest;
        manifest << "{\"v\":1,\"from_ms\":" << from_ms << ",\"to_ms\":" << to_ms << ",\"segments\":[";
        for (std::size_t i = 0; i < chosen.size() && !error; ++i) {
            const std::string file = chosen[i].day + "_" + chosen[i].file;
            std::filesystem::copy_file(root() / chosen[i].day / chosen[i].file, target / file, error);
            total_ += error ? 0 : chosen[i].bytes;
            manifest << (i == 0 ? "" : ",") << json(chosen[i], file);
        }
        manifest << "],\"marks\":[";
        bool first = true;
        for (const Mark& m : marks_) {
            if (m.t_ms >= from_ms && m.t_ms <= to_ms) {
                manifest << (first ? "" : ",") << json(m);
                first = false;
            }
        }
        manifest << "]}\n";
        std::ofstream out(target / "manifest.json", std::ios::binary);
        out << manifest.str();
        out.flush();
        if (error || !out) {
            std::filesystem::remove_all(target, error);
            scan_total();
            return "the copy failed";
        }
        return std::string();
    }

    std::string json(const Segment& s, const std::string& file = {}) const {
        return "{\"file\":\"" + (file.empty() ? s.day + "/" + s.file : file) + "\",\"stream\":\"" + s.stream +
               "\",\"start_ms\":" + std::to_string(s.start_ms) + ",\"end_ms\":" + std::to_string(s.end_ms) +
               ",\"bytes\":" + std::to_string(s.bytes) + ",\"complete\":" + (s.complete ? "true" : "false") +
               ",\"marked\":" + (marked(s) ? "true" : "false") + "}";
    }

    static std::string json(const Mark& m) {
        return "{\"t_ms\":" + std::to_string(m.t_ms) + ",\"source\":\"" + m.source + "\",\"text\":\"" + m.text + "\"}";
    }

    const std::vector<Mark>& marks() const { return marks_; }
    std::uint64_t total_bytes() const { return total_; }
    std::uint64_t dropped_bytes() const { return dropped_; }
    std::size_t errors() const { return errors_; }
    // True while nothing can be written because there is no room and nothing left to remove.
    bool stopped() const { return stopped_; }

private:
    struct Open {
        Stream stream;
        Segment segment;
        std::ofstream out;
        std::uint64_t data_bytes = 0;
        bool running = false;
        std::unique_ptr<codec::Encoder> encoder;  // null: the bytes go to the file as they come
        std::uint64_t unwritten = 0;             // input held by the encoder
    };

    // Feeds the encoder and writes what it has ready (with Opus, a page a second).
    bool write_encoded(Open& one, const std::uint8_t* data, std::size_t size, std::int64_t now_ms) {
        codec::Bytes ready;
        one.encoder->encode(data, size, ready);
        one.unwritten += size;
        one.segment.end_ms = now_ms;
        if (ready.empty()) {
            return true;
        }
        if (!make_room(ready.size(), now_ms)) {
            stopped_ = true;
            dropped_ += one.unwritten;
            one.unwritten = 0;
            return false;
        }
        stopped_ = false;
        one.unwritten = 0;
        append(one, ready);
        if (!one.out) {
            ++errors_;
            finish(one);
            return false;
        }
        return true;
    }

    void append(Open& one, const codec::Bytes& bytes) {
        one.out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        one.out.flush();
        one.segment.bytes += bytes.size();
        total_ += bytes.size();
    }

    static bool is_audio(Kind kind) { return kind == Kind::Audio16 || kind == Kind::AudioFloat; }

    std::filesystem::path root() const { return std::filesystem::path(settings_.directory); }

    // A WAV header with the sizes so far, so that a cut file still plays up to its last whole second or so.
    void header(Open& one) {
        const bool real = one.stream.kind == Kind::AudioFloat;
        const std::uint32_t bytes = real ? 4 : 2;
        std::string h = "RIFF";
        const auto put = [&h](std::uint64_t value, int size) {
            for (int i = 0; i < size; ++i) {
                h += static_cast<char>((value >> (8 * i)) & 0xFFU);
            }
        };
        put(36 + one.data_bytes, 4);
        h += "WAVEfmt ";
        put(16, 4);
        put(real ? 3 : 1, 2);
        put(2, 2);
        put(one.stream.rate_hz, 4);
        put(static_cast<std::uint64_t>(one.stream.rate_hz) * 2 * bytes, 4);
        put(2 * bytes, 2);
        put(8 * bytes, 2);
        h += "data";
        put(one.data_bytes, 4);
        const auto end = one.out.tellp();
        one.out.seekp(0);
        one.out.write(h.data(), static_cast<std::streamsize>(h.size()));
        if (end > static_cast<std::streamoff>(h.size())) {
            one.out.seekp(end);
        }
    }

    bool start(Open& one, std::int64_t now_ms) {
        Segment s;
        s.day = day_of(now_ms);
        s.stream = one.stream.name;
        s.start_ms = s.end_ms = now_ms;
        std::error_code error;
        std::filesystem::create_directories(root() / s.day, error);
        codec::Bytes header_bytes;
        one.encoder.reset();
        if (is_audio(one.stream.kind) && codec_ != AudioCodec::Wav) {
            one.encoder = codec::make(codec_, one.stream.rate_hz, one.stream.kind == Kind::AudioFloat, settings_.audio_bitrate_kbps,
                                      static_cast<std::uint32_t>(now_ms), header_bytes);
            if (!one.encoder) {
                warning_ = std::string("cannot record as ") + codec::name(codec_) + " at this sample rate; audio is recorded as WAV";
            }
        }
        const char* extension = one.encoder                 ? codec::extension(codec_)
                                : is_audio(one.stream.kind) ? ".wav"
                                : one.stream.kind == Kind::Eti ? ".eti"
                                                               : ".edi";
        // Never over an older file, also when the clock went back.
        for (int n = 0;; ++n) {
            s.file = std::to_string(now_ms) + (n == 0 ? std::string() : "." + std::to_string(n)) + "_" + s.stream + extension;
            if (!std::filesystem::exists(root() / s.day / s.file, error)) {
                break;
            }
        }
        one.out.clear();
        one.out.open(root() / s.day / s.file, std::ios::binary | std::ios::trunc);
        if (!one.out) {
            one.encoder.reset();
            return false;
        }
        one.segment = s;
        one.data_bytes = 0;
        one.unwritten = 0;
        one.running = true;
        if (one.encoder) {
            append(one, header_bytes);
        } else if (is_audio(one.stream.kind)) {
            header(one);
            one.segment.bytes = 44;
            total_ += 44;
        }
        return true;
    }

    void finish(Open& one) {
        if (!one.running) {
            return;
        }
        if (one.encoder) {
            codec::Bytes tail;
            one.encoder->finish(tail);
            // Room is made for the end of the file as for the rest; without it the file still plays.
            if (one.out && make_room(tail.size(), one.segment.end_ms)) {
                append(one, tail);
            } else {
                dropped_ += one.unwritten;
            }
            one.unwritten = 0;
        }
        one.out.close();
        one.running = false;
        if (one.encoder) {
            one.encoder->seal(root() / one.segment.day / one.segment.file);
            one.encoder.reset();
        }
        std::ofstream index(root() / one.segment.day / "index.jsonl", std::ios::binary | std::ios::app);
        index << one.segment.file << ' ' << one.segment.end_ms << '\n';
        closed_.push_back(one.segment);
    }

    void remove(std::size_t i) {
        std::error_code error;
        const Segment s = closed_[i];
        std::filesystem::remove(root() / s.day / s.file, error);
        total_ -= std::min(total_, s.bytes);
        closed_.erase(closed_.begin() + static_cast<std::ptrdiff_t>(i));
        if (std::none_of(closed_.begin(), closed_.end(), [&](const Segment& o) { return o.day == s.day; }) &&
            std::none_of(open_.begin(), open_.end(), [&](const Open& o) { return o.running && o.segment.day == s.day; })) {
            std::filesystem::remove(root() / s.day / "index.jsonl", error);
            std::filesystem::remove(root() / s.day, error);  // only when it is empty
        }
    }

    bool fits(std::size_t size) const {
        return total_ + size <= settings_.max_bytes && free_space_(settings_.directory) >= settings_.min_free_bytes + size;
    }

    bool make_room(std::size_t size, std::int64_t now_ms) {
        if (fits(size)) {
            return true;
        }
        std::error_code error;
        if (std::filesystem::remove_all(root() / "export", error) > 0) {
            scan_total();
        }
        prune(now_ms);
        for (const bool protected_too : {false, true}) {
            while (!fits(size)) {
                std::size_t oldest = closed_.size();
                for (std::size_t i = 0; i < closed_.size(); ++i) {
                    if ((oldest == closed_.size() || closed_[i].start_ms < closed_[oldest].start_ms) &&
                        (protected_too || !marked(closed_[i]))) {
                        oldest = i;
                    }
                }
                if (oldest == closed_.size()) {
                    break;
                }
                remove(oldest);
            }
        }
        return fits(size);
    }

    bool save_marks() {
        const std::filesystem::path part = root() / "marks.part";
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            for (const Mark& m : marks_) {
                out << m.t_ms << '\t' << m.source << '\t' << m.text << '\n';
            }
            out.flush();
            if (!out) {
                ++errors_;
                return false;
            }
        }
        std::error_code error;
        std::filesystem::rename(part, root() / "marks.txt", error);
        return !error;
    }

    void scan_total() {
        total_ = 0;
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator it(root(), error), end; !error && it != end; it.increment(error)) {
            const std::string extension = it->path().extension().string();
            if (it->is_regular_file(error) && (extension == ".wav" || extension == ".opus" || extension == ".flac" ||
                                               extension == ".eti" || extension == ".edi")) {
                total_ += static_cast<std::uint64_t>(it->file_size(error));
            }
        }
    }

    // What is on disk: the file name gives the start and the stream, the index of the day the end.
    void scan() {
        closed_.clear();
        marks_.clear();
        std::ifstream marks(root() / "marks.txt");
        for (std::string line; std::getline(marks, line) && marks_.size() < kMarkLimit;) {
            std::istringstream in(line);
            Mark m;
            if (in >> m.t_ms && in.get() == '\t' && std::getline(in, m.source, '\t')) {
                std::getline(in, m.text);
                m.source = clean_text(m.source, 40);
                m.text = clean_text(m.text);
                marks_.push_back(m);
            }
        }
        std::error_code error;
        for (std::filesystem::directory_iterator day(root(), error), end; !error && day != end; day.increment(error)) {
            const std::string name = day->path().filename().string();
            if (!day->is_directory(error) || name.size() != 10 || name[4] != '-') {
                continue;
            }
            std::vector<std::pair<std::string, std::int64_t>> ends;
            std::ifstream index(day->path() / "index.jsonl");
            std::string file;
            std::int64_t at = 0;
            while (index >> file >> at) {
                ends.emplace_back(file, at);
            }
            std::error_code inner;
            for (std::filesystem::directory_iterator it(day->path(), inner), last; !inner && it != last; it.increment(inner)) {
                Segment s;
                s.day = name;
                s.file = it->path().filename().string();
                const std::size_t under = s.file.find('_');
                const std::size_t dot = s.file.rfind('.');
                if (under == std::string::npos || dot == std::string::npos || dot < under || under == 0 ||
                    s.file.find_first_not_of("0123456789.") != under || under > 20) {
                    continue;
                }
                s.start_ms = std::strtoll(s.file.c_str(), nullptr, 10);
                s.stream = s.file.substr(under + 1, dot - under - 1);
                s.bytes = static_cast<std::uint64_t>(it->file_size(inner));
                s.complete = false;
                s.end_ms = s.start_ms + static_cast<std::int64_t>(settings_.segment_s) * 1000;
                for (const auto& entry : ends) {
                    if (entry.first == s.file) {
                        s.end_ms = entry.second;
                        s.complete = true;
                    }
                }
                closed_.push_back(s);
            }
        }
        scan_total();
    }

    Settings settings_;
    FreeSpace free_space_;
    AudioCodec codec_;
    std::string warning_;
    std::vector<Open> open_;
    std::vector<Segment> closed_;
    std::vector<Mark> marks_;
    std::uint64_t total_ = 0;
    std::uint64_t dropped_ = 0;
    std::size_t errors_ = 0;
    bool stopped_ = false;
};

}  // namespace synwave::media::record
