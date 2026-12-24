// =============================================================================
// SYNWAVE - include/synwave/record_service.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "synwave/api.hpp"
#include "synwave/recorder.hpp"
#include "synwave/resampler_config.hpp"
#include "synwave/tcp.hpp"

namespace synwave::media::record {

// synwave-recordd: a process of its own, so that a slow disk never holds up the signal. It takes the audio from the TCP
// output of synwave-mediad, ETI from a TCP port and EDI from UDP, records them and marks silence and missing data.
// Nothing is recorded unless the settings name a folder and at least one stream.

struct Config {
    Settings record;
    std::optional<tcp::Endpoint> audio;  // connects
    bool audio_float = true;
    std::uint32_t audio_rate_hz = 48000;
    std::optional<tcp::Endpoint> eti;  // connects
    std::optional<tcp::Endpoint> edi;  // binds, UDP
    double silence_dbfs = -60.0;
    std::uint32_t silence_seconds = 10;
    std::string status_file;
    std::optional<tcp::Endpoint> api_listen;
};

// "key = value" lines. An empty string on success; otherwise `config` is left unchanged and the string names the problem.
inline std::string parse_config(std::string_view source, Config& config) {
    Config c;
    std::istringstream lines{std::string(source)};
    std::string raw;
    std::size_t number = 0;
    while (std::getline(lines, raw)) {
        ++number;
        const std::string_view line = text::trim(raw);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const std::string where = "line " + std::to_string(number) + ": ";
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            return where + "expected key = value";
        }
        const std::string key(text::trim(line.substr(0, equals)));
        const std::string value(text::trim(line.substr(equals + 1)));
        unsigned long whole = 0;
        double real = 0.0;
        bool ok = true;
        const auto range = [&](std::uint32_t& out, unsigned long lowest, unsigned long highest) {
            ok = text::to_unsigned(value, highest, whole) && whole >= lowest;
            out = static_cast<std::uint32_t>(whole);
        };
        const auto megabytes = [&](std::uint64_t& out) {
            ok = text::to_unsigned(value, 4000000UL, whole) && whole >= 1;
            out = static_cast<std::uint64_t>(whole) << 20;
        };
        const auto address = [&](std::optional<tcp::Endpoint>& out, const std::string& prefix) {
            tcp::Endpoint endpoint;
            ok = value.rfind(prefix, 0) == 0 && tcp::parse_endpoint(std::string_view(value).substr(prefix.size()), endpoint);
            out = endpoint;
        };
        if (key == "directory") {
            c.record.directory = value;
        } else if (key == "segment_s") {
            range(c.record.segment_s, 1, 3600);
        } else if (key == "retention_days") {
            range(c.record.retention_days, 1, 3650);
        } else if (key == "marked_retention_days") {
            range(c.record.marked_retention_days, 1, 3650);
        } else if (key == "max_mb") {
            megabytes(c.record.max_bytes);
        } else if (key == "min_free_mb") {
            megabytes(c.record.min_free_bytes);
        } else if (key == "mark_before_s") {
            range(c.record.mark_before_s, 0, 3600);
        } else if (key == "mark_after_s") {
            range(c.record.mark_after_s, 0, 3600);
        } else if (key == "audio") {
            address(c.audio, "tcp:");
        } else if (key == "audio_format") {
            ok = value == "s16" || value == "f32";
            c.audio_float = value == "f32";
        } else if (key == "audio_rate_hz") {
            range(c.audio_rate_hz, 8000, 192000);
        } else if (key == "audio_codec") {
            ok = value == "opus" || value == "flac" || value == "wav";
            c.record.audio_codec = value == "flac" ? AudioCodec::Flac : value == "wav" ? AudioCodec::Wav : AudioCodec::Opus;
        } else if (key == "audio_bitrate_kbps") {
            range(c.record.audio_bitrate_kbps, 16, 510);
        } else if (key == "eti") {
            address(c.eti, "tcp:");
        } else if (key == "edi") {
            address(c.edi, "udp:");
        } else if (key == "silence_dbfs") {
            ok = text::to_double(value, real) && real >= -120.0 && real <= 0.0;
            c.silence_dbfs = real;
        } else if (key == "silence_seconds") {
            range(c.silence_seconds, 1, 3600);
        } else if (key == "status_file") {
            c.status_file = value;
        } else if (key == "api_listen") {
            address(c.api_listen, "");
            ok = ok && api::loopback(*c.api_listen);
        } else {
            return where + "unknown key " + key;
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    if (c.record.directory.empty()) {
        return "directory is missing";
    }
    if (!c.audio && !c.eti && !c.edi) {
        return "no stream to record: set audio, eti or edi";
    }
    config = c;
    return std::string();
}

// A source that the service reads: a TCP server it connects to (again after 2 s when it goes), or a UDP port.
class Feeder {
public:
    Feeder() = default;
    Feeder(const Feeder&) = delete;
    Feeder& operator=(const Feeder&) = delete;
    ~Feeder() { tcp::detail::shut(socket_); }

    bool open(const tcp::Endpoint& endpoint, bool datagrams) {
        datagrams_ = datagrams;
        if (!tcp::detail::startup() || !tcp::to_address(endpoint, address_)) {
            return false;
        }
        if (!datagrams) {
            return true;
        }
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == tcp::kNone || bind(socket_, reinterpret_cast<const sockaddr*>(&address_), sizeof(address_)) != 0) {
            tcp::detail::shut(socket_);
            return false;
        }
        tcp::detail::non_blocking(socket_);
        return true;
    }

    // One call every 10 ms: appends what has arrived, about `limit` bytes at most.
    void poll(std::vector<std::uint8_t>& out, std::size_t limit) {
        if (socket_ == tcp::kNone) {
            if (datagrams_ || wait_-- > 0) {
                return;
            }
            wait_ = 200;
            socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (socket_ == tcp::kNone) {
                return;
            }
            tcp::detail::non_blocking(socket_);
            connect(socket_, reinterpret_cast<const sockaddr*>(&address_), sizeof(address_));
            return;
        }
        std::size_t taken = 0;
        std::vector<char> buffer(65536);
        while (taken < limit) {
            const long got = static_cast<long>(recv(socket_, buffer.data(), static_cast<int>(buffer.size()), 0));
            if (got > 0) {
                out.insert(out.end(), buffer.begin(), buffer.begin() + got);
                taken += static_cast<std::size_t>(got);
                continue;
            }
            // While a connection is still being made recv says "not connected": it is tried again.
            if (!datagrams_ && (got == 0 || !pending_or_blocked())) {
                tcp::detail::shut(socket_);
            }
            return;
        }
    }

private:
    static bool pending_or_blocked() {
#ifdef _WIN32
        return tcp::detail::would_block() || WSAGetLastError() == WSAENOTCONN;
#else
        return tcp::detail::would_block() || errno == ENOTCONN;
#endif
    }

    tcp::Handle socket_ = tcp::kNone;
    sockaddr_in address_{};
    int wait_ = 0;
    bool datagrams_ = false;
};

class Service {
public:
    explicit Service(FreeSpace free_space = real_free_space, CodecCheck usable = codec::available)
        : free_space_(std::move(free_space)), usable_(std::move(usable)) {}

