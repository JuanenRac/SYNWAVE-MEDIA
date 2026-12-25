// =============================================================================
// SYNWAVE - include/synwave/service.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <chrono>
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
#include "synwave/decoder.hpp"
#include "synwave/drift.hpp"
#include "synwave/failover.hpp"
#include "synwave/http_source.hpp"
#include "synwave/resampler.hpp"
#include "synwave/resampler_config.hpp"
#include "synwave/rtp.hpp"
#include "synwave/sap.hpp"
#include "synwave/srt_source.hpp"
#include "synwave/tcp.hpp"

namespace synwave::media::service {

// The audio input of a chain as a service: audio from a TCP, RTP (AES67), Icecast/HTTP or SRT source, a file or a test tone, the drift of the source taken up,
// resampled to the rate of the next stage and handed on to a file or over TCP, with its state in a status file. The
// caller owns the clock and calls tick() every 10 ms (tools/synwave_mediad.cpp). The output has two channels; a mono
// source goes to both. No sound device is opened.

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kBlocksPerSecond = 100;

enum class Format { S16, S24, F32 };

inline std::size_t sample_bytes(Format f) { return f == Format::S16 ? 2 : f == Format::S24 ? 3 : 4; }

struct Config {
    std::optional<tcp::Endpoint> input_listen;
    std::string input_file;
    std::optional<tcp::Endpoint> input_rtp;
    std::optional<http::Url> input_url;
    std::optional<tcp::Endpoint> input_srt;
    bool srt_caller = false;
    std::string srt_passphrase_file;
    std::uint32_t srt_latency_ms = 120;
    std::string icecast_auth_file;
    std::uint32_t rtp_payload_type = 97;
    std::string rtp_source;
    std::string rtp_interface = "0.0.0.0";
    std::uint32_t rtp_window = 10;
    std::string decoder;
    std::optional<tcp::Endpoint> output_rtp;
    std::uint32_t output_rtp_payload_type = 97;
    bool output_sap = false;  // announce the multicast output with SAP
    std::string output_sap_name = "SYNWAVE";
    std::string sap_file;  // keeps the announcement switched by the local interface across restarts
    double tone_hz = 0.0;
    Format input_format = Format::S16;
    unsigned channels = 2;
    ResamplerConfig resampler;
    std::string output_file;
    std::optional<tcp::Endpoint> output_listen;
    Format output_format = Format::F32;
    std::uint32_t file_max_mb = 100;
    bool drift_compensation = true;
    std::uint32_t target_ms = 100;
    double max_ppm = 500.0;
    double silence_dbfs = -60.0;
    std::uint32_t silence_seconds = 10;
    std::string status_file;
    std::uint32_t status_interval_ms = 1000;
    bool realtime = true;
    std::uint64_t max_blocks = 0;
    // Reserve source and emergency file (docs/FAILOVER.md). Off unless `failover = on`.
    bool failover = false;
    std::string backup_input;
    std::string emergency_file;
    FailoverTimes failover_times;
    std::string events_file;
    std::uint32_t events_max_kb = 1024;
    std::string selection_file;
    std::optional<tcp::Endpoint> api_listen;
};

// The value of `input` or `backup_input`: one source, the others cleared.
inline bool parse_input(std::string_view value, Config& c) {
    c.input_file.clear();
    c.tone_hz = 0.0;
    c.input_listen.reset();
    c.input_rtp.reset();
    c.input_url.reset();
    c.input_srt.reset();
    c.srt_caller = false;
    tcp::Endpoint endpoint;
    if (value.rfind("file:", 0) == 0 && value.size() > 5) {
        c.input_file = std::string(value.substr(5));
        return true;
    }
    if (value.rfind("tone:", 0) == 0) {
        return text::to_double(value.substr(5), c.tone_hz) && c.tone_hz > 0.0 && c.tone_hz < 96000.0;
    }
    bool ok = false;
    if (value.rfind("rtp:", 0) == 0) {
        ok = tcp::parse_endpoint(value.substr(4), endpoint);
        c.input_rtp = endpoint;
    } else if (value.rfind("srt:", 0) == 0 || value.rfind("srt-caller:", 0) == 0) {
        c.srt_caller = value[3] == '-';
        ok = tcp::parse_endpoint(value.substr(c.srt_caller ? 11 : 4), endpoint);
        c.input_srt = endpoint;
    } else if (value.rfind("icecast:", 0) == 0) {
        http::Url url;
        ok = http::parse_url(value.substr(8), url);
        c.input_url = url;
    } else if (value.rfind("tcp:", 0) == 0) {
        ok = tcp::parse_endpoint(value.substr(4), endpoint);
        c.input_listen = endpoint;
    }
    return ok;
}

// Reads "key = value" lines; the keys of the resampler are those of docs/examples/resampler.conf. An empty string on
// success; otherwise `config` is left unchanged and the string names the problem.
inline std::string parse_config(std::string_view source, Config& config) {
    Config c;
    std::string resampler_lines;
    std::istringstream lines{std::string(source)};
    std::string raw;
    std::size_t number = 0;
    bool has_input = false;
    bool has_format = false;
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
        const auto format = [&](Format& out) {
            ok = value == "s16" || value == "s24" || value == "f32";
            out = value == "s24" ? Format::S24 : value == "f32" ? Format::F32 : Format::S16;
        };
        tcp::Endpoint endpoint;
        if (key == "input_sample_rate_hz" || key == "output_sample_rate_hz" || key == "passband_edge_hz" ||
            key == "stopband_attenuation_db" || key == "max_up_factor") {
            resampler_lines += std::string(line) + "\n";
        } else if (key == "input") {
            has_input = true;
            ok = parse_input(value, c);
        } else if (key == "backup_input") {
            Config other;
            ok = parse_input(value, other);
            c.backup_input = value;
        } else if (key == "emergency_file") {
            c.emergency_file = value;
        } else if (key == "failover") {
            ok = value == "on" || value == "off";
            c.failover = value == "on";
        } else if (key == "failover_after_ms") {
            range(c.failover_times.loss_ms, 100, 600000);
        } else if (key == "emergency_after_ms") {
            range(c.failover_times.emergency_ms, 100, 600000);
        } else if (key == "return_after_ms") {
            range(c.failover_times.return_ms, 100, 3600000);
        } else if (key == "events_file") {
            c.events_file = value;
        } else if (key == "events_max_kb") {
            range(c.events_max_kb, 1, 100000);
        } else if (key == "selection_file") {
            c.selection_file = value;
        } else if (key == "api_listen") {
            ok = tcp::parse_endpoint(value, endpoint) && api::loopback(endpoint);
            c.api_listen = endpoint;
        } else if (key == "input_format") {
            format(c.input_format);
            has_format = true;
        } else if (key == "rtp_payload_type") {
            range(c.rtp_payload_type, 0, 127);
        } else if (key == "rtp_source") {
            c.rtp_source = value;
        } else if (key == "rtp_interface") {
            c.rtp_interface = value;
        } else if (key == "rtp_window") {
            range(c.rtp_window, 0, 500);
        } else if (key == "decoder") {
            c.decoder = value;
        } else if (key == "srt_passphrase_file") {
            c.srt_passphrase_file = value;
        } else if (key == "srt_latency_ms") {
            range(c.srt_latency_ms, 20, 8000);
        } else if (key == "icecast_auth_file") {
            c.icecast_auth_file = value;
        } else if (key == "output_rtp") {
            ok = tcp::parse_endpoint(value, endpoint);
            c.output_rtp = endpoint;
        } else if (key == "output_rtp_payload_type") {
            range(c.output_rtp_payload_type, 0, 127);
        } else if (key == "output_sap") {
            ok = value == "on" || value == "off";
            c.output_sap = value == "on";
        } else if (key == "sap_file") {
            c.sap_file = value;
        } else if (key == "output_sap_name") {
            ok = !value.empty() && value.size() <= 64;
            c.output_sap_name = value;
        } else if (key == "channels") {
            std::uint32_t n = 0;
            range(n, 1, 2);
            c.channels = n;
        } else if (key == "output_file") {
            c.output_file = value;
        } else if (key == "output_tcp_listen") {
            ok = tcp::parse_endpoint(value, endpoint);
            c.output_listen = endpoint;
        } else if (key == "output_format") {
            format(c.output_format);
            ok = ok && c.output_format != Format::S24;
        } else if (key == "file_max_mb") {
            range(c.file_max_mb, 1, 100000);
        } else if (key == "drift_compensation") {
            ok = value == "on" || value == "off";
            c.drift_compensation = value == "on";
        } else if (key == "target_ms") {
            range(c.target_ms, 20, 2000);
        } else if (key == "max_ppm") {
            ok = text::to_double(value, real) && real >= 1.0 && real <= 1000.0;
            c.max_ppm = real;
        } else if (key == "silence_dbfs") {
            ok = text::to_double(value, real) && real >= -120.0 && real <= 0.0;
            c.silence_dbfs = real;
        } else if (key == "silence_seconds") {
            range(c.silence_seconds, 1, 3600);
        } else if (key == "status_file") {
            c.status_file = value;
        } else if (key == "status_interval_ms") {
            range(c.status_interval_ms, 100, 60000);
        } else if (key == "pace") {
            ok = value == "realtime" || value == "fast";
            c.realtime = value != "fast";
        } else if (key == "max_blocks") {
            ok = text::to_unsigned(value, 4000000000UL, whole);
            c.max_blocks = whole;
        } else {
            return where + "unknown key " + key;
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    const std::string problem = parse_resampler_config(resampler_lines, c.resampler);
    if (!problem.empty()) {
        return "resampler: " + problem;
    }
    if (!has_input) {
        return "input is missing";
    }
    if (c.resampler.input_rate_hz % kBlocksPerSecond != 0) {
        return "input_sample_rate_hz must be a multiple of 100";
    }
    if (c.input_rtp) {
        if (!has_format) {
            c.input_format = Format::S24;
        }
        if (c.input_format == Format::F32) {
            return "an rtp input is s16 (L16) or s24 (L24)";
        }
    }
    if (!c.decoder.empty() && !c.input_url && !c.input_srt) {
        return "decoder needs an icecast or srt input";
    }
    if (c.output_rtp && c.resampler.output_rate_hz % 1000 != 0) {
        return "output_rtp needs an output_sample_rate_hz that is a multiple of 1000";
    }
    if (c.output_sap) {
        sockaddr_in target{};
        if (!c.output_rtp || !tcp::detail::startup() || !tcp::to_address(*c.output_rtp, target) || !rtp::is_multicast(target)) {
            return "output_sap needs an output_rtp with a multicast address";
        }
    }
    if (c.failover && c.backup_input.rfind("rtp:", 0) == 0 && c.input_format == Format::F32) {
        return "an rtp backup_input needs input_format s16 or s24";
    }
    if (c.failover && c.backup_input.empty() && c.emergency_file.empty()) {
        return "failover needs a backup_input or an emergency_file";
    }
    config = c;
    return std::string();
}

// PCM little-endian to stereo floats; a sample that is not a finite number becomes 0.
inline void decode(const std::uint8_t* data, std::size_t frames, Format format, unsigned channels, std::vector<float>& out) {
    const std::size_t size = sample_bytes(format);
    for (std::size_t n = 0; n < frames; ++n) {
        float pair[2] = {};
        for (unsigned c = 0; c < channels; ++c) {
            const std::uint8_t* p = data + (n * channels + c) * size;
            float v = 0.0F;
            if (format == Format::S16) {
                v = static_cast<float>(static_cast<std::int16_t>(p[0] | (p[1] << 8))) / 32768.0F;
            } else if (format == Format::S24) {
                std::int32_t whole = p[0] | (p[1] << 8) | (p[2] << 16);
                if (whole >= (1 << 23)) {
                    whole -= 1 << 24;
                }
                v = static_cast<float>(whole) / 8388608.0F;
            } else {
                std::memcpy(&v, p, sizeof(v));  // little-endian hosts
                if (!std::isfinite(v)) {
                    v = 0.0F;
                }
            }
            pair[c] = v;
        }
        out.push_back(pair[0]);
        out.push_back(channels == 1 ? pair[0] : pair[1]);
    }
}

// An output file that never grows past its limit: it is then renamed to *.1 and started again.
class RollingFile {
public:
    bool open(const std::string& path, std::uint64_t limit) {
        path_ = path;
        limit_ = limit;
        written_ = 0;
        stream_.open(path, std::ios::binary | std::ios::trunc);
        return static_cast<bool>(stream_);
    }

    void write(const Bytes& data) {
        if (path_.empty()) {
            return;
        }
        if (!stream_ || (written_ != 0 && written_ + data.size() > limit_)) {
            if (!stream_) {
                ++errors_;
            }
            stream_.close();
            std::error_code ignored;
            std::filesystem::rename(path_, path_ + ".1", ignored);
            stream_.clear();
            stream_.open(path_, std::ios::binary | std::ios::trunc);
            written_ = 0;
        }
        stream_.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        stream_.flush();
        written_ += data.size();
    }

    std::size_t errors() const { return errors_; }

private:
    std::string path_;
    std::ofstream stream_;
    std::uint64_t limit_ = 0;
    std::uint64_t written_ = 0;
    std::size_t errors_ = 0;
};

// One source of audio of the service: a network input with its drift buffer, a looped file or a test tone.
class Input {
public:
    // `directory` is where relative paths start. An empty string on success.
    std::string open(const Config& config, const std::string& directory) {
        config_ = config;
        directory_ = directory;
        block_ = config.resampler.input_rate_hz / kBlocksPerSecond;
        DriftBuffer::Settings drift;
        drift.rate_hz = config.resampler.input_rate_hz;
        drift.target_frames = static_cast<std::size_t>(config.resampler.input_rate_hz) * config.target_ms / 1000;
        drift.max_ppm = config.max_ppm;
        drift.compensate = config.drift_compensation;
        drift_ = std::make_unique<DriftBuffer>(drift);
        if (!config.input_file.empty()) {
            std::ifstream in(path(config.input_file), std::ios::binary);
            std::ostringstream data;
            data << in.rdbuf();
            const std::string text = data.str();
            const std::size_t frame = sample_bytes(config.input_format) * config.channels;
            if (!in || text.size() < frame) {
                return "cannot read " + config.input_file;
            }
            decode(reinterpret_cast<const std::uint8_t*>(text.data()), text.size() / frame, config.input_format, config.channels,
                   file_);
        } else if (config.input_listen) {
            source_ = std::make_unique<tcp::Source>();
            if (!source_->open(*config.input_listen)) {
                return "cannot listen for the input";
            }
        } else if (config.input_rtp) {
            rtp::Assembler::Settings stream;
            stream.payload_type = static_cast<std::uint8_t>(config.rtp_payload_type);
            stream.channels = config.channels;
            stream.sample_bytes = static_cast<unsigned>(sample_bytes(config.input_format));
            stream.rate_hz = config.resampler.input_rate_hz;
            stream.window = config.rtp_window;
            assembler_ = std::make_unique<rtp::Assembler>(stream);
            receiver_ = std::make_unique<rtp::Receiver>();
            if (!receiver_->open(*config.input_rtp, config.rtp_interface, config.rtp_source)) {
                return "cannot receive the rtp input";
            }
        } else if (config.input_url) {
            std::string credentials;
            if (!config.icecast_auth_file.empty() && !first_line(config.icecast_auth_file, credentials)) {
                return "cannot read " + config.icecast_auth_file;
            }
            http_ = std::make_unique<http::Source>();
            if (!http_->open(*config.input_url, credentials)) {
                return "cannot use the icecast input";
            }
        } else if (config.input_srt) {
            std::string passphrase;
            if (!config.srt_passphrase_file.empty() && !first_line(config.srt_passphrase_file, passphrase)) {
                return "cannot read " + config.srt_passphrase_file;
            }
            srt_ = std::make_unique<srt::Source>();
            const std::string problem =
                srt_->open(*config.input_srt, config.srt_caller, passphrase, static_cast<int>(config.srt_latency_ms));
            if (!problem.empty()) {
                return problem;
            }
        }
        if (!config.decoder.empty()) {
            decoder_ = std::make_unique<Decoder>();
            if (!decoder_->open(config.decoder)) {
                return "cannot start the decoder";
            }
        }
        return std::string();
    }

    // The next 10 ms, two channels interleaved.
    void pull(std::vector<float>& block) {
        if (source_ || receiver_ || http_ || srt_) {
            receive();
            drift_->pull(block_, block);
            return;
        }
        for (std::size_t n = 0; n < block_; ++n) {
            if (!file_.empty()) {
                block.push_back(file_[at_]);
                block.push_back(file_[at_ + 1]);
                at_ = (at_ + 2) % file_.size();
            } else {
                constexpr double two_pi = 6.283185307179586476925286766559;
                const float v = static_cast<float>(0.5 * std::sin(phase_));
                phase_ = std::fmod(phase_ + two_pi * config_.tone_hz / config_.resampler.input_rate_hz, two_pi);
                block.push_back(v);
                block.push_back(v);
            }
        }
    }

    const DriftBuffer& drift() const { return *drift_; }
    const rtp::Assembler* assembler() const { return assembler_.get(); }
    const Decoder* decoder() const { return decoder_.get(); }
    const http::Source* http() const { return http_.get(); }

    std::size_t connections() const {
        return source_ ? source_->connections() : http_ ? http_->connections() : srt_ ? srt_->connections() : 0;
    }

private:
    std::string path(const std::string& name) const {
        return (std::filesystem::path(directory_) / std::filesystem::path(name)).string();
    }

    void receive() {
        std::vector<float> samples;
        if (receiver_) {
            receiver_->poll(*assembler_, samples);
            drift_->push(samples.data(), samples.size() / 2);
            return;
        }
        constexpr std::size_t kLimit = 1U << 18;
        Bytes& raw = decoder_ ? compressed_ : pending_;
        const std::size_t before = connections();
        if (source_) {
            source_->poll(raw, kLimit);
        } else if (http_) {
            http_->poll(raw, decoder_ ? 1U << 14 : kLimit);
        } else {
            srt_->poll(raw, kLimit);
        }
        if (decoder_) {
            if (before != 0 && connections() != before) {  // a new stream
                decoder_->restart();
                pending_.clear();
            }
            decoder_->exchange(compressed_, pending_, kLimit);
        }
        const std::size_t frame = sample_bytes(config_.input_format) * config_.channels;
        const std::size_t frames = pending_.size() / frame;
        samples.reserve(2 * frames);
        decode(pending_.data(), frames, config_.input_format, config_.channels, samples);
        drift_->push(samples.data(), frames);
        pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(frames * frame));
    }

    // The first line of a file that holds a secret.
    bool first_line(const std::string& name, std::string& out) const {
        std::ifstream in(path(name));
        if (!std::getline(in, out)) {
            return false;
        }
        out = std::string(text::trim(out));
        return !out.empty();
    }

    Config config_;
    std::string directory_;
    std::size_t block_ = 480;
    std::unique_ptr<DriftBuffer> drift_;
    std::unique_ptr<tcp::Source> source_;
    std::unique_ptr<rtp::Assembler> assembler_;
    std::unique_ptr<rtp::Receiver> receiver_;
    std::unique_ptr<http::Source> http_;
    std::unique_ptr<srt::Source> srt_;
    std::unique_ptr<Decoder> decoder_;
    Bytes compressed_;
    Bytes pending_;
    std::vector<float> file_;  // stereo
    std::size_t at_ = 0;
    double phase_ = 0.0;
};

class Service {
public:
    // `directory` is where relative paths start. An empty string on success.
    std::string open(const Config& config, const std::string& directory) {
        config_ = config;
        directory_ = directory;
        block_ = config.resampler.input_rate_hz / kBlocksPerSecond;
        resampler_ = std::make_unique<StereoResampler>(config.resampler);
        const std::string problem = primary_.open(config, directory);
        if (!problem.empty()) {
            return problem;
        }
        if (config.failover) {
            const std::string reserve = open_reserve();
            if (!reserve.empty()) {
                return reserve;
            }
        }
        if (config.api_listen) {
            api_ = std::make_unique<api::LineServer>();
            if (!api_->open(*config.api_listen)) {
                return "cannot listen for the local interface";
            }
        }
        if (config.output_rtp) {
            sender_ = std::make_unique<rtp::Sender>();
            if (!sender_->open(*config.output_rtp, static_cast<std::uint8_t>(config.output_rtp_payload_type),
                               config.resampler.output_rate_hz, config.rtp_interface)) {
                return "cannot send the rtp output";
            }
        }
        bool announce = config.output_sap;
        if (!config.sap_file.empty() && multicast_output()) {
            std::ifstream in(path(config.sap_file));
            std::string kept;
            if (in >> kept && (kept == "on" || kept == "off")) {
                announce = kept == "on";
            }
        }
        if (announce && !start_announcer()) {
            return "cannot announce the rtp output";
        }
        if (!config.output_file.empty() &&
            !file_out_.open(path(config.output_file), static_cast<std::uint64_t>(config.file_max_mb) << 20)) {
            return "cannot write " + config.output_file;
        }
        if (config.output_listen) {
            fanout_ = std::make_unique<tcp::Fanout>();
            if (!fanout_->open(*config.output_listen)) {
                return "cannot listen for the output";
            }
        }
        return std::string();
    }

