#!/usr/bin/env python3
"""Generates rom/font.bin, rom/palette.bin and rom/notes.bin.

font.bin: 128 glyphs x 8 bytes, bit 7 = leftmost pixel, from font.txt (the
console's own arcade-style font, drawn as ASCII art).
palette.bin: 256 x RGB565 little-endian: 16 base colours, a 6x6x6 colour
cube (16-231) and a 24-step grey ramp (232-255)."""
import os

here = os.path.dirname(os.path.abspath(__file__))

def font(path):
    """font.txt: a header line 'XX c' (hex code, character) followed by 8 rows of 8 '#'/'.'."""
    lines = [l.rstrip('\n') for l in open(path) if l.strip() and not l.startswith('//')]
    out = bytearray(1024)
    i = 0
    while i < len(lines):
        code = int(lines[i].split()[0], 16)
        rows = lines[i + 1:i + 9]
        assert len(rows) == 8 and all(len(r) == 8 and set(r) <= set('#.') for r in rows), lines[i]
        for y, r in enumerate(rows):
            out[code * 8 + y] = int(r.replace('#', '1').replace('.', '0'), 2)
        i += 9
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
    open(os.path.join(here, 'font.bin'), 'wb').write(font(os.path.join(here, 'font.txt')))
    open(os.path.join(here, 'palette.bin'), 'wb').write(palette())
    open(os.path.join(here, 'notes.bin'), 'wb').write(notes())
