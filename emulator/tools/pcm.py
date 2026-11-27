#!/usr/bin/env python3
r"""pcm: packs WAV files into a PCM chunk for the kernal sample player.

  pcm.py LIST -o samples.pcm.bin

LIST has NAME=FILE.wav lines (# comments allowed, paths relative to the
list); samples are numbered in list order. WAVs may be 8 or 16-bit, mono or
stereo, at any rate; they are mixed to mono, resampled down to at most
22,050 Hz and stored as signed 8-bit. Each sample's rate is stored as the
APU PCM_RATE value (rate / 86.13 Hz).

Chunk layout: count, then per sample offset (2 bytes, from the start of the
chunk), length (2) and rate (1), then the sample bytes. 64 KB at most."""
import argparse, os, struct, sys, wave

APU_RATE = 22050
STEP = APU_RATE / 256       # Hz per PCM_RATE unit


def load(path):
    with wave.open(path, 'rb') as w:
        ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if width not in (1, 2):
        sys.exit(f'pcm: {path}: only 8 or 16-bit WAV files')
    vals = []
    for i in range(n):
        acc = 0
        for c in range(ch):
            off = (i * ch + c) * width
            acc += raw[off] - 128 if width == 1 else struct.unpack_from('<h', raw, off)[0] >> 8
        vals.append(acc / ch)
    if rate > APU_RATE:                     # simple linear resampling down
        ratio = rate / APU_RATE
        vals = [vals[min(int(i * ratio), len(vals) - 1)] for i in range(int(len(vals) / ratio))]
        rate = APU_RATE
    return [max(-128, min(127, round(v))) for v in vals], rate


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('list')
    ap.add_argument('-o', '--output', required=True)
    a = ap.parse_args()

    base = os.path.dirname(a.list)
    items = []
    for line in open(a.list):
        line = line.split('#', 1)[0].strip()
        if line:
            name, path = line.split('=', 1)
            items.append((name.strip(), os.path.join(base, path.strip())))
    if not items or len(items) > 50:
        sys.exit('pcm: between 1 and 50 samples')

    header = 1 + 5 * len(items)
    table, data = bytearray([len(items)]), bytearray()
    for name, path in items:
        vals, rate = load(path)
        rate_reg = max(1, min(255, round(rate / STEP)))
        table += struct.pack('<HHB', header + len(data), len(vals), rate_reg)
        data += bytes(v & 0xFF for v in vals)
    out = bytes(table) + bytes(data)
    if len(out) > 65535:
        sys.exit(f'pcm: {len(out)} bytes, more than the 64 KB the PCM chunk allows')
    open(a.output, 'wb').write(out)


if __name__ == '__main__':
    main()