    // One block of 10 ms.
    void tick() {
        std::vector<float> block;
        block.reserve(2 * block_);
        primary_.pull(block);
        if (config_.failover) {
            switch_over(block);
        }
        meter(block);
        std::vector<float> left(block_);
        std::vector<float> right(block_);
        for (std::size_t n = 0; n < block_; ++n) {
            left[n] = block[2 * n];
            right[n] = block[2 * n + 1];
        }
        std::vector<float> out_left;
        std::vector<float> out_right;
        resampler_->process(left, right, out_left, out_right);
        Bytes out;
        out.reserve(out_left.size() * 2 * sample_bytes(config_.output_format));
        for (std::size_t n = 0; n < out_left.size(); ++n) {
            for (const float v : {out_left[n], out_right[n]}) {
                if (config_.output_format == Format::S16) {
                    const auto s = static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0F, 1.0F) * 32767.0F));
                    out.push_back(static_cast<std::uint8_t>(s & 0xFF));
                    out.push_back(static_cast<std::uint8_t>((s >> 8) & 0xFF));
                } else {
                    std::uint8_t raw[sizeof(float)];
                    std::memcpy(raw, &v, sizeof(v));
                    out.insert(out.end(), raw, raw + sizeof(v));
                }
            }
        }
        file_out_.write(out);
        if (fanout_) {
            fanout_->send(out);
        }
        if (sender_) {
            sender_->send(out_left, out_right);
        }
        if (announcer_ && blocks_ % (5 * kBlocksPerSecond) == 0) {
            announcer_->announce();
        }
        ++blocks_;
    }

    std::uint64_t blocks() const { return blocks_; }
    bool silent() const { return quiet_blocks_ >= static_cast<std::uint64_t>(config_.silence_seconds) * kBlocksPerSecond; }
    const DriftBuffer& drift() const { return primary_.drift(); }
    Feed feed() const { return failover_.feed(); }

    // The time of day in seconds written in the event log. A test sets it; by default it is that of the computer.
    void set_clock(std::int64_t seconds) { clock_ = seconds; }

    // Chooses the source by hand; "auto" goes back to the rules. Kept across restarts where `selection_file` is set.
    bool select(const std::string& name) {
        if (!config_.failover) {
            return false;
        }
        for (const Selection one : {Selection::Auto, Selection::Primary, Selection::Backup}) {
            if (name == selection_name(one)) {
                if (one == Selection::Backup && !backup_) {
                    return false;
                }
                failover_.select(one);
                log_event("{\"event\":\"select\",\"selection\":\"" + name + "\"}");
                if (!config_.selection_file.empty()) {
                    std::ofstream(path(config_.selection_file), std::ios::trunc) << name << "\n";
                }
                return true;
            }
        }
        return false;
    }

    // Switches the SAP announcement of the output; off takes it back. Kept across restarts where `sap_file` is set.
    bool announce(const std::string& value) {
        if ((value != "on" && value != "off") || !multicast_output()) {
            return false;
        }
        if (value == "off") {
            announcer_.reset();
        } else if (!announcer_) {
            if (!start_announcer()) {
                return false;
            }
            announcer_->announce();
        }
        if (!config_.sap_file.empty()) {
            std::ofstream(path(config_.sap_file), std::ios::trunc) << value << "\n";
        }
        return true;
    }

    // One pass of the local interface.
    void serve() {
        if (api_) {
            api_->poll([this](const std::map<std::string, std::string>& request) { return handle(request); });
        }
    }

    std::string handle(const std::map<std::string, std::string>& request) {
        const auto value = [&](const char* name) {
            const auto found = request.find(name);
            return found == request.end() ? std::string() : found->second;
        };
        if (value("type") == "status.get") {
            return status();
        }
        if (value("type") == "events.get") {
            return events();
        }
        if (value("action") == "select") {
            return select(value("source")) ? api::answer("completed", "selected")
                                           : api::answer("rejected", "no such source, or failover is off");
        }
        if (value("action") == "sap") {
            return announce(value("value")) ? api::answer("completed", "announcement switched")
                                            : api::answer("rejected", "value is on or off, and output_rtp must be multicast");
        }
        return api::answer("rejected", "unknown request");
    }

    std::string status() const {
        const bool on_reserve = failover_.feed() != Feed::Primary;
        const std::size_t alarms = (silent() ? 1U : 0U) + (on_reserve ? 1U : 0U);
        std::ostringstream out;
        out << "{\"service\":\"synwave-mediad\",\"blocks\":" << blocks_ << ",\"alarms\":" << alarms
            << ",\"silent\":" << (silent() ? "true" : "false") << ",\"level_dbfs\":" << level_
            << ",\"buffer_ms\":" << primary_.drift().fill() * 1000 / config_.resampler.input_rate_hz << ",\"drift_ppm\":" << primary_.drift().ppm()
            << ",\"underruns\":" << primary_.drift().underruns() << ",\"dropped_frames\":" << primary_.drift().dropped_frames()
            << ",\"connections\":" << primary_.connections()
            << ",\"tcp_clients\":" << (fanout_ ? fanout_->clients() : 0) << ",\"output_errors\":" << file_out_.errors() + (sender_ ? sender_->errors() : 0);
        if (config_.failover) {
            out << ",\"source\":\"" << feed_name(failover_.feed()) << "\",\"selection\":\"" << selection_name(failover_.selection())
                << "\",\"switches\":" << switches_ << ",\"event_errors\":" << event_errors_;
        }
        if (multicast_output()) {
            out << ",\"sap\":" << (announcer_ ? "true" : "false");
        }
        if (primary_.assembler()) {
            const rtp::Counters& n = primary_.assembler()->counters();
            out << ",\"rtp\":{\"received\":" << n.received << ",\"lost\":" << n.lost << ",\"duplicated\":" << n.duplicated
                << ",\"late\":" << n.late << ",\"refused\":" << n.refused << ",\"restarts\":" << n.restarts << "}";
        }
        if (primary_.decoder()) {
            out << ",\"decoder_restarts\":" << primary_.decoder()->restarts()
                << ",\"decoder_dropped_bytes\":" << primary_.decoder()->dropped_bytes();
        }
        if (primary_.http()) {
            out << ",\"title\":\"" << escape(primary_.http()->title()) << "\"";
        }
        out << "}\n";
        return out.str();
    }

    bool write_status() const {
        if (config_.status_file.empty()) {
            return true;
        }
        const std::string target = path(config_.status_file);
        {
            std::ofstream out(target + ".tmp", std::ios::binary | std::ios::trunc);
            out << status();
            if (!out) {
                return false;
            }
        }
        std::error_code error;
        std::filesystem::rename(target + ".tmp", target, error);
        return !error;
    }

