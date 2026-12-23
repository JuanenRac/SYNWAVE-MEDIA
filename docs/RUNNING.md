# Running the audio input service

`synwave-mediad` takes PCM audio (test tone, looped file or a TCP source), follows the clock of a live source, resamples it and hands it on to a file or over TCP, in blocks of 10 ms. It opens no sound device and transmits nothing.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
build/synwave-mediad --config docs/examples/mediad.conf --check
build/synwave-mediad --config docs/examples/mediad.conf
```

The settings are explained in `docs/examples/mediad.conf`; the resampler keys are those of `docs/RESAMPLER.md`.

## Drift of the source

The sound card or encoder that sends the audio has its own clock. The service holds `target_ms` of audio in a buffer and corrects the reading speed by at most `max_ppm`; the correction in use is `drift_ppm` in the state and shows the difference between the clocks once it has settled (a few minutes). `underruns` counts the times the buffer ran dry (silence is sent until it has filled again) and `dropped_frames` the audio dropped because the source was far ahead. The correction uses cubic interpolation; its effect on audio quality has not been measured.

## Checking the output

With `output_format = s16` and `output_file`, play the raw file with any tool that reads raw PCM, for example `ffplay -f s16le -ar 48000 -ac 2 audio.s16`. To feed the FM path of SYNWAVE-ENCODER, send `s16` at 48 kHz to its `fm_input = tcp:...` port.

## Stop, supervision and state

SIGINT or SIGTERM stops the service after the frame in hand; output files stay complete. The status file is one line of JSON, replaced in one step, so another program can read it at any moment. Example systemd units are next to the example settings in `docs/examples`.
