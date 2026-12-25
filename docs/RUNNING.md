# Running the audio input service

`synwave-mediad` takes audio (test tone, looped file, or a TCP, RTP, Icecast/HTTP or SRT source), follows the clock of a live source, resamples it and hands it on to a file or over TCP, in blocks of 10 ms. It opens no sound device and transmits nothing.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
build/synwave-mediad --config docs/examples/mediad.conf --check
build/synwave-mediad --config docs/examples/mediad.conf
```

The settings are explained in `docs/examples/mediad.conf`; the resampler keys are those of `docs/RESAMPLER.md`.

## Network inputs and outputs

Addresses are numbers. No input is open unless the settings name it, and `output_rtp` and `output_sap` are off unless set.

| Setting | What it does |
|---|---|
| `input = rtp:ADDRESS:PORT` | L16 (`input_format = s16`) or L24 (the default) over RTP. With a multicast address the group is joined on `rtp_interface`. `rtp_payload_type` (97), `rtp_source` (only this sender is taken; RTP is not authenticated), `rtp_window` (packets waited for a missing one, 10). |
| `input = icecast:http://ADDRESS:PORT/PATH` | Icecast or HTTP stream. `icecast_auth_file` holds `user:password`. No TLS. |
| `input = srt:ADDRESS:PORT` / `srt-caller:ADDRESS:PORT` | SRT, waiting for a caller or calling. `srt_passphrase_file` (10 to 79 characters), `srt_latency_ms` (120). Needs a build with libsrt. |
| `decoder = COMMAND` | For compressed Icecast or SRT streams: the command reads the stream on standard input and writes PCM in `input_format`, `channels` and `input_sample_rate_hz` on standard output. No shell is used. |
| `output_rtp = ADDRESS:PORT` | L24 in 1 ms packets, DSCP AF41. `output_rtp_payload_type` (97). At 48 kHz this is the stream AES67 equipment exchanges. |
| `output_sap = on` | Announces a multicast `output_rtp` every 5 s with SAP (224.2.127.254:9875) and its SDP, and takes the announcement back at the stop. `output_sap_name` (`SYNWAVE`, up to 64 characters). The local interface switches it while running (`docs/LOCAL_API.md`); `sap_file` keeps that choice across restarts. |

For example, an MP3 stream decoded by ffmpeg (installed by you, with its own licences):

```
input = icecast:http://192.0.2.10:8000/programme
decoder = ffmpeg -loglevel error -f mp3 -i pipe:0 -f s16le -ar 48000 -ac 2 pipe:1
```

Not implemented: PTP, reading of SAP or SDP, and two-path RTP. The clock of the sender is followed by the drift control below. The inputs were tried against simulated equipment, ffmpeg and an Icecast server on one computer, not against broadcast equipment.

## Drift of the source

The sound card or encoder that sends the audio has its own clock. The service holds `target_ms` of audio in a buffer and corrects the reading speed by at most `max_ppm`; the correction in use is `drift_ppm` in the state and shows the difference between the clocks once it has settled (a few minutes). `underruns` counts the times the buffer ran dry (silence is sent until it has filled again) and `dropped_frames` the audio dropped because the source was far ahead. The correction uses cubic interpolation; its effect on audio quality has not been measured.

## Checking the output

With `output_format = s16` and `output_file`, play the raw file with any tool that reads raw PCM, for example `ffplay -f s16le -ar 48000 -ac 2 audio.s16`. To feed the FM path of SYNWAVE-ENCODER, send `s16` at 48 kHz to its `fm_input = tcp:...` port.

## Stop, supervision and state

SIGINT or SIGTERM stops the service after the frame in hand; output files stay complete. The status file is one line of JSON, replaced in one step, so another program can read it at any moment. Example systemd units are next to the example settings in `docs/examples`.
