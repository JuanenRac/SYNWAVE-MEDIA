// =============================================================================
// SYNWAVE - include/synwave/resampler.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "synwave/resampler_config.hpp"

namespace synwave::media {

// A high-quality resampler for one channel of audio between two rational-related sample rates (32, 44.1, 48, 88.2 and 96 kHz to
// 192 kHz, or any other pair that validates).
//
// It is a polyphase filter bank built from one Kaiser-windowed sinc prototype. The prototype is designed for the passband edge
// and the attenuation of the configuration; its cut-off lies half way between the passband edge and the lower of the two Nyquist
// frequencies, so that images (when raising the rate) and aliases (when lowering it) start where the stop band does. The
// coefficient table is computed once, in the constructor. Samples are floats nominally between -1 and +1; the filter does not
// clip, so a full-scale input can overshoot slightly at the output.
//
// The input arrives in blocks of any size, including one sample at a time: the output does not depend on how the stream is cut.
// The latency is fixed and declared by latency_input_samples(). When the two rates are equal the signal passes unchanged and the
// latency is zero.
class Resampler {
public:
    explicit Resampler(const ResamplerConfig& config) : config_(config) {
        const std::string problem = validate(config);
        if (!problem.empty()) {
            throw std::invalid_argument(problem);
        }
        ratio_ = ratio_of(config.input_rate_hz, config.output_rate_hz);
        if (config.input_rate_hz == config.output_rate_hz) {
            passthrough_ = true;
            return;
        }
        half_ = filter_half_length(config);
        taps_ = 2 * half_ + 1;
        design();
        reset();
    }

    // Appends the output for `count` input samples to `out`. The outputs that need input that has not arrived yet are produced by a
    // later call.
    void process(const float* in, std::size_t count, std::vector<float>& out) {
        if (count == 0) {
            return;
        }
        if (passthrough_) {
            out.insert(out.end(), in, in + count);
            return;
        }
        history_.insert(history_.end(), in, in + count);
        total_in_ += count;
        const std::uint64_t up = ratio_.up;
        const std::uint64_t down = ratio_.down;
        for (;;) {
            const std::uint64_t position = next_out_ * down;
            const std::uint64_t newest = position / up;
            if (newest >= total_in_) {
                break;
            }
            const double* coefficients = &table_[static_cast<std::size_t>(position % up) * taps_];
            const std::size_t at = static_cast<std::size_t>(static_cast<std::int64_t>(newest) - base_);
            double sum = 0.0;
            for (std::size_t t = 0; t < taps_; ++t) {
                sum += coefficients[t] * static_cast<double>(history_[at - t]);
            }
            out.push_back(static_cast<float>(sum));
            ++next_out_;
        }
        const std::int64_t keep_from = static_cast<std::int64_t>((next_out_ * down) / up) - static_cast<std::int64_t>(2 * half_);
        if (keep_from > base_) {
            const std::size_t drop = std::min(static_cast<std::size_t>(keep_from - base_), history_.size());
            history_.erase(history_.begin(), history_.begin() + static_cast<std::ptrdiff_t>(drop));
            base_ += static_cast<std::int64_t>(drop);
        }
    }

    void process(const std::vector<float>& in, std::vector<float>& out) { process(in.data(), in.size(), out); }

    // Back to the state of a new resampler: silence before the first sample.
    void reset() {
        next_out_ = 0;
        total_in_ = 0;
        base_ = -static_cast<std::int64_t>(2 * half_);
        history_.assign(2 * half_, 0.0F);
    }

    const ResamplerConfig& config() const { return config_; }
    std::uint32_t up_factor() const { return ratio_.up; }
    std::uint32_t down_factor() const { return ratio_.down; }
    bool passthrough() const { return passthrough_; }
    std::size_t taps_per_phase() const { return passthrough_ ? 1 : taps_; }

