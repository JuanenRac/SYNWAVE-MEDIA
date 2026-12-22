// =============================================================================
// SYNWAVE - tests/test_media_limits.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Limits and failures of the resampler settings, of the configuration reader and of the resampler itself. Every case is
// deterministic: fixed seeds, no clock, no files.
#include "synwave/resampler.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"

namespace {

using synwave::media::parse_resampler_config;
using synwave::media::Resampler;
using synwave::media::ResamplerConfig;
using synwave::media::StereoResampler;
using synwave::media::validate;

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

bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

bool refused(const ResamplerConfig& config) {
    try {
        Resampler resampler(config);
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

bool stereo_refused(const ResamplerConfig& config) {
    try {
        StereoResampler stereo(config);
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// Rates: the two ends of the accepted range, and one step outside each.
int test_rate_boundaries() {
    CHECK(validate(make(8000, 8000)).empty());
    CHECK(validate(make(768000, 768000)).empty());
    for (const std::uint32_t rate : {0U, 7999U, 768001U}) {
        const std::string input_problem = validate(make(rate, 48000));
        CHECK(contains(input_problem, "input_sample_rate_hz"));
        const std::string output_problem = validate(make(48000, rate));
        CHECK(contains(output_problem, "output_sample_rate_hz"));
        CHECK(refused(make(rate, 48000)));
        CHECK(refused(make(48000, rate)));
    }
    return 0;
}

// The checks on the factor and on the attenuation come before the one on the pass-band, so equal rates isolate them.
int test_factor_and_attenuation_boundaries() {
    ResamplerConfig c = make(48000, 48000);
    CHECK(validate(c).empty());
    c.max_up_factor = 0;
    CHECK(contains(validate(c), "max_up_factor"));
    c.max_up_factor = 1;
    CHECK(validate(c).empty());
    c.max_up_factor = 4096;
    CHECK(validate(c).empty());
    c.max_up_factor = 4097;
    CHECK(contains(validate(c), "max_up_factor"));

    c = make(48000, 48000);
    c.stopband_attenuation_db = 39.99;
    CHECK(contains(validate(c), "stopband_attenuation_db"));
    c.stopband_attenuation_db = 40.0;
    CHECK(validate(c).empty());
    c.stopband_attenuation_db = 140.0;
    CHECK(validate(c).empty());
    c.stopband_attenuation_db = 140.01;
    CHECK(contains(validate(c), "stopband_attenuation_db"));
    c.stopband_attenuation_db = std::nan("");
    CHECK(contains(validate(c), "stopband_attenuation_db"));

    // With equal rates the pass-band is not used, so it cannot make the settings invalid.
    c = make(48000, 48000);
    c.passband_edge_hz = 0.0;
    CHECK(validate(c).empty());
    c.passband_edge_hz = 1.0e9;
    CHECK(validate(c).empty());
    return 0;
}

// The pass-band edge must lie strictly between 0 and half of the lower rate, in either direction of conversion.
int test_passband_boundaries() {
    for (const ResamplerConfig& base : {make(48000, 192000), make(192000, 48000)}) {
        ResamplerConfig c = base;
        CHECK(validate(c).empty());
        c.passband_edge_hz = 23000.0;
        CHECK(validate(c).empty());
        for (const double edge : {24000.0, 24000.5, 0.0, -1.0, std::nan("")}) {
            c.passband_edge_hz = edge;
            CHECK(contains(validate(c), "passband_edge_hz"));
            CHECK(refused(c));
        }
    }
    return 0;
}

int test_up_factor_limit() {
    // 44100 -> 192000 reduces to 640 / 147.
    ResamplerConfig c = make(44100, 192000);
    c.max_up_factor = 640;
    CHECK(validate(c).empty());
    c.max_up_factor = 639;
    CHECK(contains(validate(c), "max_up_factor"));
    CHECK(refused(c));
    return 0;
}

// A pass-band edge a hair under the stop band asks for a filter of millions of taps: refused before anything is allocated.
int test_filter_too_large() {
    ResamplerConfig c = make(48000, 192000);
    c.passband_edge_hz = 23999.9;
    const std::string problem = validate(c);
    CHECK(contains(problem, "too large"));
    try {
        Resampler resampler(c);
        CHECK(false);
    } catch (const std::invalid_argument& error) {
        CHECK(std::string(error.what()) == problem);
    }
    return 0;
}

int test_minimum_filter_length() {
    CHECK(synwave::media::filter_half_length(make(48000, 48000)) == 0);

    // A wide transition band and a modest attenuation would give a half length of 3: the floor is 4.
    ResamplerConfig c = make(48000, 192000);
    c.passband_edge_hz = 100.0;
    c.stopband_attenuation_db = 40.0;
    CHECK(validate(c).empty());
    CHECK(synwave::media::filter_half_length(c) == 4);

    Resampler resampler(c);
    CHECK(!resampler.passthrough());
    CHECK(resampler.up_factor() == 4 && resampler.down_factor() == 1);
    CHECK(resampler.taps_per_phase() == 9);
    CHECK(resampler.latency_input_samples() == 4);
    CHECK(std::fabs(resampler.latency_seconds() - 4.0 / 48000.0) < 1e-12);
    CHECK(std::fabs(resampler.latency_output_samples() - 16.0) < 1e-9);
    std::vector<float> out;
    resampler.process(std::vector<float>(50, 0.25F), out);
    CHECK(out.size() == 200);

    // More attenuation never shortens the filter.
    ResamplerConfig weaker = make(44100, 192000);
    weaker.stopband_attenuation_db = 60.0;
    ResamplerConfig stronger = weaker;
    stronger.stopband_attenuation_db = 90.0;
    CHECK(synwave::media::filter_half_length(weaker) <= synwave::media::filter_half_length(stronger));

    // Equal rates: nothing is designed, one tap, no delay.
    const Resampler same(make(44100, 44100));
    CHECK(same.passthrough() && same.taps_per_phase() == 1 && same.latency_input_samples() == 0);
    CHECK(same.latency_seconds() == 0.0 && same.latency_output_samples() == 0.0);
    return 0;
}

int test_ratio_of() {
    using synwave::media::ratio_of;
    CHECK(ratio_of(48000, 48000).up == 1 && ratio_of(48000, 48000).down == 1);
    CHECK(ratio_of(192000, 48000).up == 1 && ratio_of(192000, 48000).down == 4);
    CHECK(ratio_of(48000, 44100).up == 147 && ratio_of(48000, 44100).down == 160);
    // Two zero rates have no common divisor: the neutral ratio, not a division by zero.
    CHECK(ratio_of(0, 0).up == 1 && ratio_of(0, 0).down == 1);
    return 0;
}

// The extremes of the accepted range.
int test_extreme_rates() {
    ResamplerConfig up = make(8000, 768000);
    up.passband_edge_hz = 3000.0;
    CHECK(validate(up).empty());
    Resampler raising(up);
    CHECK(raising.up_factor() == 96 && raising.down_factor() == 1);
    std::vector<float> out;
    raising.process(noise(100, 5U), out);
    CHECK(out.size() == 9600);

    ResamplerConfig down = make(768000, 8000);
    down.passband_edge_hz = 3000.0;
    CHECK(validate(down).empty());
    Resampler lowering(down);
    CHECK(lowering.up_factor() == 1 && lowering.down_factor() == 96);
    out.clear();
    lowering.process(noise(2000, 6U), out);
    CHECK(out.size() == 21);
    return 0;
}

int test_silence_and_empty_calls() {
    for (const ResamplerConfig& config : {make(44100, 192000), make(192000, 48000), make(48000, 48000)}) {
        const std::vector<float> out = run(config, std::vector<float>(1000, 0.0F));
        CHECK(!out.empty());
        for (const float sample : out) {
            CHECK(sample == 0.0F);
        }

        // An empty block changes nothing, wherever it comes, and the output is appended to what is there.
        Resampler resampler(config);
        std::vector<float> y(1, 9.0F);
        resampler.process(nullptr, 0, y);
        CHECK(y.size() == 1 && y[0] == 9.0F);
        const std::vector<float> in = noise(400, 8U);
        resampler.process(in.data(), 200, y);
        resampler.process(in.data(), 0, y);
        resampler.process(in.data() + 200, 200, y);
        CHECK(y[0] == 9.0F);
        const std::vector<float> whole = run(config, in);
        CHECK(y.size() == whole.size() + 1);
        CHECK(std::vector<float>(y.begin() + 1, y.end()) == whole);
    }
    return 0;
}

// One sample at a time, for long enough that the history is trimmed many times.
int test_one_sample_at_a_time() {
    for (const ResamplerConfig& config : {make(44100, 192000), make(192000, 48000), make(48000, 44100)}) {
        const std::vector<float> in = noise(3000, 99U);
        const std::vector<float> whole = run(config, in);
        Resampler resampler(config);
        std::vector<float> pieces;
        for (const float sample : in) {
            resampler.process(&sample, 1, pieces);
        }
        CHECK(pieces == whole);

        const std::uint64_t up = resampler.up_factor();
        const std::uint64_t down = resampler.down_factor();
        CHECK(whole.size() == (in.size() * up + down - 1) / down);
    }
    return 0;
}

// A reset in the middle of a stream, after the history has been trimmed, forgets everything before it.
int test_reset_in_the_middle() {
    for (const ResamplerConfig& config : {make(44100, 192000), make(192000, 48000), make(48000, 48000)}) {
        const std::vector<float> in = noise(2500, 21U);
        const std::vector<float> whole = run(config, in);
        Resampler resampler(config);
        std::vector<float> discarded;
        resampler.process(noise(777, 22U).data(), 777, discarded);
        resampler.reset();
        std::vector<float> again;
        resampler.process(in, again);
        CHECK(again == whole);
    }
    return 0;
}

int test_equal_rates_edges() {
    Resampler resampler(make(48000, 48000));
    std::vector<float> out;
    resampler.process(nullptr, 0, out);
    CHECK(out.empty());
    resampler.reset();
    const std::vector<float> in = noise(50, 3U);
    resampler.process(in, out);
    CHECK(out == in);
    return 0;
}

int test_constructor_failures() {
    ResamplerConfig c = make(48000, 192000);
    c.stopband_attenuation_db = 10.0;
    try {
        Resampler resampler(c);
        CHECK(false);
    } catch (const std::invalid_argument& error) {
        CHECK(std::string(error.what()) == validate(c));
        CHECK(contains(error.what(), "stopband_attenuation_db"));
    }
    CHECK(stereo_refused(c));
    CHECK(stereo_refused(make(1, 2)));
    CHECK(!stereo_refused(make(48000, 192000)));
    return 0;
}

int test_stereo_limits() {
    const ResamplerConfig config = make(44100, 192000);
    const std::vector<float> left = noise(500, 3U);
    const std::vector<float> right = noise(500, 4U);

    // A refused call appends nothing and does not move either channel on.
    StereoResampler stereo(config);
    std::vector<float> a(1, 1.0F);
    std::vector<float> b(1, 2.0F);
    CHECK(!stereo.process(left, std::vector<float>(499, 0.0F), a, b));
    CHECK(a.size() == 1 && b.size() == 1 && a[0] == 1.0F && b[0] == 2.0F);
    CHECK(!stereo.process(std::vector<float>(), right, a, b));
    CHECK(a.size() == 1 && b.size() == 1);
    a.clear();
    b.clear();
    CHECK(stereo.process(left, right, a, b));
    CHECK(a == run(config, left));
    CHECK(b == run(config, right));

    // The pointer form, with a count of zero and with a count.
    StereoResampler by_pointer(config);
    std::vector<float> c;
    std::vector<float> d;
    CHECK(by_pointer.process(left.data(), right.data(), 0, c, d));
    CHECK(c.empty() && d.empty());
    CHECK(by_pointer.process(left.data(), right.data(), left.size(), c, d));
    CHECK(c == a && d == b);

    // A mono source passed as both channels comes out identical on both.
    StereoResampler mono(config);
    std::vector<float> m1;
    std::vector<float> m2;
    CHECK(mono.process(left, left, m1, m2));
    CHECK(m1 == m2 && !m1.empty());

    // Reset gives the state of a new resampler on both channels.
    stereo.reset();
    std::vector<float> e;
    std::vector<float> f;
    CHECK(stereo.process(left, right, e, f));
    CHECK(e == a && f == b);
    CHECK(stereo.channel().config().input_rate_hz == 44100);

    // Equal rates pass both channels through untouched.
    StereoResampler same(make(48000, 48000));
    std::vector<float> g;
    std::vector<float> h;
    CHECK(same.process(left, right, g, h));
    CHECK(g == left && h == right);
    return 0;
}

// The configuration reader: the edges of its grammar and of its numbers.
int test_parser_limits() {
    ResamplerConfig kept = make(44100, 96000);
    const auto untouched = [&kept]() { return kept.input_rate_hz == 44100 && kept.output_rate_hz == 96000; };

    // Accepted forms: no final newline, tabs around the equals sign, comments and blank lines with indentation.
    ResamplerConfig c;
    CHECK(parse_resampler_config("input_sample_rate_hz = 44100", c).empty());
    CHECK(c.input_rate_hz == 44100 && c.output_rate_hz == 192000);
    CHECK(parse_resampler_config("input_sample_rate_hz\t=\t32000\t\n", c).empty());
    CHECK(c.input_rate_hz == 32000);
    CHECK(parse_resampler_config("   \n\t\n  # indented comment\n", c).empty());
    CHECK(c.input_rate_hz == 48000 && c.output_rate_hz == 192000);

    // A key that appears twice: the last one wins.
    CHECK(parse_resampler_config("output_sample_rate_hz = 96000\noutput_sample_rate_hz = 192000\n", c).empty());
    CHECK(c.output_rate_hz == 192000);

    // The line number counts blank lines.
    CHECK(contains(parse_resampler_config("\n\n\nfoo\n", kept), "line 4"));
    CHECK(contains(parse_resampler_config("\n\n\nfoo\n", kept), "key = value"));
    CHECK(untouched());

    // Keys are exact.
    CHECK(contains(parse_resampler_config("=5\n", kept), "unknown key"));
    CHECK(contains(parse_resampler_config("Input_Sample_Rate_Hz = 44100\n", kept), "unknown key"));
    CHECK(untouched());

    // Values that are empty, partly numbers, signed, spaced or not finite.
    const char* const bad[] = {"input_sample_rate_hz =\n",
                               "passband_edge_hz =\n",
                               "input_sample_rate_hz = 44100 # trailing comment\n",
                               "input_sample_rate_hz = +48000\n",
                               "input_sample_rate_hz = 44 100\n",
                               "input_sample_rate_hz = 4000001\n",
                               "max_up_factor = 1000001\n",
                               "passband_edge_hz = 1=2\n",
                               "passband_edge_hz = inf\n",
                               "passband_edge_hz = -inf\n",
                               "passband_edge_hz = 1e999\n"};
    for (const char* const line : bad) {
        CHECK(contains(parse_resampler_config(line, kept), "bad value"));
        CHECK(untouched());
    }

    // Numbers that read but are out of range are caught by the validation, with its own message.
    CHECK(contains(parse_resampler_config("input_sample_rate_hz = 4000000\n", kept), "between"));
    CHECK(contains(parse_resampler_config("output_sample_rate_hz = 0\n", kept), "output_sample_rate_hz"));
    CHECK(contains(parse_resampler_config("max_up_factor = 1000000\n", kept), "max_up_factor must"));
    CHECK(contains(parse_resampler_config("max_up_factor = 0\n", kept), "max_up_factor must"));
    CHECK(untouched());

    // The encoder's rate is taken as it is, even when it does not validate: the caller sees it through validate().
    CHECK(!validate(synwave::media::config_for_encoder(48000, 1000)).empty());
    CHECK(validate(synwave::media::config_for_encoder(48000, 192000)).empty());
    return 0;
}

}  // namespace

int main() {
    if (test_rate_boundaries() != 0 || test_factor_and_attenuation_boundaries() != 0 || test_passband_boundaries() != 0 ||
        test_up_factor_limit() != 0 || test_filter_too_large() != 0 || test_minimum_filter_length() != 0 || test_ratio_of() != 0 ||
        test_extreme_rates() != 0 || test_silence_and_empty_calls() != 0 || test_one_sample_at_a_time() != 0 ||
        test_reset_in_the_middle() != 0 || test_equal_rates_edges() != 0 || test_constructor_failures() != 0 ||
        test_stereo_limits() != 0 || test_parser_limits() != 0) {
        return 1;
    }
    return 0;
}
