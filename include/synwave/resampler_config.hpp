// =============================================================================
// SYNWAVE - include/synwave/resampler_config.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <numeric>
#include <string>
#include <string_view>

namespace synwave::media {

constexpr std::uint32_t kMinSampleRateHz = 8000;
constexpr std::uint32_t kMaxSampleRateHz = 768000;
constexpr std::size_t kMaxTableEntries = 4000000;

// Settings of the resampler. The defaults take a 48 kHz stream to the 192 kHz that the FM path of SYNWAVE-ENCODER works at.
// Every value can be set from a configuration text (see parse_resampler_config).
struct ResamplerConfig {
    std::uint32_t input_rate_hz = 48000;
    std::uint32_t output_rate_hz = 192000;
    double passband_edge_hz = 15000.0;         // flat (within 0.1 dB) up to here
    double stopband_attenuation_db = 90.0;     // images and aliases are held at least this far below the signal
    std::uint32_t max_up_factor = 1024;        // largest up-sampling factor after the rates are reduced; bounds the filter table
};

// The ratio between the rates reduced to lowest terms: output = input * up / down.
struct Ratio {
    std::uint32_t up = 1;
    std::uint32_t down = 1;
};

inline Ratio ratio_of(std::uint32_t input_rate_hz, std::uint32_t output_rate_hz) {
    const std::uint32_t divisor = std::gcd(input_rate_hz, output_rate_hz);
    if (divisor == 0) {
        return Ratio{};
    }
    return Ratio{output_rate_hz / divisor, input_rate_hz / divisor};
}

// The half-length, in input samples, of the filter that the resampler designs for this configuration (0 when the rates are equal
// and the signal passes through). Assumes a configuration that validates.
inline std::size_t filter_half_length(const ResamplerConfig& c) {
    if (c.input_rate_hz == c.output_rate_hz) {
        return 0;
    }
    const Ratio ratio = ratio_of(c.input_rate_hz, c.output_rate_hz);
    const double stop = 0.5 * static_cast<double>(c.input_rate_hz < c.output_rate_hz ? c.input_rate_hz : c.output_rate_hz);
    const double taps_per_phase =
        (c.stopband_attenuation_db - 7.95) * static_cast<double>(c.input_rate_hz) / (14.36 * (stop - c.passband_edge_hz));
    const double half = std::ceil((taps_per_phase - 1.0 / static_cast<double>(ratio.up)) / 2.0);
    if (half < 4.0) {
        return 4;
    }
    return half > 10000000.0 ? static_cast<std::size_t>(10000000) : static_cast<std::size_t>(half);
}

// An empty string when the configuration is usable, otherwise the first problem found.
inline std::string validate(const ResamplerConfig& c) {
    if (c.input_rate_hz < kMinSampleRateHz || c.input_rate_hz > kMaxSampleRateHz) {
        return "input_sample_rate_hz must be between 8000 and 768000";
    }
    if (c.output_rate_hz < kMinSampleRateHz || c.output_rate_hz > kMaxSampleRateHz) {
        return "output_sample_rate_hz must be between 8000 and 768000";
    }
    if (c.max_up_factor < 1 || c.max_up_factor > 4096) {
        return "max_up_factor must be between 1 and 4096";
    }
    if (!(c.stopband_attenuation_db >= 40.0 && c.stopband_attenuation_db <= 140.0)) {
        return "stopband_attenuation_db must be between 40 and 140";
    }
    if (c.input_rate_hz == c.output_rate_hz) {
        return std::string();
    }
    const double stop = 0.5 * static_cast<double>(c.input_rate_hz < c.output_rate_hz ? c.input_rate_hz : c.output_rate_hz);
    if (!(c.passband_edge_hz > 0.0 && c.passband_edge_hz < stop)) {
        return "passband_edge_hz must be above 0 and below half of the lower of the two rates";
    }
    const Ratio ratio = ratio_of(c.input_rate_hz, c.output_rate_hz);
    if (ratio.up > c.max_up_factor) {
        return "the up-sampling factor of these rates is larger than max_up_factor";
    }
    if (static_cast<std::size_t>(ratio.up) * (2 * filter_half_length(c) + 1) > kMaxTableEntries) {
        return "the filter would be too large: move passband_edge_hz away from the band edge or lower stopband_attenuation_db";
    }
    return std::string();
}

namespace text {

inline std::string_view trim(std::string_view value) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!value.empty() && blank(value.front())) {
        value.remove_prefix(1);
    }
    while (!value.empty() && blank(value.back())) {
        value.remove_suffix(1);
    }
    return value;
}

