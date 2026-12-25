# Changelog

All notable changes to this project are documented here.

## [Unreleased]

### Added

- The SAP announcement of the multicast output is switched on and off through the local interface while the service runs (`{"v":1,"action":"sap","value":"on"}`); the status line reports it, and `sap_file` keeps the choice across restarts.

## [0.0.5] - SAP announcement of the multicast output

- CI: the CodeQL actions are updated to their current revision.
### Added

- The multicast RTP output can be announced with SAP and its SDP (`output_sap`, `output_sap_name`), off unless switched on.

## [0.0.4] - Compressed recording, reserve input and recorder service

- README (eight languages) and architecture page: what the repository does today and the current number of automated tests.
- CI: a push starts the workflow only on `main`, so a pull request is checked once.

### Changed

- The recorder stores audio compressed: Opus in Ogg at 96 kbit/s by default, FLAC or WAV by choice (`audio_codec`, `audio_bitrate_kbps`). One GB holds about a day of Opus audio in place of under two hours of WAV. A segment cut by a power loss still plays. The default quota `max_mb` is now 32768. ETI and EDI are stored as before.
- The recorder loads `libopus0` or `libflac` when it runs (both optional); without the library it warns, says so in the state and records WAV.

### Added

- `synwave-mediad`: a reserve input and an emergency file when the primary goes silent, a choice by hand, and an event log (`docs/FAILOVER.md`). Off unless `failover = on`. Tried with files and a simulated clock.
- Recorder `synwave-recordd`: audio, ETI and EDI in segments by day, with alarm marks, retention, a quota, a free-space floor and export; it never fills the disk (`docs/RECORDER.md`). Nothing is recorded unless set. Tried on a simulated clock and disk.
- Local interface on the loopback address for both services, off unless set (`docs/LOCAL_API.md`).

### Changed

- Project manifest: `evidence` is now `simulator`, from `tests/test_network_inputs.cpp` (simulated equipment on the loopback, `ctest`). The maturity does not change; nothing has run on hardware.

## [0.0.3] - RTP, Icecast and SRT inputs and MPX power meter

- README (eight languages) and architecture page: the network inputs, the RTP output and the multiplex power meter, and the number of automated tests of the CI.
- RTP input: a jump in the numbering of the received packets is filled with one second of audio at most (the rest is only counted as lost), and one poll takes a bounded amount of audio; before, a few crafted datagrams could make the service use hundreds of megabytes.
- RTP input and output of linear audio (`include/synwave/rtp.hpp`), L16 or L24, unicast or multicast, with the L24 / 48 kHz / 1 ms packets that AES67 equipment exchanges: packets put in order, short losses concealed, longer ones silence, counters in the state. PTP, SAP and SDP are not implemented.
- Icecast and plain HTTP input (`include/synwave/http_source.hpp`): basic authentication from a file, ICY titles in the state, reconnection. No TLS.
- SRT input, listening or calling, with an optional passphrase (`include/synwave/srt_source.hpp`), built where the system library libsrt (MPL-2.0) is present.
- Compressed streams are decoded by a program the user chooses and installs (`decoder` setting, `include/synwave/decoder.hpp`), for example ffmpeg; none is included. Not available on Windows.
- Meter of the FM multiplex power after ITU-R BS.412 and a gain control for the programme audio, off unless enabled (`include/synwave/mpx_power.hpp`). A library only: the FM signal engine does not use it yet. Tried on synthetic signals.
- Tests against simulated equipment on the loopback address and, in CI, against ffmpeg and an Icecast server (`tests/interop.py`). Nothing has been tried with broadcast equipment.
- README (eight languages): the quick facts give the number of automated tests. The list of repositories includes SYNWAVE-IOS.

### Changed

- The project manifest and the texts of the README files (eight languages) describe what the repository does today in place of calling it a skeleton.
- README (eight languages) brought up to date from the shared sources: what is here today and the features row of the status table now say what is in the repository.

### Added

- Audio input service `synwave-mediad` (`tools/synwave_mediad.cpp`, `include/synwave/service.hpp`, guide in `docs/RUNNING.md`): settings file, PCM from a test tone, a looped file or TCP, resampling, output to a file or TCP, level and silence alarm, state file and clean stop.
- Compensation of the clock drift of a live source (`include/synwave/drift.hpp`): the buffer level steers a small correction of the reading speed, reported in parts per million. Tested on a simulated clock only.
- Host tests of the drift control and of the service with temporary files and the loopback address.

## [0.0.2] - First release

### Added

- High-quality audio resampler (`include/synwave/resampler.hpp`): a polyphase Kaiser-windowed sinc filter for one channel (`Resampler`) or two (`StereoResampler`), from 32, 44.1, 48, 88.2 or 96 kHz to 192 kHz or any rate the encoder asks for, with a fixed, declared latency and an exact pass-through when the rates are equal.
- Resampler settings (`include/synwave/resampler_config.hpp`, example in `docs/examples/resampler.conf`): input and output rates, pass-band edge, stop-band attenuation and the largest up-sampling factor, with validation and a configuration text reader.
- `docs/RESAMPLER.md`: the design, the measured figures and the format of the frames handed to SYNWAVE-ENCODER (planar 32-bit floats between -1 and +1, one array per channel, no code shared between the two repositories).
- Host tests on synthetic signals with a fixed seed: response flat within 0.1 dB up to 15 kHz, image rejection, THD+N of a 1 kHz tone, latency, output length, independence from the block size, reset, pass-through, invalid settings and the configuration reader.
- Host tests of the limits and failures of the resampler (`tests/test_media_limits.cpp`): the edges of every accepted range, a filter that is too large, the minimum filter length, extreme rates, silence, empty and one-sample blocks, a reset in the middle of a stream, the stereo wrapper with refused and mono input, and the edges of the configuration reader; and more cases for the bounded sample buffer (capacity one, order over many wraps, room reused after a pop).
- Host tests of faults in the signal (`tests/test_media_faults.cpp`): a NaN or infinite sample reaches only the outputs whose filter window holds it (checked exactly, for up- and down-sampling), the rest of the stream equals a clean one, a reset clears it, pass-through leaves it in place, a fault in one stereo channel does not reach the other, a full-scale square wave overshoots but stays bounded, denormal samples stay finite, and the sample buffer keeps values that are not finite in order.

### Changed

- README in eight languages: what the repository holds today (the resampler and its documentation) and its features marked as started.
- The tests share a small helper header (`tests/check.hpp`).

- The name and e-mail of the author are now in the file headers and in an author section of the README in the eight languages.
- README (eight languages): SYNWAVE-UPDATER added to the related repositories.
- The workflows use the newer pinned versions of the actions they call.

## [0.0.1]

- Repository skeleton: Bounded sample buffer with a drop counter; tests.
