# Resampler

`include/synwave/resampler.hpp` (class `Resampler` for one channel, `StereoResampler` for two) takes audio at the rate it arrives at to the rate the next stage asks for. It is a header-only C++20 polyphase filter with no dependency outside the standard library. Settings are in `include/synwave/resampler_config.hpp` and can be read from a text, see `docs/examples/resampler.conf`.

## Design

- One Kaiser-windowed sinc prototype, split into `up` phases; `up` and `down` are the two rates reduced to lowest terms (44.1 kHz to 192 kHz is 640 to 147, 88.2 kHz to 192 kHz is 320 to 147, 32 kHz to 192 kHz is 6 to 1).
- The pass band ends at `passband_edge_hz` (default 15 kHz); the stop band starts at half of the lower of the two rates, so images (raising the rate) and aliases (lowering it) start there. The number of taps follows from the attenuation (`stopband_attenuation_db`, default 90 dB) and from the width of the transition.
- Coefficients are computed once, in the constructor; samples are floats, the sums are in double precision.
- Equal input and output rates pass the signal through unchanged, with no latency.
- The filter does not clip. A full-scale input can overshoot a little at the output; leave headroom upstream if the next stage cannot take it.

## Figures measured on a host with synthetic signals

The tests (`tests/test_resampler.cpp`) check, for the input rates 32, 44.1, 48, 88.2 and 96 kHz going to 192 kHz (and a few other pairs for the response):

| What | Limit tested |
|---|---|
| Frequency response from 100 Hz to 15 kHz | within 0.1 dB of flat |
| Images of a 10 kHz and a 15 kHz tone (at the multiples of the input rate plus and minus the tone, up to 96 kHz) | below -85 dB |
| THD+N of a 1 kHz tone (everything that is not the fitted sine, over the whole band) | below -90 dB |
| Latency | the peak of the impulse response lies at the declared latency, and the latency is below 3 ms |
| Blocks of any size, including one sample, and a reset | the same output, bit for bit |

The noise used by the tests comes from a generator with a fixed seed. Nothing has run on SYNWAVE hardware.

## Latency

The filter has linear phase, so the delay is the same at every frequency: `latency_input_samples()` input samples, `latency_seconds()` seconds, `latency_output_samples()` output samples. It follows from the pass band and the attenuation. With the defaults:

| Input rate | Delay in input samples | Delay |
|---|---|---|
| 32 kHz | 92 | 2.875 ms |
| 44.1 kHz | 18 | 0.41 ms |
| 48 kHz | 16 | 0.33 ms |
| 88.2 kHz | 9 | 0.10 ms |
| 96 kHz | 9 | 0.09 ms |

## Frame format towards SYNWAVE-ENCODER

The two repositories share no code: there is no include from one to the other, and none is needed. What they agree on is a format of frames.

- One frame is one sample per channel, in time order. A stream is a sequence of frames at one sample rate.
- Each channel is an array of 32-bit floats, nominally between -1 and +1 (the same scale SYNWAVE-ENCODER converts PCM to).
- The channels are separate arrays (left and right) of equal length, not interleaved: this is what the PCM decoding of SYNWAVE-ENCODER (`decode_audio` followed by `split_stereo`) produces. A mono source is sent to both channels.
- The sample rate is not in the frames. It is the `output_sample_rate_hz` of this configuration and has to be the `fm_audio_rate_hz` of the encoder configuration (192000 by default): `config_for_encoder(input_rate, fm_audio_rate)` builds the configuration from those two numbers, and the encoder's `needs_resampling` says when the stage is needed.
- Blocks may have any length; a stage never has to wait for a whole block. The output of a call is appended to the arrays it is given.

The chain, written by whatever program joins the two repositories:

```cpp
synwave::media::StereoResampler resampler(synwave::media::config_for_encoder(input_rate, config.fm_audio_rate_hz));
std::vector<float> left, right, left_out, right_out;
synwave::encoder::decode_audio(format, bytes, size, interleaved);
synwave::encoder::split_stereo(interleaved, format.channels, left, right);
left_out.clear();
right_out.clear();
resampler.process(left, right, left_out, right_out);   // now at fm_audio_rate_hz
for (float& x : left_out) { x = static_cast<float>(pre_left.process(x)); }     // Preemphasis, 96 kHz or more
for (float& x : right_out) { x = static_cast<float>(pre_right.process(x)); }
```

The pre-emphasis refuses rates below 96 kHz, which is why the resampling comes first. The two stages run at different latencies; the resampler's is declared above and the pre-emphasis has none beyond one sample.

## Still to do

- The chain above has not been joined in a program: each side is tested on its own with synthetic data.
- Which ingest protocols the stage will read from is still to be decided.
