# Recorder

`synwave-recordd --config FILE [--check]` records what goes on the air, as a process of its own with a low priority, so that a slow disk never holds up the signal. Nothing is recorded unless the settings name a `directory` and at least one stream (`docs/examples/recordd.conf`). Tried on a simulated clock and disk; not with a transmitter or a multiplexer.

## Streams

- `audio = tcp:ADDRESS:PORT`: it connects to the `output_tcp_listen` of `synwave-mediad` (`audio_format` `f32` or `s16`, two channels, `audio_rate_hz`). Recorded as WAV.
- `eti = tcp:ADDRESS:PORT`: it connects and records the bytes as they come.
- `edi = udp:ADDRESS:PORT`: it listens and records the packets one after another.

## Files, retention and space

`directory/YYYY-MM-DD/<start in ms>_<stream>.wav|eti|edi`, a new one every `segment_s` seconds and at midnight UTC. `index.jsonl` in each folder gives the end of the closed ones; a segment cut by a power loss has no entry and is listed with `complete` false. `marks.txt` holds the alarm marks.

- Segments older than `retention_days` are removed; marked ones (within `mark_before_s` and `mark_after_s` of a mark) after `marked_retention_days`.
- The recordings never pass `max_mb` and `min_free_mb` of the disk stay free. To make room the exports go first, then the oldest segment without a mark, then the oldest marked one.
- When nothing more can go, recording stops, `stopped_no_space` is true and the dropped bytes are counted. It goes on by itself when there is room.

The service marks `silence` (audio at or below `silence_dbfs` for `silence_seconds`) and `no data` (a stream that sends nothing that long). Other alarms are marked over the local interface.