    // Delay of the output, in input samples: a feature at input time t appears at output time t + latency. It is exact, the same
    // for every frequency (the filter has linear phase).
    std::size_t latency_input_samples() const { return half_; }
    double latency_seconds() const { return static_cast<double>(half_) / static_cast<double>(config_.input_rate_hz); }
    double latency_output_samples() const { return latency_seconds() * static_cast<double>(config_.output_rate_hz); }

private:
    static double bessel_i0(double x) {
        const double quarter = 0.25 * x * x;
        double term = 1.0;
        double sum = 1.0;
        for (int k = 1; k < 200; ++k) {
            term *= quarter / (static_cast<double>(k) * static_cast<double>(k));
            sum += term;
            if (term < sum * 1e-17) {
                break;
            }
        }
        return sum;
    }

    void design() {
        const double up = static_cast<double>(ratio_.up);
        const double high_rate = static_cast<double>(config_.input_rate_hz) * up;
        const double stop = 0.5 * static_cast<double>(std::min(config_.input_rate_hz, config_.output_rate_hz));
        const double cutoff = 0.5 * (config_.passband_edge_hz + stop);
        const double attenuation = config_.stopband_attenuation_db;
        double beta = 0.0;
        if (attenuation > 50.0) {
            beta = 0.1102 * (attenuation - 8.7);
        } else if (attenuation > 21.0) {
            beta = 0.5842 * std::pow(attenuation - 21.0, 0.4) + 0.07886 * (attenuation - 21.0);
        }
        const double pi = 3.14159265358979323846;
        const std::size_t length = 2 * half_ * ratio_.up + 1;
        const double centre = static_cast<double>(half_) * up;
        const double scale_beta = bessel_i0(beta);
        std::vector<double> prototype(length);
        double total = 0.0;
        for (std::size_t i = 0; i < length; ++i) {
            const double n = static_cast<double>(i) - centre;
            const double x = 2.0 * cutoff / high_rate * n;
            const double sinc = (n == 0.0) ? 1.0 : std::sin(pi * x) / (pi * x);
            const double ratio = n / centre;
            const double window = bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - ratio * ratio))) / scale_beta;
            prototype[i] = 2.0 * cutoff / high_rate * sinc * window;
            total += prototype[i];
        }
        const double gain = up / total;
        table_.assign(static_cast<std::size_t>(ratio_.up) * taps_, 0.0);
        for (std::size_t phase = 0; phase < ratio_.up; ++phase) {
            for (std::size_t t = 0; t < taps_; ++t) {
                const std::size_t index = phase + t * ratio_.up;
                if (index < length) {
                    table_[phase * taps_ + t] = prototype[index] * gain;
                }
            }
        }
    }

    ResamplerConfig config_;
    Ratio ratio_;
    bool passthrough_ = false;
    std::size_t half_ = 0;
    std::size_t taps_ = 1;
    std::vector<double> table_;
    std::vector<float> history_;   // input samples from absolute index base_ (those before the first sample are zero)
    std::int64_t base_ = 0;
    std::uint64_t total_in_ = 0;
    std::uint64_t next_out_ = 0;
};

// The two channels of a stereo stream, each through its own resampler. This is the shape SYNWAVE-ENCODER works with after it has
// decoded the PCM and split the channels: two equally long arrays of floats. A mono source is passed as both channels.
class StereoResampler {
public:
    explicit StereoResampler(const ResamplerConfig& config) : left_(config), right_(config) {}

    // False, with nothing done, when the channels differ in length. The output is appended to `out_left` and `out_right`, which
    // always end up equally long.
    bool process(const float* left, const float* right, std::size_t count, std::vector<float>& out_left,
                 std::vector<float>& out_right) {
        left_.process(left, count, out_left);
        right_.process(right, count, out_right);
        return true;
    }

    bool process(const std::vector<float>& left, const std::vector<float>& right, std::vector<float>& out_left,
                 std::vector<float>& out_right) {
        if (left.size() != right.size()) {
            return false;
        }
        return process(left.data(), right.data(), left.size(), out_left, out_right);
    }

    void reset() {
        left_.reset();
        right_.reset();
    }

    const Resampler& channel() const { return left_; }

private:
    Resampler left_;
    Resampler right_;
};

}  // namespace synwave::media
