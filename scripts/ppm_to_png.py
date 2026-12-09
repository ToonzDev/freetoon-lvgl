#!/usr/bin/env python3
"""Convert the simulator's PPM screenshots (P6) below the given directories to PNG.

Usage: ppm_to_png.py <dir> [<dir> ...]

Every *.ppm under a directory becomes a *.png next to it and the .ppm is deleted
(a PPM is about 1.4 MB, the PNG about 20 KB, and a browser opens the PNG).
Pure Python (zlib only): no pip install on the CI runner.
"""
import os
import struct
import sys
import zlib


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # header: P6 <w> <h> <maxval> then one whitespace byte, then w*h*3 bytes
    pos, fields = 0, []
    while len(fields) < 4:
        if pos >= len(data):          # empty or cut-off header: stop, do not spin
            raise ValueError("%s: truncated header" % path)
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            while data[pos:pos + 1] not in (b"\n", b""):
                pos += 1
            continue
        start = pos
        while pos < len(data) and not data[pos:pos + 1].isspace():
            pos += 1
        if pos > start:
            fields.append(data[start:pos])
    pos += 1
    if fields[0] != b"P6" or int(fields[3]) != 255:
        raise ValueError("%s: not an 8-bit P6 PPM" % path)
    w, h = int(fields[1]), int(fields[2])
    pix = data[pos:pos + w * h * 3]
    if len(pix) != w * h * 3:
        raise ValueError("%s: truncated" % path)
    return w, h, pix


def chunk(tag, body):
    return (struct.pack(">I", len(body)) + tag + body +
            struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF))


def write_png(path, w, h, pix):
    raw = b"".join(b"\x00" + pix[y * w * 3:(y + 1) * w * 3] for y in range(h))
    png = (b"\x89PNG\r\n\x1a\n" +
           chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(raw, 6)) +
           chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def main(dirs):
    n = 0
    for top in dirs:
        for root, _, files in os.walk(top):
            for name in sorted(files):
                if not name.endswith(".ppm"):
                    continue
                src = os.path.join(root, name)
                try:
                    w, h, pix = read_ppm(src)
                except ValueError as e:       # keep the .ppm, convert the rest
                    print("skipped %s" % e)
                    continue
                write_png(src[:-4] + ".png", w, h, pix)
                os.remove(src)
                n += 1
    print("converted %d screenshots to PNG" % n)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    main(sys.argv[1:])