    // Empty, or why audio is not recorded as asked.
    std::string warning() const { return recorder_ && config_.audio ? recorder_->warning() : std::string(); }

    // `base` is where relative paths start. An empty string on success.
    std::string open(const Config& config, const std::string& base) {
        config_ = config;
        base_ = base;
        config_.record.directory = path(config.record.directory);
        std::vector<Stream> streams;
        const auto add = [&](const std::optional<tcp::Endpoint>& endpoint, const Stream& stream, bool datagrams) {
            if (!endpoint) {
                return true;
            }
            inputs_.push_back({std::make_unique<Feeder>(), stream.kind, {}, 0, false, 0, false});
            streams.push_back(stream);
            return inputs_.back().feeder->open(*endpoint, datagrams);
        };
        if (!add(config.audio, {"audio", config.audio_float ? Kind::AudioFloat : Kind::Audio16, config.audio_rate_hz}, false) ||
            !add(config.eti, {"eti", Kind::Eti, 0}, false) || !add(config.edi, {"edi", Kind::Edi, 0}, true)) {
            return "cannot open an input";
        }
        names_.clear();
        for (const Stream& one : streams) {
            names_.push_back(one.name);
        }
        recorder_ = std::make_unique<Recorder>(config_.record, free_space_, usable_);
        const std::string problem = recorder_->open(streams);
        if (!problem.empty()) {
            return problem;
        }
        if (config.api_listen) {
            api_ = std::make_unique<api::LineServer>();
            if (!api_->open(*config.api_listen)) {
                return "cannot listen for the local interface";
            }
        }
        return std::string();
    }

