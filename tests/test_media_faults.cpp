// =============================================================================
// SYNWAVE - tests/test_media_faults.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Faults in the signal: a sample that is not a number or not finite, a full-scale square wave, and a fault in one channel of
// a stereo stream. Every case is deterministic: fixed seeds, no clock, no files. A filter output is a weighted sum of the
// 2 * half + 1 newest input samples, so a bad sample can only reach the outputs whose window holds it, and the tests check
// exactly that window.
#include "synwave/resampler.hpp"
#include "synwave/sample_buffer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

#include "check.hpp"

namespace {

using synwave::media::Ratio;
using synwave::media::Resampler;
using synwave::media::ResamplerConfig;
using synwave::media::SampleBuffer;
using synwave::media::StereoResampler;

ResamplerConfig make(std::uint32_t in, std::uint32_t out) {
    ResamplerConfig config;
    config.input_rate_hz = in;
    config.output_rate_hz = out;
    return config;
}

std::vector<float> noise(std::size_t count, std::uint32_t seed) {
    std::mt19937 generator(seed);
    std::vector<float> x(count);
    for (float& sample : x) {
        sample = static_cast<float>(static_cast<int>(generator() % 20001U) - 10000) / 20000.0F;
    }
    return x;
}

std::vector<float> run(const ResamplerConfig& config, const std::vector<float>& in) {
    Resampler resampler(config);
    std::vector<float> out;
    resampler.process(in, out);
    return out;
}

// The output k of a stream reads the input samples newest - 2 * half .. newest, with newest = k * down / up.
bool reached_by(const Resampler& resampler, std::size_t k, std::size_t bad_index) {
    const std::uint64_t newest = static_cast<std::uint64_t>(k) * resampler.down_factor() / resampler.up_factor();
    const std::uint64_t window = 2 * resampler.latency_input_samples();
    return bad_index <= newest && newest <= bad_index + window;
}

int test_a_bad_sample_only_reaches_its_window() {
    const float bad_values[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity()};
    for (const ResamplerConfig& config : {make(48000, 192000), make(192000, 48000), make(44100, 48000)}) {
        const Resampler probe(config);
        for (const float bad : bad_values) {
            std::vector<float> in = noise(1500, 21U);
            const std::size_t bad_index = 400;
            in[bad_index] = bad;
            const std::vector<float> out = run(config, in);
            CHECK(!out.empty());
            std::size_t reached = 0;
            for (std::size_t k = 0; k < out.size(); ++k) {
                if (reached_by(probe, k, bad_index)) {
                    ++reached;
                    CHECK(!std::isfinite(out[k]));
                } else {
                    CHECK(std::isfinite(out[k]));
                }
            }
            CHECK(reached > 0);
            CHECK(reached < out.size());
        }
    }
    return 0;
}

int test_the_output_before_and_after_a_bad_sample_equals_a_clean_stream() {
    const ResamplerConfig config = make(48000, 192000);
    const Resampler probe(config);
    const std::vector<float> clean = noise(1500, 5U);
    std::vector<float> faulty = clean;
    faulty[300] = std::numeric_limits<float>::quiet_NaN();
    const std::vector<float> a = run(config, clean);
    const std::vector<float> b = run(config, faulty);
    CHECK(a.size() == b.size());
    for (std::size_t k = 0; k < a.size(); ++k) {
        if (!reached_by(probe, k, 300)) {
            CHECK(a[k] == b[k]);
        }
    }
    return 0;
}

int test_a_reset_clears_a_bad_sample() {
    const ResamplerConfig config = make(44100, 192000);
    const std::vector<float> clean = noise(800, 8U);
    Resampler resampler(config);
    std::vector<float> poisoned(clean.size(), std::numeric_limits<float>::quiet_NaN());
    std::vector<float> out;
    resampler.process(poisoned, out);
    CHECK(!out.empty());
    for (const float v : out) {
        CHECK(std::isnan(v));
    }
    resampler.reset();
    out.clear();
    resampler.process(clean, out);
    CHECK(out == run(config, clean));
    return 0;
}

int test_a_bad_sample_in_a_pass_through_stream_stays_in_place() {
    Resampler same(make(48000, 48000));
    std::vector<float> in = noise(50, 2U);
    in[10] = std::numeric_limits<float>::quiet_NaN();
    in[20] = std::numeric_limits<float>::infinity();
    std::vector<float> out;
    same.process(in, out);
    CHECK(out.size() == in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (i == 10) {
            CHECK(std::isnan(out[i]));
        } else if (i == 20) {
            CHECK(std::isinf(out[i]) && out[i] > 0.0F);
        } else {
            CHECK(out[i] == in[i]);
        }
    }
    return 0;
}

int test_a_full_scale_square_wave_overshoots_only_a_little() {
    for (const ResamplerConfig& config : {make(48000, 192000), make(44100, 192000), make(96000, 192000)}) {
        std::vector<float> in(4000);
        for (std::size_t i = 0; i < in.size(); ++i) {
            in[i] = (i / 24) % 2 == 0 ? 1.0F : -1.0F;
        }
        const std::vector<float> out = run(config, in);
        CHECK(!out.empty());
        float peak = 0.0F;
        for (const float v : out) {
            CHECK(std::isfinite(v));
            peak = std::max(peak, std::fabs(v));
        }
        CHECK(peak < 1.5F);  // the filter does not clip: the edges ring, but a stable filter stays well under 1.5
        CHECK(peak > 0.9F);
    }
    return 0;
}

int test_tiny_and_denormal_samples_stay_finite() {
    const ResamplerConfig config = make(48000, 192000);
    std::vector<float> in(600, std::numeric_limits<float>::denorm_min());
    in[100] = std::numeric_limits<float>::min();
    in[200] = -std::numeric_limits<float>::denorm_min();
    for (const float v : run(config, in)) {
        CHECK(std::isfinite(v));
        CHECK(std::fabs(v) < 1e-30F);
    }
    return 0;
}

int test_a_fault_in_one_channel_does_not_reach_the_other() {
    const ResamplerConfig config = make(48000, 192000);
    std::vector<float> left = noise(1000, 31U);
    const std::vector<float> right = noise(1000, 32U);
    left[500] = std::numeric_limits<float>::quiet_NaN();
    StereoResampler stereo(config);
    std::vector<float> out_left;
    std::vector<float> out_right;
    CHECK(stereo.process(left, right, out_left, out_right));
    CHECK(out_left.size() == out_right.size());
    CHECK(out_right == run(config, right));
    bool any_bad = false;
    for (const float v : out_left) {
        any_bad = any_bad || !std::isfinite(v);
    }
    CHECK(any_bad);
    return 0;
}

int test_the_sample_buffer_keeps_values_that_are_not_finite_in_order() {
    SampleBuffer buffer(3);
    buffer.push(std::numeric_limits<float>::quiet_NaN());
    buffer.push(std::numeric_limits<float>::infinity());
    buffer.push(-0.0F);
    CHECK(buffer.size() == 3 && buffer.dropped() == 0);
    const auto first = buffer.pop();
    CHECK(first.has_value() && std::isnan(*first));
    const auto second = buffer.pop();
    CHECK(second.has_value() && std::isinf(*second) && *second > 0.0F);
    const auto third = buffer.pop();
    CHECK(third.has_value() && *third == 0.0F && std::signbit(*third));
    CHECK(!buffer.pop().has_value());
    // A full buffer drops the oldest even when that one is a NaN.
    buffer.push(std::numeric_limits<float>::quiet_NaN());
    buffer.push(1.0F);
    buffer.push(2.0F);
    buffer.push(3.0F);
    CHECK(buffer.dropped() == 1);
    const auto kept = buffer.pop();
    CHECK(kept.has_value() && *kept == 1.0F);
    return 0;
}

int test_the_ratio_used_by_the_window_check_is_the_one_of_the_resampler() {
    const Resampler r(make(44100, 48000));
    const Ratio ratio = synwave::media::ratio_of(44100, 48000);
    CHECK(r.up_factor() == ratio.up && r.down_factor() == ratio.down);
    CHECK(ratio.up == 160 && ratio.down == 147);
    return 0;
}

}  // namespace

int main() {
    if (test_a_bad_sample_only_reaches_its_window() != 0 ||
        test_the_output_before_and_after_a_bad_sample_equals_a_clean_stream() != 0 || test_a_reset_clears_a_bad_sample() != 0 ||
        test_a_bad_sample_in_a_pass_through_stream_stays_in_place() != 0 ||
        test_a_full_scale_square_wave_overshoots_only_a_little() != 0 || test_tiny_and_denormal_samples_stay_finite() != 0 ||
        test_a_fault_in_one_channel_does_not_reach_the_other() != 0 ||
        test_the_sample_buffer_keeps_values_that_are_not_finite_in_order() != 0 ||
        test_the_ratio_used_by_the_window_check_is_the_one_of_the_resampler() != 0) {
        return 1;
    }
    return 0;
}
