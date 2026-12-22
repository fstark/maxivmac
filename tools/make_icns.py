#!/usr/bin/env python3
"""Build a macOS .icns from a pixel-art PNG, scaled with hard pixel edges.

    tools/make_icns.py assets/icons/maxivmac-color.png assets/icons/maxivmac.icns

The source is scaled by whole multiples (nearest neighbour) to every
iconset size that is a multiple of its width, then packed with iconutil.
No dependencies beyond the standard library and macOS's iconutil.
Reads 8-bit grey/RGB/RGBA and 1/2/4/8-bit palette PNGs (non-interlaced).
"""

import os
import struct
import subprocess
import sys
import tempfile
import zlib


def read_png(path):
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        sys.exit(f"{path}: not a PNG")
    pos, idat, palette, trns = 8, b"", None, b""
    while pos < len(data):
        n = struct.unpack(">I", data[pos:pos + 4])[0]
        kind, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
        elif kind == b"PLTE":
            palette = [tuple(body[i:i + 3]) for i in range(0, len(body), 3)]
        elif kind == b"tRNS":
            trns = body
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    if interlace:
        sys.exit(f"{path}: interlaced PNGs are not supported")
    channels = {0: 1, 2: 3, 3: 1, 6: 4}.get(ctype)
    if channels is None or (ctype != 3 and depth != 8):
        sys.exit(f"{path}: unsupported PNG (colour type {ctype}, depth {depth})")

    raw = zlib.decompress(idat)
    stride = (w * channels * depth + 7) // 8
    bpp = max(1, channels * depth // 8)
    rows, prev, pos = [], bytearray(stride), 0
    for _ in range(h):
        ftype, line = raw[pos], bytearray(raw[pos + 1:pos + 1 + stride])
        pos += 1 + stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if ftype == 1:
                line[i] = (line[i] + a) & 0xFF
            elif ftype == 2:
                line[i] = (line[i] + b) & 0xFF
            elif ftype == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif ftype == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 0xFF
        rows.append(line)
        prev = line

    pixels = []  # rows of (r, g, b, a)
    for line in rows:
        row = []
        for x in range(w):
            if ctype == 3:
                bit = x * depth
                idx = (line[bit // 8] >> (8 - depth - bit % 8)) & ((1 << depth) - 1)
                r, g, b = palette[idx]
                row.append((r, g, b, trns[idx] if idx < len(trns) else 255))
            elif ctype == 0:
                v = line[x]
                row.append((v, v, v, 255))
            elif ctype == 2:
                row.append(tuple(line[x * 3:x * 3 + 3]) + (255,))
            else:
                row.append(tuple(line[x * 4:x * 4 + 4]))
        pixels.append(row)
    return w, h, pixels


def write_png(path, pixels):
    h, w = len(pixels), len(pixels[0])
    raw = b"".join(b"\x00" + bytes(c for px in row for c in px) for row in pixels)

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def scale(pixels, k):
    return [[px for px in row for _ in range(k)] for row in pixels for _ in range(k)]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, out = sys.argv[1], sys.argv[2]
    w, h, pixels = read_png(src)
    if w != h:
        sys.exit(f"{src}: must be square ({w}x{h})")

    # iconset entry -> pixel size
    entries = {
        "icon_16x16": 16, "icon_16x16@2x": 32, "icon_32x32": 32, "icon_32x32@2x": 64,
        "icon_128x128": 128, "icon_128x128@2x": 256, "icon_256x256": 256,
        "icon_256x256@2x": 512, "icon_512x512": 512, "icon_512x512@2x": 1024,
    }
    with tempfile.TemporaryDirectory() as tmp:
        iconset = os.path.join(tmp, "icon.iconset")
        os.mkdir(iconset)
        for name, size in entries.items():
            if size % w == 0:  # only whole multiples keep the pixels crisp
                write_png(os.path.join(iconset, name + ".png"), scale(pixels, size // w))
        subprocess.run(["iconutil", "-c", "icns", iconset, "-o", out], check=True)
    print(f"{out}: from {src} ({w}x{h})")


if __name__ == "__main__":
    main()
