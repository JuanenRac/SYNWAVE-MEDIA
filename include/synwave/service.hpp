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
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "synwave/drift.hpp"
#include "synwave/resampler.hpp"
#include "synwave/resampler_config.hpp"
#include "synwave/tcp.hpp"

namespace synwave::media::service {

// The audio input of a chain as a service: PCM from a TCP source, a file or a test tone, the drift of the source taken up,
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
};

// Reads "key = value" lines; the keys of the resampler are those of docs/examples/resampler.conf. An empty string on
// success; otherwise `config` is left unchanged and the string names the problem.
inline std::string parse_config(std::string_view source, Config& config) {
    Config c;
    std::string resampler_lines;
    std::istringstream lines{std::string(source)};
    std::string raw;
    std::size_t number = 0;
    bool has_input = false;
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
            if (value.rfind("file:", 0) == 0 && value.size() > 5) {
                c.input_file = value.substr(5);
            } else if (value.rfind("tone:", 0) == 0) {
                ok = text::to_double(std::string_view(value).substr(5), c.tone_hz) && c.tone_hz > 0.0 && c.tone_hz < 96000.0;
            } else {
                ok = value.rfind("tcp:", 0) == 0 && tcp::parse_endpoint(std::string_view(value).substr(4), endpoint);
                c.input_listen = endpoint;
            }
        } else if (key == "input_format") {
            format(c.input_format);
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

class Service {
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
        resampler_ = std::make_unique<StereoResampler>(config.resampler);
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
        if (source_) {
            receive();
            drift_->pull(block_, block);
        } else {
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
        ++blocks_;
    }

    std::uint64_t blocks() const { return blocks_; }
    bool silent() const { return quiet_blocks_ >= static_cast<std::uint64_t>(config_.silence_seconds) * kBlocksPerSecond; }
    const DriftBuffer& drift() const { return *drift_; }

    std::string status() const {
        const std::size_t alarms = (silent() ? 1U : 0U);
        std::ostringstream out;
        out << "{\"service\":\"synwave-mediad\",\"blocks\":" << blocks_ << ",\"alarms\":" << alarms
            << ",\"silent\":" << (silent() ? "true" : "false") << ",\"level_dbfs\":" << level_
            << ",\"buffer_ms\":" << drift_->fill() * 1000 / config_.resampler.input_rate_hz << ",\"drift_ppm\":" << drift_->ppm()
            << ",\"underruns\":" << drift_->underruns() << ",\"dropped_frames\":" << drift_->dropped_frames()
            << ",\"connections\":" << (source_ ? source_->connections() : 0)
            << ",\"tcp_clients\":" << (fanout_ ? fanout_->clients() : 0) << ",\"output_errors\":" << file_out_.errors() << "}\n";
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

    void receive() {
        source_->poll(pending_, 1U << 18);
        const std::size_t frame = sample_bytes(config_.input_format) * config_.channels;
        const std::size_t frames = pending_.size() / frame;
        std::vector<float> samples;
        samples.reserve(2 * frames);
        decode(pending_.data(), frames, config_.input_format, config_.channels, samples);
        drift_->push(samples.data(), frames);
        pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(frames * frame));
    }

    void meter(const std::vector<float>& block) {
        double sum = 0.0;
        for (const float v : block) {
            sum += static_cast<double>(v) * static_cast<double>(v);
        }
        level_ = std::max(-120.0, 10.0 * std::log10(sum / static_cast<double>(block.size()) + 1e-12));
        quiet_blocks_ = level_ <= config_.silence_dbfs ? quiet_blocks_ + 1 : 0;
    }

    Config config_;
    std::string directory_;
    std::size_t block_ = 480;
    std::unique_ptr<DriftBuffer> drift_;
    std::unique_ptr<StereoResampler> resampler_;
    std::unique_ptr<tcp::Source> source_;
    std::unique_ptr<tcp::Fanout> fanout_;
    RollingFile file_out_;
    std::vector<float> file_;  // stereo
    std::size_t at_ = 0;
    double phase_ = 0.0;
    Bytes pending_;
    double level_ = -120.0;
    std::uint64_t quiet_blocks_ = 0;
    std::uint64_t blocks_ = 0;
};

}  // namespace synwave::media::service
