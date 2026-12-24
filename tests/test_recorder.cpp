// =============================================================================
// SYNWAVE - tests/test_recorder.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The recorder on a simulated clock and a simulated disk.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "check.hpp"
#include "synwave/record_service.hpp"

using namespace synwave::media;
using record::Kind;

namespace {

const std::filesystem::path root = std::filesystem::temp_directory_path() / "synwave-recorder-test";
constexpr std::int64_t kDay = 86400000;
constexpr std::int64_t kStart = 20000 * kDay;  // 2024-10-04

std::uint64_t disk = 1ULL << 40;  // the free space of the simulated disk
std::uint64_t free_space(const std::string&) { return disk; }

record::Settings settings(const char* name) {
    record::Settings s;
    s.directory = (root / name).string();
    s.segment_s = 10;
    s.retention_days = 2;
    s.marked_retention_days = 5;
    s.max_bytes = 10000;
    s.min_free_bytes = 100;
    s.mark_before_s = 1;
    s.mark_after_s = 1;
    s.audio_codec = record::AudioCodec::Wav;  // the compressed forms have tests of their own
    return s;
}

const std::vector<std::uint8_t> block(1000, 7);

int segments_marks_and_restart() {
    const record::Settings s = settings("a");
    CHECK(record::day_of(kStart) == "2024-10-04" && record::day_of(0) == "1970-01-01");
    {
        record::Recorder r(s, free_space);
        CHECK(!record::Recorder(s, free_space).open({{"../x", Kind::Eti, 0}}).empty());
        CHECK(r.open({{"eti", Kind::Eti, 0}}).empty());
        for (int i = 0; i < 25; ++i) {
            CHECK(r.write(0, block.data(), 100, kStart + i * 1000));
        }
        CHECK(r.list(0, kStart * 2).size() == 3);
        CHECK(r.mark(kStart + 12000, "api", "over \"voltage\"\n"));
        CHECK(r.marks()[0].text == "over  voltage  ");
    }
    record::Recorder again(s, free_space);
    CHECK(again.open({{"eti", Kind::Eti, 0}}).empty());
    const auto list = again.list(0, kStart * 2);
    CHECK(list.size() == 3 && list[0].complete && list[0].bytes == 1000 && list[0].end_ms == kStart + 9000);
    CHECK(!again.marked(list[0]) && again.marked(list[1]) && !again.marked(list[2]));
    CHECK(again.marks().size() == 1 && again.total_bytes() == 2500);
    // Past the retention only the marked one stays, and past the longer one nothing does.
    again.prune(kStart + 3 * kDay);
    CHECK(again.list(0, kStart * 2).size() == 1);
    again.prune(kStart + 6 * kDay);
    CHECK(again.list(0, kStart * 2).empty() && again.marks().empty() && again.total_bytes() == 0);
    return 0;
}

int the_quota_removes_the_oldest_and_marked_last() {
    record::Recorder r(settings("b"), free_space);
    CHECK(r.open({{"eti", Kind::Eti, 0}}).empty());
    CHECK(r.write(0, block.data(), 1000, kStart));
    CHECK(r.mark(kStart, "api", "keep"));
    for (int i = 1; i < 30; ++i) {
        CHECK(r.write(0, block.data(), 1000, kStart + i * 11000));
        CHECK(r.total_bytes() <= 10000);
    }
    const auto list = r.list(0, kStart * 2);
    CHECK(list.front().start_ms == kStart);  // the marked one outlived newer ones
    CHECK(list.size() >= 8 && list[1].start_ms > kStart + 100000);
    return 0;
}

int a_full_disk_stops_the_recording_and_says_so() {
    record::Recorder r(settings("c"), free_space);
    CHECK(r.open({{"eti", Kind::Eti, 0}}).empty());
    CHECK(r.write(0, block.data(), 500, kStart));
    disk = 50;  // below the floor: nothing to remove can help
    CHECK(!r.write(0, block.data(), 500, kStart + 11000));
    CHECK(r.stopped() && r.dropped_bytes() == 500);
    CHECK(r.list(0, kStart * 2).empty());
    disk = 1ULL << 40;
    CHECK(r.write(0, block.data(), 500, kStart + 12000));
    CHECK(!r.stopped());
    return 0;
}

int audio_is_a_wav_and_a_range_is_exported() {
    record::Recorder r(settings("d"), free_space);
    CHECK(r.open({{"audio", Kind::Audio16, 48000}}).empty());
    CHECK(r.write(0, block.data(), 400, kStart));
    CHECK(r.write(0, block.data(), 400, kStart + 1000));
    CHECK(!r.export_range(0, kStart * 2, "", "x").empty());  // the open segment is not copied
    r.roll(kStart + 9999);
    CHECK(!r.export_range(0, kStart * 2, "", "x").empty());
    r.roll(kStart + 10000);  // a quiet stream still gets its segment closed
    const auto list = r.list(0, kStart * 2);
    CHECK(list.size() == 1 && list[0].bytes == 844);
    const std::string wav = synwave::test::read_file((root / "d" / list[0].day / list[0].file).string().c_str());
    CHECK(wav.size() == 844 && wav.compare(0, 4, "RIFF") == 0 && static_cast<unsigned char>(wav[40]) == 0x20 &&
          static_cast<unsigned char>(wav[41]) == 0x03);
    CHECK(!r.export_range(0, kStart * 2, "", "../x").empty());
    CHECK(r.export_range(0, kStart * 2, "", "one").empty());
    CHECK(std::filesystem::exists(root / "d" / "export" / "one" / "manifest.json"));
    CHECK(r.export_range(0, kStart * 2, "", "one") == "that name exists");
    for (int i = 0; i < 20; ++i) {  // the export is the first to go
        CHECK(r.write(0, block.data(), 1000, kStart + 100000 + i * 11000));
    }
    CHECK(!std::filesystem::exists(root / "d" / "export"));
    return 0;
}

int the_service_marks_silence_and_missing_data() {
    record::Config c;
    CHECK(!record::parse_config("directory = x\n", c).empty());
    CHECK(!record::parse_config("audio = tcp:127.0.0.1:39481\n", c).empty());
    CHECK(!record::parse_config("directory = x\nedi = udp:127.0.0.1:1\napi_listen = 0.0.0.0:2\n", c).empty());
    CHECK(record::parse_config("directory = svc\nsegment_s = 10\nmin_free_mb = 1\naudio = tcp:127.0.0.1:39481\n"
                               "audio_format = s16\nsilence_seconds = 2\naudio_codec = wav\n",
                               c)
              .empty());
    record::Service s(free_space);
    CHECK(s.open(c, root.string()).empty());
    std::vector<std::uint8_t> data(402, 0);
    for (int i = 0; i < 40; ++i) {
        std::vector<std::uint8_t> one = data;
        s.take(0, one, kStart + i * 100);
    }
    std::vector<std::uint8_t> none;
    s.take(0, none, kStart + 7000);
    s.take(0, none, kStart + 8000);
    CHECK(s.recorder().marks().size() == 2);
    CHECK(s.recorder().marks()[0].text == "silence" && s.recorder().marks()[1].text == "no data");
    CHECK(s.handle({{"type", "marks.get"}, {"to_ms", std::to_string(kStart * 2)}}).find("silence") != std::string::npos);
    CHECK(s.handle({{"type", "list.get"}, {"to_ms", std::to_string(kStart * 2)}}).find("\"stream\":\"audio\"") !=
          std::string::npos);
    CHECK(s.handle({{"action", "mark"}, {"t_ms", std::to_string(kStart)}, {"text", "alarm"}}).find("completed") !=
          std::string::npos);
    CHECK(s.status().find("\"marks\":3") != std::string::npos);
    s.recorder().close();
    CHECK(s.recorder().list(0, kStart * 2)[0].bytes == 44 + 16080);  // whole frames only
    return 0;
}

std::uint64_t little(const std::string& data, std::size_t at, int size) {
    std::uint64_t value = 0;
    for (int i = size - 1; i >= 0; --i) {
        value = value << 8 | static_cast<unsigned char>(data[at + static_cast<std::size_t>(i)]);
    }
    return value;
}

std::string bytes_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

struct Ogg {
    std::size_t pages = 0;
    std::uint64_t granule = 0;
    bool end = false;
    bool sound = true;  // every whole page has its checksum and its place
};

Ogg read_ogg(const std::string& file) {
    Ogg result;
    for (std::size_t at = 0; at + 27 <= file.size();) {
        const std::size_t segments = static_cast<unsigned char>(file[at + 26]);
        if (at + 27 + segments > file.size()) {
            break;
        }
        std::size_t length = 27 + segments;
        for (std::size_t i = 0; i < segments; ++i) {
            length += static_cast<unsigned char>(file[at + 27 + i]);
        }
        if (at + length > file.size()) {
            break;
        }
        std::vector<std::uint8_t> page(file.begin() + static_cast<std::ptrdiff_t>(at),
                                       file.begin() + static_cast<std::ptrdiff_t>(at + length));
        std::fill(page.begin() + 22, page.begin() + 26, std::uint8_t{0});
        result.sound = result.sound && file.compare(at, 4, "OggS") == 0 && little(file, at + 18, 4) == result.pages &&
                       little(file, at + 22, 4) == synwave::media::codec::detail::ogg_crc(page.data(), page.size());
        result.granule = little(file, at + 6, 8);
        result.end = (file[at + 5] & 0x04) != 0;
        ++result.pages;
        at += length;
    }
    return result;
}

// Five seconds of two tones, s16 stereo at `rate`, in 10 ms pieces as the service gives them.
int record_tone(record::Recorder& r, std::uint32_t rate) {
    const std::size_t frames = rate / 100;
    std::vector<std::uint8_t> piece(4 * frames);
    for (int n = 0; n < 500; ++n) {
        for (std::size_t i = 0; i < frames; ++i) {
            const double t = static_cast<double>(static_cast<std::size_t>(n) * frames + i) / rate;
            for (int channel = 0; channel < 2; ++channel) {
                const auto v = static_cast<std::uint16_t>(
                    static_cast<std::int16_t>(12000.0 * std::sin(synwave::test::kTwoPi * (channel == 0 ? 440.0 : 1000.0) * t)));
                piece[4 * i + 2 * static_cast<std::size_t>(channel)] = static_cast<std::uint8_t>(v & 0xFF);
                piece[4 * i + 2 * static_cast<std::size_t>(channel) + 1] = static_cast<std::uint8_t>(v >> 8);
            }
        }
        CHECK(r.write(0, piece.data(), piece.size(), kStart + n * 10));
    }
    return 0;
}

int compressed_audio() {
    using record::AudioCodec;
    record::Settings s = settings("e");
    s.max_bytes = 1ULL << 30;
    s.segment_s = 60;
    for (const AudioCodec codec : {AudioCodec::Opus, AudioCodec::Flac}) {
        if (!synwave::media::codec::available(codec)) {
            CHECK(std::getenv("SYNWAVE_INTEROP_REQUIRED") == nullptr);  // the CI has both libraries
            std::printf("skipped: no %s library\n", synwave::media::codec::name(codec));
            continue;
        }
        for (const std::uint32_t rate : {48000U, 44100U}) {
            s.audio_codec = codec;
            s.directory = (root / (std::string(synwave::media::codec::name(codec)) + std::to_string(rate))).string();
            record::Recorder r(s, free_space);
            CHECK(r.open({{"audio", Kind::Audio16, rate}}).empty());
            CHECK(r.codec() == codec && !r.fallback());
            CHECK(record_tone(r, rate) == 0);
            // While it is being written the file already holds whole pages: what a power loss would leave.
            const auto open = r.list(0, kStart * 2);
            CHECK(open.size() == 1);
            const std::string cut = bytes_of(std::filesystem::path(s.directory) / open[0].day / open[0].file);
            CHECK(cut.size() > 1000);
            r.close();
            const auto list = r.list(0, kStart * 2);
            const std::string file = bytes_of(std::filesystem::path(s.directory) / list[0].day / list[0].file);
            CHECK(list.size() == 1 && list[0].bytes == file.size() && r.total_bytes() == file.size() && r.errors() == 0);
            std::printf("measured: %s %u Hz, 5 s of two tones, %zu bytes (WAV %u)\n", synwave::media::codec::name(codec), rate,
                        file.size(), 20 * rate + 44);
            CHECK(file.size() < 10 * rate);  // less than half of the WAV
            if (codec == AudioCodec::Opus) {
                CHECK(list[0].file.rfind(".opus") != std::string::npos);
                const Ogg whole = read_ogg(file);
                const Ogg part = read_ogg(cut);
                CHECK(whole.sound && whole.end && part.sound && !part.end && part.pages >= 5 && part.granule >= 3 * 48000);
                CHECK(file.compare(28, 8, "OpusHead") == 0);
                const std::uint64_t skip = little(file, 38, 2);
                const std::uint64_t audio = whole.granule - skip;
                CHECK(audio + 2 >= 5 * 48000 && audio <= 5 * 48000 + 2);  // the length is exact
                CHECK(file.size() > 40000 && file.size() < 80000);        // 96 kbit/s is 60000 bytes for 5 s
            } else {
                CHECK(list[0].file.rfind(".flac") != std::string::npos);
                CHECK(file.compare(0, 4, "fLaC") == 0);
                std::uint64_t samples = static_cast<unsigned char>(file[21]) & 0x0FU;
                for (std::size_t i = 22; i < 26; ++i) {
                    samples = samples << 8 | static_cast<unsigned char>(file[i]);
                }
                CHECK(samples == 5ULL * rate);
            }
            CHECK(r.export_range(0, kStart * 2, "audio", "case").empty());
            CHECK(bytes_of(std::filesystem::path(s.directory) / "export" / "case" / (list[0].day + "_" + list[0].file)) == file);
            record::Recorder again(s, free_space);
            CHECK(again.open({{"audio", Kind::Audio16, rate}}).empty());
            CHECK(again.list(0, kStart * 2).size() == 1 && again.total_bytes() == 2 * file.size());
        }
    }
    return 0;
}

int the_quota_holds_for_compressed_audio() {
    if (!synwave::media::codec::available(record::AudioCodec::Opus)) {
        return 0;
    }
    record::Settings s = settings("f");
    s.audio_codec = record::AudioCodec::Opus;
    s.segment_s = 1;
    s.max_bytes = 30000;
    record::Recorder r(s, free_space);
    CHECK(r.open({{"audio", Kind::Audio16, 48000}}).empty());
    CHECK(record_tone(r, 48000) == 0);
    CHECK(r.total_bytes() <= 30000 && r.list(0, kStart * 2).size() < 5 && !r.stopped());
    disk = 50;  // nothing can be written
    CHECK(!r.write(0, block.data(), 1000, kStart + 20000));
    CHECK(r.stopped() && r.dropped_bytes() >= 1000);
    disk = 1ULL << 40;
    CHECK(r.write(0, block.data(), 1000, kStart + 21000));
    return 0;
}

int without_the_library_it_records_wav_and_warns() {
    record::Settings s = settings("g");
    s.audio_codec = record::AudioCodec::Opus;
    record::Recorder r(s, free_space, [](record::AudioCodec) { return false; });
    CHECK(r.open({{"audio", Kind::Audio16, 48000}}).empty());
    CHECK(r.codec() == record::AudioCodec::Wav && r.fallback() && r.warning().find("libopus0") != std::string::npos);
    CHECK(r.write(0, block.data(), 400, kStart));
    r.close();
    const auto list = r.list(0, kStart * 2);
    CHECK(list.size() == 1 && list[0].bytes == 444 && list[0].file.rfind(".wav") != std::string::npos);

    record::Config c;
    CHECK(record::parse_config("directory = x\naudio = tcp:127.0.0.1:1\n", c).empty());
    CHECK(c.record.audio_codec == record::AudioCodec::Opus && c.record.audio_bitrate_kbps == 96);
    CHECK(record::parse_config("directory = x\naudio = tcp:127.0.0.1:1\naudio_codec = flac\naudio_bitrate_kbps = 64\n", c).empty());
    CHECK(c.record.audio_codec == record::AudioCodec::Flac && c.record.audio_bitrate_kbps == 64);
    CHECK(!record::parse_config("directory = x\naudio = tcp:127.0.0.1:1\naudio_codec = mp3\n", c).empty());
    CHECK(!record::parse_config("directory = x\naudio = tcp:127.0.0.1:1\naudio_bitrate_kbps = 8\n", c).empty());
    return 0;
}

}  // namespace

int main() {
    std::filesystem::remove_all(root);
    if (segments_marks_and_restart() != 0 || the_quota_removes_the_oldest_and_marked_last() != 0 ||
        a_full_disk_stops_the_recording_and_says_so() != 0 || audio_is_a_wav_and_a_range_is_exported() != 0 ||
        the_service_marks_silence_and_missing_data() != 0 || compressed_audio() != 0 ||
        the_quota_holds_for_compressed_audio() != 0 || without_the_library_it_records_wav_and_warns() != 0) {
        return 1;
    }
    std::filesystem::remove_all(root);
    return 0;
}
