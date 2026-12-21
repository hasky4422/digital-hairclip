"""Benchmark a local HairClip DHM1, DHM2 or raw 320x170 MPEG-1 clip via USB RAM."""
import argparse
import hashlib
from pathlib import Path
import re
import time
import zlib

import serial


def read_movie(path):
    data = path.read_bytes()
    if data.startswith((b"DHM1", b"DHM2")):
        v2 = data.startswith(b"DHM2")
        offset = 8 + int.from_bytes(data[4:8], "little")
        data = data[offset:]
        if v2:
            size, data = int.from_bytes(data[:4], "little"), data[4:]
            if size:
                if not len(data) < size <= 3000000:
                    raise ValueError("Invalid MPEG size")
                stream = zlib.decompressobj()
                data = stream.decompress(data, size + 1)
                if len(data) != size or not stream.eof or stream.unused_data:
                    raise ValueError("Invalid compressed MPEG")
    if not data.startswith(bytes.fromhex("000001b31400aa")) or len(data) > 3000000:
        raise ValueError(f"{path.name}: expected 320x170 MPEG-1 up to 3 MB")
    frames = data.split(b"\0\0\1\0")[1:]
    if not 1 <= len(frames) <= 900 or any(len(f) < 2 or (f[1] >> 3) & 7 not in (1, 2) for f in frames):
        raise ValueError(f"{path.name}: expected 1 to 900 I/P frames")
    return data, len(frames)


def response(port, marker, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline().decode(errors="replace").strip()
        if line:
            print(line, flush=True)
        if marker in line:
            return line
        if line.startswith("VIDRAM"):
            raise RuntimeError(line)
    raise TimeoutError(marker)


def benchmark(port, path):
    data, frames = read_movie(path)
    print(path.name, len(data), "bytes", frames, "frames", flush=True)
    port.write(f"\nVIDRAM {len(data)}\n".encode())
    response(port, "VIDRAM ready", 4)
    for i in range(0, len(data), 4096):
        chunk = data[i:i+4096]
        # ESP32-S3's HWCDC uses a 256-byte receive queue. Pace smaller
        # USB writes so a long burst cannot overrun it before readBytes.
        for start in range(0, len(chunk), 128):
            part = chunk[start:start+128]
            if port.write(part) != len(part):
                raise RuntimeError(f"Short write at offset {i+start}")
            time.sleep(.0015)
        ack = port.read(1)
        if ack != b"+":
            raise RuntimeError(f"Transfer stopped at offset {i}, reply {ack!r}")
    port.write(hashlib.md5(data).hexdigest().encode())
    result = response(port, "VIDRAM ms=", 65)
    values = dict(re.findall(r"(\w+)=(\d+)", result))
    if int(values["frames"]) != frames:
        raise RuntimeError("Incomplete playback")
    print(f"{frames*1000/int(values['ms']):.2f} fps, "
          f"{int(values['pixels'])*100/(frames*320*170):.1f}% pixels sent", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()
    with serial.Serial(args.port, 115200, timeout=2, write_timeout=4) as port:
        port.write(b"\nINFO\n")
        info = response(port, "build:", 5)
        if "Wi-Fi: off" not in info or int(info.split("build:")[-1]) < 52:
            raise RuntimeError("Requires HairClip build 52 or later with Wi-Fi off")
        for file in args.files:
            benchmark(port, file)
