#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tests/interop.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""synwave-mediad against programs of others on the loopback address: ffmpeg as RTP (L24, as AES67 carries it) and SRT
sender and as receiver of our RTP, and an Icecast server fed by ffmpeg with compressed audio that ffmpeg decodes. Every
signal is a generated test tone. A part whose programs are missing is skipped, unless SYNWAVE_INTEROP_REQUIRED is set."""
from __future__ import annotations

import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SERVICE = str(Path(sys.argv[1]).resolve())
FFMPEG = shutil.which("ffmpeg")
ICECAST = shutil.which("icecast2") or shutil.which("icecast")
QUIET = [FFMPEG, "-hide_banner", "-loglevel", "error", "-nostdin"]
TONE = ["-re", "-f", "lavfi", "-i", "sine=frequency=1000:sample_rate=48000", "-ac", "2"]


def start(command: list[str], log: Path) -> subprocess.Popen:
    return subprocess.Popen(command, stdout=log.open("wb"), stderr=subprocess.STDOUT)


def stop(*processes: subprocess.Popen) -> None:
    for process in processes:
        process.terminate()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def service(directory: Path, name: str, settings: str) -> subprocess.Popen:
    (directory / f"{name}.conf").write_text(settings + f"status_file = {name}.json\nstatus_interval_ms = 100\n")
    return start([SERVICE, "--config", str(directory / f"{name}.conf")], directory / f"{name}.log")


def wait_for_tone(directory: Path, name: str, seconds: float = 40.0) -> dict:
    """The state once the input has a level: the generator of ffmpeg is at -18 dBFS (-21 as a mean)."""
    last: dict = {}
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        time.sleep(0.2)
        try:
            last = json.loads((directory / f"{name}.json").read_text())
        except (OSError, json.JSONDecodeError):
            continue
        if last["level_dbfs"] > -30.0:
            return last
    logs = "\n".join(f"--- {p.name}\n{p.read_text(errors='replace')[-2000:]}" for p in directory.glob("*.log"))
    raise AssertionError(f"{name}: no tone, state {last}\n{logs}")


def rtp(directory: Path) -> None:
    receiver = service(directory, "rtp", "input = rtp:127.0.0.1:39491\n")
    time.sleep(0.3)
    sender = start(QUIET + TONE + ["-c:a", "pcm_s24be", "-payload_type", "97", "-f", "rtp", "rtp://127.0.0.1:39491?pkt_size=300"],
                   directory / "rtp-ffmpeg.log")
    try:
        state = wait_for_tone(directory, "rtp")
        assert state["rtp"]["received"] > 0 and state["rtp"]["lost"] == 0, state
    finally:
        stop(sender, receiver)


def rtp_output(directory: Path) -> None:
    (directory / "out.sdp").write_text("v=0\no=- 1 1 IN IP4 127.0.0.1\ns=synwave test\nc=IN IP4 127.0.0.1\nt=0 0\n"
                                       "m=audio 39493 RTP/AVP 97\na=rtpmap:97 L24/48000/2\na=ptime:1\n")
    heard = directory / "heard.s16"
    listener = start(QUIET + ["-protocol_whitelist", "file,udp,rtp", "-i", str(directory / "out.sdp"), "-t", "2", "-f", "s16le",
                              str(heard)], directory / "out-ffmpeg.log")
    time.sleep(1.0)
    sender = service(directory, "out", "input = tone:1000\noutput_rtp = 127.0.0.1:39493\n")
    try:
        listener.wait(timeout=40)
    finally:
        stop(listener, sender)
    data = heard.read_bytes()
    values = struct.unpack(f"<{len(data) // 2}h", data[: len(data) // 2 * 2])
    rms = math.sqrt(sum(v * v for v in values) / len(values)) / 32768.0
    assert len(values) > 48000 and 0.30 < rms < 0.40, (len(values), rms)  # a sine of amplitude 0.5


def srt(directory: Path) -> None:
    (directory / "pass").write_text("interop-passphrase\n")
    receiver = service(directory, "srt", "input = srt:127.0.0.1:39494\nsrt_passphrase_file = pass\n"
                                         f"decoder = {FFMPEG} -hide_banner -loglevel error -probesize 32768 -analyzeduration 0 "
                                         "-f mpegts -i pipe:0 -f s16le -ar 48000 -ac 2 -flush_packets 1 pipe:1\n")
    time.sleep(0.3)
    sender = start(QUIET + TONE + ["-c:a", "mp2", "-f", "mpegts", "srt://127.0.0.1:39494?passphrase=interop-passphrase"],
                   directory / "srt-ffmpeg.log")
    try:
        assert wait_for_tone(directory, "srt")["connections"] >= 1
    finally:
        stop(sender, receiver)


def icecast(directory: Path) -> None:
    (directory / "icecast.xml").write_text(f"""<icecast>
  <limits><clients>8</clients><sources>2</sources><burst-size>16384</burst-size></limits>
  <authentication><source-password>test-source</source-password><relay-password>test-relay</relay-password>
    <admin-user>admin</admin-user><admin-password>test-admin</admin-password></authentication>
  <hostname>localhost</hostname>
  <listen-socket><port>39495</port><bind-address>127.0.0.1</bind-address></listen-socket>
  <paths><basedir>{directory}</basedir><logdir>{directory}</logdir><webroot>{directory}</webroot><adminroot>{directory}</adminroot></paths>
  <logging><accesslog>access.log</accesslog><errorlog>error.log</errorlog></logging>
</icecast>
""")
    server = start([ICECAST, "-c", str(directory / "icecast.xml")], directory / "icecast.log")
    time.sleep(1.0)
    source = start(QUIET + TONE + ["-c:a", "libmp3lame", "-b:a", "128k", "-content_type", "audio/mpeg", "-f", "mp3",
                                   "icecast://source:test-source@127.0.0.1:39495/tone"], directory / "icecast-ffmpeg.log")
    time.sleep(2.0)
    receiver = service(directory, "icecast", "input = icecast:http://127.0.0.1:39495/tone\n"
                                             f"decoder = {FFMPEG} -hide_banner -loglevel error -probesize 4096 -analyzeduration 0 "
                                             "-f mp3 -i pipe:0 -f s16le -ar 48000 -ac 2 -flush_packets 1 pipe:1\n")
    try:
        assert wait_for_tone(directory, "icecast")["connections"] >= 1
    finally:
        stop(receiver, source, server)


def main() -> int:
    required = bool(os.environ.get("SYNWAVE_INTEROP_REQUIRED"))
    protocols = ""
    if FFMPEG:
        protocols = subprocess.run([FFMPEG, "-hide_banner", "-protocols"], capture_output=True, text=True, check=True).stdout
    help_text = (Path(sys.argv[1]).parent / "CMakeCache.txt")
    with_srt = "SRT_FOUND:INTERNAL=1" in help_text.read_text() if help_text.is_file() else False
    parts = [("rtp", rtp, bool(FFMPEG)), ("rtp output", rtp_output, bool(FFMPEG)),
             ("srt", srt, bool(FFMPEG) and with_srt and "srt" in protocols.split()), ("icecast", icecast, bool(FFMPEG and ICECAST))]
    failed = False
    for name, run, possible in parts:
        if not possible:
            print(f"interop {name}: SKIPPED (programs or libsrt missing)")
            failed = failed or required
            continue
        with tempfile.TemporaryDirectory() as directory:
            try:
                run(Path(directory))
                print(f"interop {name}: ok")
            except (AssertionError, OSError, subprocess.SubprocessError) as error:
                print(f"interop {name}: FAILED {error}")
                failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