private:
    std::string path(const std::string& name) const {
        return (std::filesystem::path(directory_) / std::filesystem::path(name)).string();
    }

    bool multicast_output() const {
        sockaddr_in target{};
        return config_.output_rtp && tcp::detail::startup() && tcp::to_address(*config_.output_rtp, target) &&
               rtp::is_multicast(target);
    }

    bool start_announcer() {
        auto announcer = std::make_unique<sap::Announcer>();
        if (!announcer->open(*config_.output_rtp, config_.output_sap_name,
                             static_cast<std::uint8_t>(config_.output_rtp_payload_type), config_.resampler.output_rate_hz,
                             config_.rtp_interface)) {
            return false;
        }
        announcer_ = std::move(announcer);
        return true;
    }

    std::string open_reserve() {
        if (!config_.backup_input.empty()) {
            Config other = config_;
            if (!parse_input(config_.backup_input, other)) {
                return "bad backup_input";
            }
            if (!other.input_url && !other.input_srt) {
                other.decoder.clear();  // only compressed streams go through it
            }
            backup_ = std::make_unique<Input>();
            const std::string problem = backup_->open(other, directory_);
            if (!problem.empty()) {
                return "backup: " + problem;
            }
        }
        if (!config_.emergency_file.empty()) {
            Config other = config_;
            parse_input("file:" + config_.emergency_file, other);
            other.decoder.clear();
            emergency_ = std::make_unique<Input>();
            const std::string problem = emergency_->open(other, directory_);
            if (!problem.empty()) {
                return "emergency: " + problem;
            }
        }
        failover_ = Failover(config_.failover_times);
        if (!config_.selection_file.empty()) {
            std::ifstream in(path(config_.selection_file));
            std::string name;
            if (in >> name && name == "primary") {
                failover_.select(Selection::Primary);
            } else if (name == "backup" && backup_) {
                failover_.select(Selection::Backup);
            }
        }
        return std::string();
    }

    bool audible(const std::vector<float>& block) const { return dbfs(block) > config_.silence_dbfs; }

    // `block` comes in as the primary and leaves as the source in use.
    void switch_over(std::vector<float>& block) {
        std::vector<float> reserve;
        if (backup_) {
            backup_->pull(reserve);
        }
        Failover::Sources now;
        now.primary_good = audible(block);
        now.has_backup = backup_ != nullptr;
        now.backup_good = backup_ && audible(reserve);
        now.has_emergency = emergency_ != nullptr;
        const Failover::Change change = failover_.step(now, 1000 / kBlocksPerSecond);
        if (change.changed) {
            ++switches_;
            log_event(std::string("{\"event\":\"switch\",\"from\":\"") + feed_name(change.from) + "\",\"to\":\"" +
                      feed_name(change.to) + "\",\"reason\":\"" + change.reason + "\"}");
        }
        if (failover_.feed() == Feed::Backup) {
            block = reserve;
        } else if (failover_.feed() == Feed::Emergency) {
            block.clear();
            emergency_->pull(block);
        } else if (failover_.feed() == Feed::Silence) {
            std::fill(block.begin(), block.end(), 0.0F);
        }
    }

    // One line per event, with the time first. Past its size the file is renamed to *.1 and started again.
    void log_event(const std::string& event) {
        const std::int64_t now =
            clock_ ? *clock_
                   : std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const std::string line = "{\"t\":" + std::to_string(now) + "," + event.substr(1);
        recent_.push_back(line);
        if (recent_.size() > 32) {
            recent_.erase(recent_.begin());
        }
        if (config_.events_file.empty()) {
            return;
        }
        const std::string target = path(config_.events_file);
        std::error_code error;
        const auto size = std::filesystem::file_size(target, error);
        if (!error && size + line.size() > static_cast<std::uint64_t>(config_.events_max_kb) * 1024) {
            std::filesystem::rename(target, target + ".1", error);
        }
        std::ofstream out(target, std::ios::binary | std::ios::app);
        out << line << "\n";
        out.flush();
        if (!out) {
            ++event_errors_;
        }
    }

    // The last events held in memory, newest last.
    std::string events() const {
        std::string out = "{\"v\":1,\"status\":\"completed\",\"events\":[";
        for (std::size_t i = 0; i < recent_.size(); ++i) {
            out += (i == 0 ? "" : ",") + recent_[i];
        }
        return out + "]}\n";
    }

    static double dbfs(const std::vector<float>& block) {
        double sum = 0.0;
        for (const float v : block) {
            sum += static_cast<double>(v) * static_cast<double>(v);
        }
        return std::max(-120.0, 10.0 * std::log10(sum / static_cast<double>(std::max<std::size_t>(1, block.size())) + 1e-12));
    }

    // The title comes from the network: what cannot stand in a JSON string is replaced.
    static std::string escape(const std::string& value) {
        std::string out;
        for (const char c : value) {
            if (c == '"' || c == '\\') {
                out.push_back('\\');
                out.push_back(c);
            } else if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7F) {
                out.push_back('?');
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    void meter(const std::vector<float>& block) {
        level_ = dbfs(block);
        quiet_blocks_ = level_ <= config_.silence_dbfs ? quiet_blocks_ + 1 : 0;
    }

    Config config_;
    std::string directory_;
    std::size_t block_ = 480;
    Input primary_;
    std::unique_ptr<Input> backup_;
    std::unique_ptr<Input> emergency_;
    Failover failover_;
    std::unique_ptr<api::LineServer> api_;
    std::vector<std::string> recent_;
    std::optional<std::int64_t> clock_;
    std::uint64_t switches_ = 0;
    std::size_t event_errors_ = 0;
    std::unique_ptr<StereoResampler> resampler_;
    std::unique_ptr<tcp::Fanout> fanout_;
    std::unique_ptr<rtp::Sender> sender_;
    std::unique_ptr<sap::Announcer> announcer_;
    RollingFile file_out_;
    double level_ = -120.0;
    std::uint64_t quiet_blocks_ = 0;
    std::uint64_t blocks_ = 0;
};

}  // namespace synwave::media::service
