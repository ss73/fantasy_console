#!/usr/bin/env python3
r"""titlepic: turns a picture into a full-screen 8 bpp title screen.

  titlepic.py PICTURE.png OUT [--text "PRESS START"]

PICTURE is an 8-bit PNG (palette or RGB) up to 320x240 with at most 254
colours after merging (more are merged, the closest rarely used pairs first).
Writes OUT.title, a 320x240 8 bpp bitmap (76,800 bytes) with the picture
centred on a margin of its darkest colour, and OUT.titlepal, its palette (256
RGB565 entries, little-endian, loaded to VRAM $1FA00). Index 0 stays unused,
since bitmap layers treat it as transparent; the picture gets 1-254; the text
is drawn in index 255 in the console font, centred in the bottom margin, so a
cart blinks it by rewriting that one palette entry.

Needs no libraries beyond cartpack's PNG reader."""
import argparse, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cartpack import read_png

W, H = 320, 240
TEXT = 255
ART = 254                                   # indices 1..254


def rgb565(c):
    r, g, b = c
    return (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3


def dist(a, b):
    return (a[0] - b[0]) ** 2 * 3 + (a[1] - b[1]) ** 2 * 4 + (a[2] - b[2]) ** 2 * 2


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('picture')
    ap.add_argument('out')
    ap.add_argument('--text', default='PRESS START')
    a = ap.parse_args()

    here = os.path.dirname(os.path.abspath(__file__))
    font = open(os.path.join(here, '..', 'rom', 'font.bin'), 'rb').read()
    w, h, rows = read_png(a.picture)
    if w > W or h > H:
        sys.exit(f'titlepic: {a.picture} is {w}x{h}, larger than {W}x{H}')

    count = {}
    for row in rows:
        for c in row:
            count[c] = count.get(c, 0) + 1
    merged = {c: c for c in count}          # colour -> the colour it is shown as
    while len(count) > ART:                 # merge the cheapest pair: distance x the rarer one's use
        cols = list(count)
        best = None
        for i, p in enumerate(cols):
            for q in cols[i + 1:]:
                cost = dist(p, q) * min(count[p], count[q])
                if best is None or cost < best[0]:
                    best = (cost, p, q)
        _, p, q = best
        keep, drop = (p, q) if count[p] >= count[q] else (q, p)
        count[keep] += count.pop(drop)
        for c, to in merged.items():
            if to == drop:
                merged[c] = keep

    colours = sorted(count, key=lambda c: -count[c])
    index = {c: i + 1 for i, c in enumerate(colours)}
    dark = min(colours, key=lambda c: c[0] * 3 + c[1] * 4 + c[2] * 2)

    out = bytearray([index[dark]]) * (W * H)
    x0, y0 = (W - w) // 2, (H - h) // 2
    for y, row in enumerate(rows):
        for x, c in enumerate(row):
            out[(y0 + y) * W + x0 + x] = index[merged[c]]

    tx = (W - len(a.text) * 8) // 2
    ty = y0 + h + (H - y0 - h - 8) // 2
    if ty + 8 > H:
        sys.exit('titlepic: no margin below the picture for the text')
    for i, ch in enumerate(a.text.encode()):
        for gy in range(8):
            bits = font[ch * 8 + gy]
            for gx in range(8):
                if bits & (0x80 >> gx):
                    out[(ty + gy) * W + tx + i * 8 + gx] = TEXT

    pal = [(0, 0, 0)] * 256
    for c in colours:
        pal[index[c]] = c
    pal[TEXT] = (255, 255, 255)
    open(a.out + '.title', 'wb').write(out)
    open(a.out + '.titlepal', 'wb').write(b''.join(struct.pack('<H', rgb565(c)) for c in pal))
    print(f'titlepic: {len(count)} colours, text at y={ty}')


if __name__ == '__main__':
    main()
