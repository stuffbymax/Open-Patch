#!/usr/bin/env python3
"""Convert the preview tool's PPM screenshots to PNG (no third-party packages)."""
import struct, sys, zlib, glob, os

def convert(src, dst):
    with open(src, "rb") as f:
        assert f.readline().strip() == b"P6"
        w, h = map(int, f.readline().split()); f.readline()
        data = f.read()
    raw = b"".join(b"\x00" + data[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(dst, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))

for p in sorted(glob.glob(sys.argv[1] + "/*.ppm")):
    convert(p, p[:-4] + ".png")
    print(os.path.basename(p)[:-4] + ".png")
