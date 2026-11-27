#!/usr/bin/env python3
"""Converts runeloader frame dumps (binary P6 PPM) to PNG, optionally scaled
down, so they can be viewed with ordinary tools.
  tools/ppm2png.py build/frames/*.ppm   -> writes .png next to each file"""
import struct
import sys
import zlib


def read_ppm(path):
    data = open(path, 'rb').read()
    parts = []
    i = 0
    while len(parts) < 4:
        while data[i:i + 1].isspace():
            i += 1
        if data[i:i + 1] == b'#':
            while data[i:i + 1] not in (b'\n', b''):
                i += 1
            continue
        j = i
        while not data[j:j + 1].isspace():
            j += 1
        parts.append(data[i:j])
        i = j
    if parts[0] != b'P6':
        raise ValueError(f'{path}: not a P6 PPM')
    w, h, maxv = int(parts[1]), int(parts[2]), int(parts[3])
    return w, h, data[i + 1:i + 1 + w * h * 3]


def write_png(path, w, h, rgb):
    raw = b''.join(b'\x00' + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(tag, body):
        c = struct.pack('>I', len(body)) + tag + body
        return c + struct.pack('>I', zlib.crc32(tag + body) & 0xffffffff)

    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b'')
    open(path, 'wb').write(png)


for p in sys.argv[1:]:
    w, h, rgb = read_ppm(p)
    out = p[:-4] + '.png' if p.endswith('.ppm') else p + '.png'
    write_png(out, w, h, rgb)
    print(out)
