# SYNWAVE-MEDIA architecture

Media ingest: sources, buffers, resampling and metadata before encoding.

It feeds SYNWAVE-ENCODER and follows the contracts of SYNWAVE-CORE. The inputs of the first version are RTP, AES67, SRT and Icecast/HTTP, plus DAB streams already coded (ETI and EDI); AES3, analogue audio and MPX come through optional modules.

Flow: Sources (audio and metadata) -> SYNWAVE-MEDIA (bounded buffers) -> SYNWAVE-ENCODER (samples).

## Service

`synwave-mediad` (`include/synwave/service.hpp`) runs the input chain continuously: source, drift correction, resampler, outputs and state. See `docs/RUNNING.md`.

## Today

- A bounded sample buffer in C++ that counts what it has to drop, with tests.
- A high-quality resampler (polyphase, Kaiser window) from the usual input rates (32, 44.1, 48, 88.2 and 96 kHz) to 192 kHz or the rate the encoder asks for, with a declared latency, settings from a configuration text and host tests on synthetic signals. See `docs/RESAMPLER.md`, which also fixes the format of the frames handed to SYNWAVE-ENCODER.
- A service runs the input chain continuously (test tone, looped file, TCP, RTP, Icecast/HTTP or SRT) and corrects the clock drift of a live source; drift was tried on a simulated clock.
- Network inputs: RTP linear audio (L16 or L24, unicast or multicast, with the L24 / 48 kHz packets of AES67 equipment; PTP, SAP and SDP are not implemented), Icecast and plain HTTP (no TLS) and SRT (only where the system library libsrt is present). There is also an RTP output. Compressed streams are decoded by a program the user chooses and installs; none is included.
- A meter of the FM multiplex power after ITU-R BS.412 with a gain control, off unless enabled: a library only, the FM signal engine does not use it yet.
- The network inputs are tried against simulated equipment on the loopback address and, in CI, against ffmpeg and an Icecast server, not against broadcast equipment.
- The service can change to a reserve input or an emergency file (`docs/FAILOVER.md`, off unless set), and `synwave-recordd`, a process of its own, records audio (Opus by default, FLAC or WAV by choice), ETI and EDI (`docs/RECORDER.md`; nothing is recorded unless set). Both can be asked on the computer itself (`docs/LOCAL_API.md`). Tried with files and a simulated clock and disk.

Nothing has run on SYNWAVE hardware.

![Architecture](../images/architecture.svg)
