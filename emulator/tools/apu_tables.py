#!/usr/bin/env python3
"""Writes emulator/src/core/apu_tables.h, the APU filter's coefficient tables.

The tables are generated once and compiled in, so the filter's integer arithmetic gives the same
samples on every host (the emulator and the Pico 2 firmware share apu_synth.c)."""
import math
import os

FS = 22050

g = []                                  # tan(pi fc / fs) in 8.24, every 8th cutoff value
for i in range(257):
    n = i * 8
    f = min(30 + n * 5.85, 10500.0)     # kept below Nyquist, where tan() runs away
    g.append(round(math.tan(math.pi * f / FS) * (1 << 24)))

k = []                                  # 1 / Q in 8.24 per resonance step
for r in range(16):
    q = 0.7071 * 2 ** (r / 15 * 2)
    k.append(round((1 / q) * (1 << 24)))

out = ['/* Generated tables for the APU filter (apu_synth.c) by tools/apu_tables.py; do not edit. */',
       '/* g = tan(pi fc / 22,050) in 8.24 for cutoff n = 0, 8 .. 2048, fc = 30 + 5.85 n Hz (at most 10.5 kHz) */',
       'static const int32_t filt_g[257] = {']
for i in range(0, 257, 8):
    out.append('    ' + ', '.join(str(x) for x in g[i:i + 8]) + ',')
out.append('};')
out.append('/* k = 1 / Q in 8.24 for resonance 0-15, Q = 0.707 x 2^(2r/15) (0.71 .. 2.83) */')
out.append('static const int32_t filt_k[16] = {')
out.append('    ' + ', '.join(str(x) for x in k[:8]) + ',')
out.append('    ' + ', '.join(str(x) for x in k[8:]) + ',')
out.append('};')

here = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(here, '..', 'src', 'core', 'apu_tables.h'), 'w') as f:
    f.write('\n'.join(out) + '\n')