inline bool to_double(std::string_view value, double& out) {
    const std::string copy(value);
    char* end = nullptr;
    const double parsed = std::strtod(copy.c_str(), &end);
    if (copy.empty() || end != copy.c_str() + copy.size() || !std::isfinite(parsed)) {
        return false;
    }
    out = parsed;
    return true;
}

inline bool to_unsigned(std::string_view value, unsigned long limit, unsigned long& out) {
    const std::string copy(value);
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(copy.c_str(), &end, 10);
    if (copy.empty() || copy.front() == '-' || copy.front() == '+' || end != copy.c_str() + copy.size() || parsed > limit) {
        return false;
    }
    out = parsed;
    return true;
}

}  // namespace text

// Reads "key = value" lines ('#' starts a comment line) over the defaults. On success the result is stored in `config` and the
// returned string is empty; otherwise `config` is left unchanged and the string names the line and the problem. The result is
// also validated.
inline std::string parse_resampler_config(std::string_view source, ResamplerConfig& config) {
    ResamplerConfig c;
    std::size_t number = 0;
    std::size_t start = 0;
    while (start <= source.size()) {
        std::size_t end = source.find('\n', start);
        if (end == std::string_view::npos) {
            end = source.size();
        }
        const std::string_view line = text::trim(source.substr(start, end - start));
        start = end + 1;
        ++number;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const std::string where = "line " + std::to_string(number) + ": ";
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            return where + "expected key = value";
        }
        const std::string_view key = text::trim(line.substr(0, equals));
        const std::string_view value = text::trim(line.substr(equals + 1));
        unsigned long whole = 0;
        bool ok = true;
        if (key == "input_sample_rate_hz") {
            ok = text::to_unsigned(value, 4000000UL, whole);
            c.input_rate_hz = static_cast<std::uint32_t>(whole);
        } else if (key == "output_sample_rate_hz") {
            ok = text::to_unsigned(value, 4000000UL, whole);
            c.output_rate_hz = static_cast<std::uint32_t>(whole);
        } else if (key == "passband_edge_hz") {
            ok = text::to_double(value, c.passband_edge_hz);
        } else if (key == "stopband_attenuation_db") {
            ok = text::to_double(value, c.stopband_attenuation_db);
        } else if (key == "max_up_factor") {
            ok = text::to_unsigned(value, 1000000UL, whole);
            c.max_up_factor = static_cast<std::uint32_t>(whole);
        } else {
            return where + "unknown key " + std::string(key);
        }
        if (!ok) {
            return where + "bad value for " + std::string(key);
        }
    }
    const std::string problem = validate(c);
    if (!problem.empty()) {
        return problem;
    }
    config = c;
    return std::string();
}

// The configuration that takes a stream at `input_rate_hz` to the rate SYNWAVE-ENCODER asks for (its `fm_audio_rate_hz`). The
// two repositories share no code: the encoder's number is simply passed in here by the caller that wires them together.
inline ResamplerConfig config_for_encoder(std::uint32_t input_rate_hz, std::uint32_t encoder_audio_rate_hz) {
    ResamplerConfig c;
    c.input_rate_hz = input_rate_hz;
    c.output_rate_hz = encoder_audio_rate_hz;
    return c;
}

}  // namespace synwave::media
