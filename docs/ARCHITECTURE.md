# SYNWAVE-MEDIA architecture

Media ingest: sources, buffers, resampling and metadata before encoding.

It feeds SYNWAVE-ENCODER and follows the contracts of SYNWAVE-CORE. Which ingest protocols it will accept is still to be decided.

Flow: Sources (audio and metadata) -> SYNWAVE-MEDIA (bounded buffers) -> SYNWAVE-ENCODER (samples).

## Today

A bounded sample buffer in C++ that counts what it has to drop, with tests.

![Architecture](../images/architecture.svg)
