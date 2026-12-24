# Recorder

`synwave-recordd --config FILE [--check]` records what goes on the air, as a process of its own with a low priority, so that a slow disk never holds up the signal. Nothing is recorded unless the settings name a `directory` and at least one stream (`docs/examples/recordd.conf`). Tried on a simulated clock and disk; not with a transmitter or a multiplexer.

## Streams

- `audio = tcp:ADDRESS:PORT`: it connects to the `output_tcp_listen` of `synwave-mediad` (`audio_format` `f32` or `s16`, two channels, `audio_rate_hz`). Stored compressed (below).
- `eti = tcp:ADDRESS:PORT`: it connects and records the bytes as they come.
- `edi = udp:ADDRESS:PORT`: it listens and records the packets one after another.

## Audio form

| `audio_codec` | File | Library (Debian package) | Disk at 48 kHz stereo | Days in 1 GB |
|---|---|---|---|---|
| `opus` (default), `audio_bitrate_kbps = 96` | `.opus` (Ogg) | `libopus0` | 1.05 GB a day | 0.95 |
| `opus`, `audio_bitrate_kbps = 64` | `.opus` (Ogg) | `libopus0` | 0.70 GB a day | 1.4 |
| `flac` | `.flac`, 16 bits | `libflac12` or `libflac14` | 3.4 to 15 GB a day | 0.07 to 0.29 |
| `wav` | `.wav` | none | 16.6 GB a day (`s16`), 33.2 GB a day (`f32`) | 0.06 (`s16`), 0.03 (`f32`) |

1 GB is 10^9 bytes. The `opus` and `flac` figures were measured with libopus 1.4 and libFLAC 1.4 on synthetic tones, noise and system sounds, not on broadcast programme; `flac` depends heavily on the programme (dense, loud material is at the large end). Audio only: ETI and EDI are stored as they come, and ETI alone is about 22 GB a day (6144 bytes every 24 ms), so with them the quota decides how far back the recordings reach, for the audio too: the oldest segment goes first, whatever it holds.

With the default `max_mb = 32768` there is room for the 30 days of `retention_days` of Opus audio at 96 kbit/s. Make it smaller where the disk is smaller; `min_free_mb` is always left free.

Opus is lossy: for a copy that is bit for bit the `s16` audio sent, use `flac` or `wav` (`f32` audio is rounded to 16 bits in `flac`). Rates other than 48 kHz are resampled to 48 kHz for Opus.

The libraries (BSD licences) are loaded when the recorder runs; neither is needed to build it. When the library of the chosen form is missing, or cannot take the sample rate, the recorder says so on standard error and in the state (`audio_fallback`) and records WAV, so nothing goes unrecorded; the quota then holds many times less time. On Windows audio is always WAV.

## Files, retention and space

`directory/YYYY-MM-DD/<start in ms>_<stream>.opus|flac|wav|eti|edi`, a new one every `segment_s` seconds and at midnight UTC. `index.jsonl` in each folder gives the end of the closed ones; a segment cut by a power loss has no entry and is listed with `complete` false. It still plays: an Opus file is written in pages of one second and a FLAC file in frames of under 0.1 s, and a player reads up to the last whole one (what the system had not yet put on the disk is lost). `marks.txt` holds the alarm marks.

- Segments older than `retention_days` are removed; marked ones (within `mark_before_s` and `mark_after_s` of a mark) after `marked_retention_days`.
- The recordings never pass `max_mb` and `min_free_mb` of the disk stay free. To make room the exports go first, then the oldest segment without a mark, then the oldest marked one.
- When nothing more can go, recording stops, `stopped_no_space` is true and the dropped bytes are counted. It goes on by itself when there is room.

The service marks `silence` (audio at or below `silence_dbfs` for `silence_seconds`) and `no data` (a stream that sends nothing that long). Other alarms are marked over the local interface.
