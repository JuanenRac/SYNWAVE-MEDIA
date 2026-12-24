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

Nothing has run on SYNWAVE hardware.

![Architecture](../images/architecture.svg)
