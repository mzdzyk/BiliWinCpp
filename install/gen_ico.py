# -*- coding: utf-8 -*-
"""把 assets/i{size}.png 组装成一个多尺寸 ICO（PNG 帧，Vista+ 支持）"""
import io
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, "assets")
OUT = os.path.join(ASSETS, "app.ico")
SIZES = [16, 24, 32, 48, 64, 128, 256]

frames = []
for s in SIZES:
    p = os.path.join(ASSETS, "i%d.png" % s)
    data = io.open(p, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", p
    frames.append(data)

head = struct.pack("<HHH", 0, 1, len(frames))
entries = b""
offset = 6 + 16 * len(frames)
for s, data in zip(SIZES, frames):
    dim = 0 if s >= 256 else s
    entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), offset)
    offset += len(data)

blob = head + entries + b"".join(frames)
io.open(OUT, "wb").write(blob)
print("ico bytes:", len(blob), "frames:", len(frames))
