// =============================================================================
// SYNWAVE - tests/test_resampler_config.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/resampler_config.hpp"

#include <string>

#include "check.hpp"

#ifndef SYNWAVE_MEDIA_EXAMPLE_CONF
#error "SYNWAVE_MEDIA_EXAMPLE_CONF must name docs/examples/resampler.conf"
#endif

int main() {
    using synwave::media::ResamplerConfig;
    using synwave::media::parse_resampler_config;
    using synwave::media::validate;

    // The defaults are valid and take 48 kHz to the 192 kHz of the FM path.
    const ResamplerConfig defaults;
    CHECK(validate(defaults).empty());
    CHECK(defaults.input_rate_hz == 48000 && defaults.output_rate_hz == 192000);
    CHECK(defaults.passband_edge_hz == 15000.0 && defaults.stopband_attenuation_db == 90.0);

    // The ratio is reduced to lowest terms.
    CHECK(synwave::media::ratio_of(44100, 192000).up == 640 && synwave::media::ratio_of(44100, 192000).down == 147);
    CHECK(synwave::media::ratio_of(88200, 192000).up == 320 && synwave::media::ratio_of(88200, 192000).down == 147);
    CHECK(synwave::media::ratio_of(32000, 192000).up == 6 && synwave::media::ratio_of(32000, 192000).down == 1);
    CHECK(synwave::media::ratio_of(96000, 192000).up == 2 && synwave::media::ratio_of(96000, 192000).down == 1);

    // An empty text keeps the defaults; values are read.
    ResamplerConfig config;
    CHECK(parse_resampler_config("", config).empty());
    CHECK(config.output_rate_hz == 192000);
    CHECK(parse_resampler_config("# comment\ninput_sample_rate_hz = 44100\noutput_sample_rate_hz = 96000\npassband_edge_hz = 16000.5\n"
                                 "stopband_attenuation_db = 80\nmax_up_factor = 512\r\n",
                                 config)
              .empty());
    CHECK(config.input_rate_hz == 44100 && config.output_rate_hz == 96000);
    CHECK(config.passband_edge_hz == 16000.5 && config.stopband_attenuation_db == 80.0 && config.max_up_factor == 512);

    // A problem names its line and leaves the configuration as it was.
    ResamplerConfig kept = config;
    std::string problem = parse_resampler_config("input_sample_rate_hz = 48000\nnot a pair\n", kept);
    CHECK(problem.find("line 2") != std::string::npos);
    CHECK(kept.input_rate_hz == 44100);
    problem = parse_resampler_config("colour = red\n", kept);
    CHECK(problem.find("unknown key") != std::string::npos);
    problem = parse_resampler_config("input_sample_rate_hz = fast\n", kept);
    CHECK(problem.find("bad value") != std::string::npos);
    problem = parse_resampler_config("input_sample_rate_hz = -48000\n", kept);
    CHECK(problem.find("bad value") != std::string::npos);
    problem = parse_resampler_config("passband_edge_hz = nan\n", kept);
    CHECK(problem.find("bad value") != std::string::npos);
    CHECK(kept.input_rate_hz == 44100);

    // A text that reads but does not validate is refused as a whole.
    CHECK(!parse_resampler_config("input_sample_rate_hz = 1000\n", kept).empty());
    CHECK(!parse_resampler_config("passband_edge_hz = 30000\n", kept).empty());
    CHECK(!parse_resampler_config("stopband_attenuation_db = 10\n", kept).empty());
    CHECK(!parse_resampler_config("input_sample_rate_hz = 44100\noutput_sample_rate_hz = 47999\n", kept).empty());
    CHECK(kept.input_rate_hz == 44100);

    // The example in docs/examples is valid and says what the defaults say.
    ResamplerConfig example;
    CHECK(parse_resampler_config(synwave::test::read_file(SYNWAVE_MEDIA_EXAMPLE_CONF), example).empty());
    CHECK(example.input_rate_hz == defaults.input_rate_hz && example.output_rate_hz == defaults.output_rate_hz);
    CHECK(example.passband_edge_hz == defaults.passband_edge_hz && example.stopband_attenuation_db == defaults.stopband_attenuation_db);
    CHECK(example.max_up_factor == defaults.max_up_factor);

    // The configuration for the encoder takes the encoder's rate as it is.
    const ResamplerConfig for_encoder = synwave::media::config_for_encoder(44100, 96000);
    CHECK(for_encoder.input_rate_hz == 44100 && for_encoder.output_rate_hz == 96000 && validate(for_encoder).empty());
    return 0;
}