    // One pass, every 10 ms, at the time of day `now_ms`.
    void tick(std::int64_t now_ms) {
        now_ms_ = now_ms;
        for (std::size_t i = 0; i < inputs_.size(); ++i) {
            std::vector<std::uint8_t> data;
            inputs_[i].feeder->poll(data, 1U << 20);
            take(i, data, now_ms);
        }
        recorder_->roll(now_ms);
        if (now_ms - pruned_ms_ >= 60000 || now_ms < pruned_ms_) {
            pruned_ms_ = now_ms;
            recorder_->prune(now_ms);
        }
        if (api_) {
            api_->poll([this](const std::map<std::string, std::string>& request) { return handle(request); });
        }
        if (!config_.status_file.empty() && (now_ms - status_ms_ >= 1000 || now_ms < status_ms_)) {
            status_ms_ = now_ms;
            const std::string target = path(config_.status_file);
            {
                std::ofstream out(target + ".tmp", std::ios::binary | std::ios::trunc);
                out << status();
            }
            std::error_code error;
            std::filesystem::rename(target + ".tmp", target, error);
        }
    }

    // What arrived for one stream. Audio is written in whole frames; silence and missing data are marked once.
    void take(std::size_t index, std::vector<std::uint8_t>& data, std::int64_t now_ms) {
        Input& in = inputs_[index];
        const bool audio = in.kind == Kind::Audio16 || in.kind == Kind::AudioFloat;
        if (in.heard_ms == 0) {
            in.heard_ms = now_ms;
        }
        const std::int64_t quiet_ms = static_cast<std::int64_t>(config_.silence_seconds) * 1000;
        if (data.empty()) {
            if (!in.missing && now_ms - in.heard_ms >= quiet_ms) {
                in.missing = true;
                recorder_->mark(now_ms, names_[index], "no data");
            }
            return;
        }
        in.heard_ms = now_ms;
        in.missing = false;
        if (audio) {
            const std::size_t frame = in.kind == Kind::Audio16 ? 4 : 8;
            data.insert(data.begin(), in.rest.begin(), in.rest.end());
            const std::size_t whole = data.size() / frame * frame;
            in.rest.assign(data.begin() + static_cast<std::ptrdiff_t>(whole), data.end());
            data.resize(whole);
            if (data.empty()) {
                return;
            }
            if (loud(data, in.kind)) {
                in.loud_ms = now_ms;
                in.silent = false;
            } else if (in.loud_ms == 0) {
                in.loud_ms = now_ms;
            } else if (!in.silent && now_ms - in.loud_ms >= quiet_ms) {
                in.silent = true;
                recorder_->mark(now_ms, names_[index], "silence");
            }
        }
        recorder_->write(index, data.data(), data.size(), now_ms);
    }

    std::string status() const {
        std::string marks = std::to_string(recorder_->marks().size());
        return "{\"service\":\"synwave-recordd\",\"bytes\":" + std::to_string(recorder_->total_bytes()) +
               ",\"dropped_bytes\":" + std::to_string(recorder_->dropped_bytes()) +
               ",\"errors\":" + std::to_string(recorder_->errors()) + ",\"stopped_no_space\":" +
               (recorder_->stopped() ? "true" : "false") + ",\"marks\":" + marks + ",\"audio_codec\":\"" +
               codec::name(recorder_->codec()) + "\",\"audio_fallback\":" + (recorder_->fallback() ? "true" : "false") + "}\n";
    }

