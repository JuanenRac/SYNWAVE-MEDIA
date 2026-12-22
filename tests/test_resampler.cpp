// =============================================================================
// SYNWAVE - tests/test_resampler.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/resampler.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include "check.hpp"

namespace {

namespace test = synwave::test;
using synwave::media::Resampler;
using synwave::media::ResamplerConfig;
using synwave::media::StereoResampler;

constexpr std::uint32_t kInputRates[] = {32000, 44100, 48000, 88200, 96000};
constexpr double kAmplitude = 0.5;

ResamplerConfig make(std::uint32_t in, std::uint32_t out) {
    ResamplerConfig config;
    config.input_rate_hz = in;
    config.output_rate_hz = out;
    return config;
}

std::vector<float> tone(double hz, std::uint32_t rate, std::size_t count) {
    std::vector<float> x(count);
    for (std::size_t n = 0; n < count; ++n) {
        x[n] = static_cast<float>(kAmplitude * std::sin(test::kTwoPi * hz * static_cast<double>(n) / static_cast<double>(rate)));
    }
    return x;
}

// Noise from a generator with a fixed seed: the same samples on every machine.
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

// The settled part of the output: a tenth of a second after the first tenth, which holds a whole number of periods of any
// frequency that is a multiple of 10 Hz.
std::vector<double> settled(const std::vector<float>& y, std::uint32_t out_rate) {
    const std::size_t length = out_rate / 10;
    return std::vector<double>(y.begin() + static_cast<std::ptrdiff_t>(length), y.begin() + static_cast<std::ptrdiff_t>(2 * length));
}

// A 0.4 s tone at `hz`, resampled, and its settled part.
std::vector<double> tone_through(double hz, std::uint32_t in, std::uint32_t out) {
    return settled(run(make(in, out), tone(hz, in, in / 5 * 2)), out);
}

int test_flat_response() {
    struct Pair {
        std::uint32_t in;
        std::uint32_t out;
    };
    std::vector<Pair> pairs;
    for (const std::uint32_t rate : kInputRates) {
        pairs.push_back({rate, 192000});
    }
    pairs.push_back({44100, 96000});
    pairs.push_back({48000, 96000});
    pairs.push_back({96000, 48000});
    const double tones[] = {100.0, 1000.0, 5000.0, 10000.0, 14000.0, 15000.0};
    for (const Pair& pair : pairs) {
        for (const double hz : tones) {
            const double gain = test::decibels(test::amplitude(tone_through(hz, pair.in, pair.out), hz, pair.out) / kAmplitude);
            if (!(std::fabs(gain) < 0.1)) {
                std::printf("flat response: %u -> %u at %.0f Hz is %.4f dB\n", static_cast<unsigned>(pair.in),
                            static_cast<unsigned>(pair.out), hz, gain);
                return 1;
            }
        }
    }
    return 0;
}

int test_image_rejection() {
    const std::uint32_t out = 192000;
    for (const std::uint32_t in : kInputRates) {
        for (const double hz : {10000.0, 15000.0}) {
            const std::vector<double> y = tone_through(hz, in, out);
            for (int k = 1; k <= 3; ++k) {
                for (const double sign : {-1.0, 1.0}) {
                    const double image = static_cast<double>(k) * static_cast<double>(in) + sign * hz;
                    if (image <= 0.0 || image >= static_cast<double>(out) / 2.0) {
                        continue;
                    }
                    const double level = test::decibels(test::amplitude(y, image, out) / kAmplitude + 1e-12);
                    if (!(level < -85.0)) {
                        std::printf("image rejection: %u Hz in, tone %.0f Hz, image at %.0f Hz is %.1f dB\n", static_cast<unsigned>(in),
                                    hz, image, level);
                        return 1;
                    }
                }
            }
        }
    }
    return 0;
}

// Total harmonic distortion plus noise of a 1 kHz tone: what is left of the output after the fitted sine is taken away.
int test_thd_plus_noise() {
    const std::uint32_t out = 192000;
    for (const std::uint32_t in : kInputRates) {
        const std::vector<double> y = tone_through(1000.0, in, out);
        double a = 0.0;
        double b = 0.0;
        for (std::size_t n = 0; n < y.size(); ++n) {
            const double angle = test::kTwoPi * 1000.0 * static_cast<double>(n) / static_cast<double>(out);
            a += y[n] * std::cos(angle);
            b += y[n] * std::sin(angle);
        }
        a = 2.0 * a / static_cast<double>(y.size());
        b = 2.0 * b / static_cast<double>(y.size());
        double residual = 0.0;
        for (std::size_t n = 0; n < y.size(); ++n) {
            const double angle = test::kTwoPi * 1000.0 * static_cast<double>(n) / static_cast<double>(out);
            const double e = y[n] - a * std::cos(angle) - b * std::sin(angle);
            residual += e * e;
        }
        const double rms_residual = std::sqrt(residual / static_cast<double>(y.size()));
        const double rms_signal = std::hypot(a, b) / std::sqrt(2.0);
        const double thd_n = test::decibels(rms_residual / rms_signal);
        if (!(thd_n < -90.0)) {
            std::printf("THD+N: %u Hz in is %.1f dB\n", static_cast<unsigned>(in), thd_n);
            return 1;
        }
    }
    return 0;
}

// The declared latency is where the peak of the impulse response lies, and it stays within the figure documented (3 ms).
int test_latency() {
    for (const std::uint32_t in : kInputRates) {
        const ResamplerConfig config = make(in, 192000);
        Resampler resampler(config);
        CHECK(resampler.latency_seconds() < 0.003);
        CHECK(resampler.latency_input_samples() > 0);
        std::vector<float> impulse(600, 0.0F);
        impulse[0] = 1.0F;
        std::vector<float> y;
        resampler.process(impulse, y);
        std::size_t peak = 0;
        for (std::size_t n = 0; n < y.size(); ++n) {
            if (std::fabs(y[n]) > std::fabs(y[peak])) {
                peak = n;
            }
        }
        const double expected = resampler.latency_output_samples();
        if (!(std::fabs(static_cast<double>(peak) - expected) <= 1.0)) {
            std::printf("latency: %u Hz in, peak at %zu, declared %.2f\n", static_cast<unsigned>(in), peak, expected);
            return 1;
        }
    }
    return 0;
}

int test_output_count() {
    for (const ResamplerConfig& config : {make(44100, 192000), make(192000, 48000), make(48000, 192000)}) {
        const std::uint64_t up = synwave::media::ratio_of(config.input_rate_hz, config.output_rate_hz).up;
        const std::uint64_t down = synwave::media::ratio_of(config.input_rate_hz, config.output_rate_hz).down;
        for (const std::size_t count : {0U, 1U, 2U, 5U, 100U, 1001U}) {
            const std::vector<float> in(count, 0.25F);
            const std::vector<float> out = run(config, in);
            CHECK(out.size() == (count * up + down - 1) / down);
        }
    }
    return 0;
}

// The output does not depend on how the input is cut into blocks.
int test_chunking_and_determinism() {
    for (const ResamplerConfig& config : {make(44100, 192000), make(192000, 48000), make(96000, 192000)}) {
        const std::vector<float> in = noise(5000, 12345U);
        const std::vector<float> whole = run(config, in);
        CHECK(!whole.empty());
        CHECK(whole == run(config, in));

        Resampler resampler(config);
        std::vector<float> pieces;
        const std::size_t sizes[] = {1, 7, 64, 333, 1000, 3};
        std::size_t done = 0;
        std::size_t turn = 0;
        while (done < in.size()) {
            const std::size_t take = std::min(sizes[turn++ % 6], in.size() - done);
            resampler.process(in.data() + done, take, pieces);
            done += take;
        }
        CHECK(pieces == whole);

        // A reset brings back the state of a new resampler.
        resampler.reset();
        std::vector<float> again;
        resampler.process(in, again);
        CHECK(again == whole);
    }
    return 0;
}

int test_dc_gain() {
    const std::vector<float> y = run(make(48000, 192000), std::vector<float>(4000, 0.5F));
    for (std::size_t n = 1000; n < y.size(); ++n) {
        CHECK(std::fabs(y[n] - 0.5F) < 5e-4F);
    }
    return 0;
}

int test_equal_rates_pass_through() {
    const std::vector<float> in = noise(300, 7U);
    Resampler resampler(make(48000, 48000));
    CHECK(resampler.passthrough());
    CHECK(resampler.latency_input_samples() == 0);
    std::vector<float> out;
    resampler.process(in, out);
    CHECK(out == in);
    return 0;
}

bool refused(const ResamplerConfig& config) {
    try {
        Resampler resampler(config);
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

int test_invalid_configurations() {
    CHECK(!refused(make(48000, 192000)));
    CHECK(refused(make(4000, 192000)));
    CHECK(refused(make(48000, 800000)));
    CHECK(refused(make(44100, 47999)));  // the factor is 47999, far above max_up_factor
    ResamplerConfig edge = make(32000, 192000);
    edge.passband_edge_hz = 16000.0;  // not below half of the lower rate
    CHECK(refused(edge));
    ResamplerConfig zero = make(48000, 192000);
    zero.passband_edge_hz = 0.0;
    CHECK(refused(zero));
    ResamplerConfig weak = make(48000, 192000);
    weak.stopband_attenuation_db = 20.0;
    CHECK(refused(weak));
    return 0;
}

int test_stereo() {
    const std::vector<float> left = noise(2000, 1U);
    const std::vector<float> right = tone(1000.0, 44100, 2000);
    const ResamplerConfig config = make(44100, 192000);
    StereoResampler stereo(config);
    std::vector<float> out_left;
    std::vector<float> out_right;
    CHECK(stereo.process(left, right, out_left, out_right));
    CHECK(out_left == run(config, left));
    CHECK(out_right == run(config, right));
    CHECK(out_left.size() == out_right.size());

    // Channels of different length are refused and nothing is appended.
    StereoResampler other(config);
    std::vector<float> a;
    std::vector<float> b;
    CHECK(!other.process(left, std::vector<float>(10, 0.0F), a, b));
    CHECK(a.empty() && b.empty());
    return 0;
}

}  // namespace

int main() {
    if (test_flat_response() != 0 || test_image_rejection() != 0 || test_thd_plus_noise() != 0 || test_latency() != 0 ||
        test_output_count() != 0 || test_chunking_and_determinism() != 0 || test_dc_gain() != 0 ||
        test_equal_rates_pass_through() != 0 || test_invalid_configurations() != 0 || test_stereo() != 0) {
        return 1;
    }
    return 0;
}
