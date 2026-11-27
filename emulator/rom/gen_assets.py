#!/usr/bin/env python3
"""Generates rom/font.bin, rom/palette.bin and rom/notes.bin.

font.bin: 128 glyphs x 8 bytes, bit 7 = leftmost pixel, from Daniel Hepper's
public-domain font8x8_basic.h (IBM VGA-derived).
palette.bin: 256 x RGB565 little-endian: 16 base colours, a 6x6x6 colour
cube (16-231) and a 24-step grey ramp (232-255)."""
import re, sys, os

here = os.path.dirname(os.path.abspath(__file__))

def font(header):
    src = open(header).read()
    body = src[src.index('font8x8_basic'):]
    rows = re.findall(r'\{([^}]*)\}', body)[:128]
    out = bytearray()
    for r in rows:
        vals = [int(v, 16) for v in re.findall(r'0x[0-9A-Fa-f]+', r)]
        assert len(vals) == 8
        for v in vals:  # source: bit 0 = leftmost; ours: bit 7 = leftmost
            out.append(int(f'{v:08b}'[::-1], 2))
    assert len(out) == 1024
    return out

def rgb565(r, g, b):
    v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return bytes([v & 0xFF, v >> 8])

BASE = [  # 0 black ... 15 light grey
    (0x00, 0x00, 0x00), (0xFF, 0xFF, 0xFF), (0xC8, 0x3C, 0x3C), (0x5C, 0xD8, 0xD8),
    (0xA8, 0x48, 0xC8), (0x48, 0xB8, 0x48), (0x38, 0x40, 0xC0), (0xF0, 0xE0, 0x60),
    (0xE0, 0x88, 0x30), (0x88, 0x58, 0x20), (0xF8, 0x88, 0x88), (0x48, 0x48, 0x48),
    (0x80, 0x80, 0x80), (0x98, 0xF0, 0x88), (0x80, 0x98, 0xF8), (0xC0, 0xC0, 0xC0),
]

def palette():
    out = bytearray()
    for c in BASE:
        out += rgb565(*c)
    lv = [0, 51, 102, 153, 204, 255]
    for r in lv:
        for g in lv:
            for b in lv:
                out += rgb565(r, g, b)
    for i in range(24):
        v = 8 + i * 10
        out += rgb565(v, v, v)
    assert len(out) == 512
    return out

def notes():
    """APU FREQ values for C0..B7 (96 notes): value = f * 65536 / 22050."""
    out = bytearray()
    for i in range(96):
        f = 440.0 * 2 ** ((12 + i - 69) / 12)
        v = min(65535, round(f * 65536 / 22050))
        out += bytes([v & 0xFF, v >> 8])
    return out

if __name__ == '__main__':
    if len(sys.argv) > 1:
        open(os.path.join(here, 'font.bin'), 'wb').write(font(sys.argv[1]))
    open(os.path.join(here, 'palette.bin'), 'wb').write(palette())
    open(os.path.join(here, 'notes.bin'), 'wb').write(notes())
