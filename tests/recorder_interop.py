#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tests/recorder_interop.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""synwave-recordd as it runs: simulated audio over the loopback address, stopped and killed, its files read by ffmpeg.

Usage: recorder_interop.py PATH_TO_synwave-recordd. The audio is synthetic. Skipped without ffmpeg, unless
SYNWAVE_INTEROP_REQUIRED is set.
"""
from __future__ import annotations

import array
import math
import os
import random
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

RATE = 48000
SECONDS = 6.0


def programme() -> bytes:
    """One second of s16 stereo: tones and a little noise, the same on every run."""
    source = random.Random(1)
    samples = array.array("h")
    for n in range(RATE):
        t = n / RATE
        for tones in ((220.0, 1375.0, 5200.0), (330.0, 2750.0, 7800.0)):
            value = sum(0.15 * math.sin(2 * math.pi * f * t) for f in tones) + source.gauss(0.0, 0.02)
            samples.append(max(-32768, min(32767, int(value * 32767))))
    return samples.tobytes()


def serve(listener: socket.socket, data: bytes, stop: threading.Event) -> None:
    listener.settimeout(20)
    connection, _ = listener.accept()
    piece = RATE // 100 * 4
    start = time.monotonic()
    sent = 0
    with connection:
        while not stop.is_set():
            at = (sent * piece) % len(data)
            try:
                connection.sendall(data[at : at + piece])
            except OSError:
                return
            sent += 1
            time.sleep(max(0.0, start + sent * 0.01 - time.monotonic()))


def run(program: str, codec: str, how: signal.Signals, data: bytes, folder: Path) -> Path:
    folder.mkdir()
    listener = socket.create_server(("127.0.0.1", 0))
    settings = folder / "recordd.conf"
    settings.write_text(
        f"directory = out\nsegment_s = 3600\nmin_free_mb = 1\naudio = tcp:127.0.0.1:{listener.getsockname()[1]}\n"
        f"audio_format = s16\naudio_codec = {codec}\n",
        encoding="utf-8",
    )
    stop = threading.Event()
    feeder = threading.Thread(target=serve, args=(listener, data, stop), daemon=True)
    feeder.start()
    process = subprocess.Popen([program, "--config", str(settings)])
    try:
        time.sleep(SECONDS)
        process.send_signal(how)
        process.wait(timeout=20)
    finally:
        stop.set()
        if process.poll() is None:
            process.kill()
        feeder.join(timeout=25)
        listener.close()
    files = list((folder / "out").glob(f"*/*_audio.{codec}"))
    assert len(files) == 1, f"{codec}: expected one file, found {files}"
    return files[0]


def decoded_seconds(file: Path) -> float:
    result = subprocess.run(
        ["ffmpeg", "-v", "error", "-i", str(file), "-f", "s16le", "-ar", str(RATE), "-ac", "2", "pipe:1"],
        capture_output=True,
        check=False,
        timeout=60,
    )
    # A file cut in the middle of a page or frame may end with a complaint; what matters is the audio it gives.
    return len(result.stdout) / (RATE * 4)


def main() -> int:
    required = bool(os.environ.get("SYNWAVE_INTEROP_REQUIRED"))
    if shutil.which("ffmpeg") is None:
        print("recorder interop: no ffmpeg" + ("" if required else ", skipped"))
        return 1 if required else 0
    data = programme()
    with tempfile.TemporaryDirectory() as temporary:
        for codec in ("opus", "flac"):
            for how in (signal.SIGTERM, signal.SIGKILL):
                file = run(sys.argv[1], codec, how, data, Path(temporary) / f"{codec}-{how.name}")
                if not file.exists():
                    raise AssertionError("no file")
                seconds = decoded_seconds(file)
                size = file.stat().st_size
                print(f"{codec} {how.name}: {size} bytes, {seconds:.2f} s decoded, {size / max(seconds, 0.001):.0f} bytes/s")
                assert SECONDS - 3.0 <= seconds <= SECONDS + 1.0, f"{codec} {how.name}: {seconds} s"
    print("recorder interop: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