    std::string handle(const std::map<std::string, std::string>& request) {
        const auto value = [&](const char* name) {
            const auto found = request.find(name);
            return found == request.end() ? std::string() : found->second;
        };
        const auto time = [&](const char* name, std::int64_t fallback) {
            const std::string text = value(name);
            return text.empty() || text.size() > 15 || text.find_first_not_of("0123456789") != std::string::npos
                       ? fallback
                       : static_cast<std::int64_t>(std::stoll(text));
        };
        const std::int64_t from = time("from_ms", 0);
        const std::int64_t to = time("to_ms", now_ms_);
        const std::string type = value("type");
        if (type == "status.get") {
            return status();
        }
        if (type == "list.get" || type == "marks.get") {
            constexpr std::size_t kLimit = 200;
            std::string out = "{\"v\":1,\"status\":\"completed\",\"items\":[";
            std::size_t count = 0;
            std::int64_t next = -1;
            const auto add = [&](const std::string& item, std::int64_t at) {
                if (count == kLimit) {
                    next = next < 0 ? at : next;
                    return;
                }
                out += (count++ == 0 ? "" : ",") + item;
            };
            if (type == "list.get") {
                for (const Segment& s : recorder_->list(from, to, value("stream"))) {
                    add(recorder_->json(s), s.start_ms);
                }
            } else {
                for (const Mark& m : recorder_->marks()) {
                    if (m.t_ms >= from && m.t_ms <= to) {
                        add(Recorder::json(m), m.t_ms);
                    }
                }
            }
            return out + "],\"next_from_ms\":" + (next < 0 ? std::string("null") : std::to_string(next)) + "}\n";
        }
        if (value("action") == "mark") {
            const bool saved = recorder_->mark(time("t_ms", now_ms_), "api", value("text"));
            return api::answer(saved ? "completed" : "failed", saved ? "marked" : "not saved");
        }
        if (value("action") == "export") {
            const std::string problem = recorder_->export_range(from, to, value("stream"), value("name"));
            return problem.empty() ? api::answer("completed", "exported") : api::answer("rejected", problem);
        }
        return api::answer("rejected", "unknown request");
    }

    Recorder& recorder() { return *recorder_; }

private:
    struct Input {
        std::unique_ptr<Feeder> feeder;
        Kind kind;
        std::vector<std::uint8_t> rest;
        std::int64_t heard_ms;
        bool missing;
        std::int64_t loud_ms;
        bool silent;
    };

    std::string path(const std::string& name) const {
        return (std::filesystem::path(base_) / std::filesystem::path(name)).string();
    }

    bool loud(const std::vector<std::uint8_t>& data, Kind kind) const {
        const float limit = static_cast<float>(std::pow(10.0, config_.silence_dbfs / 20.0));
        if (kind == Kind::Audio16) {
            for (std::size_t i = 0; i + 1 < data.size(); i += 2) {
                const auto s = static_cast<std::int16_t>(data[i] | (data[i + 1] << 8));
                if (std::fabs(static_cast<float>(s) / 32768.0F) > limit) {
                    return true;
                }
            }
        } else {
            for (std::size_t i = 0; i + 3 < data.size(); i += 4) {
                float v = 0.0F;
                std::memcpy(&v, data.data() + i, sizeof v);
                if (std::fabs(v) > limit) {
                    return true;
                }
            }
        }
        return false;
    }

    FreeSpace free_space_;
    CodecCheck usable_;
    Config config_;
    std::string base_;
    std::vector<Input> inputs_;
    std::vector<std::string> names_;
    std::unique_ptr<Recorder> recorder_;
    std::unique_ptr<api::LineServer> api_;
    std::int64_t now_ms_ = 0;
    std::int64_t pruned_ms_ = 0;
    std::int64_t status_ms_ = 0;
};

}  // namespace synwave::media::record
