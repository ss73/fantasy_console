#!/usr/bin/env python3
"""Prints peak and RMS level per time slice of a mono 16-bit WAV (fcrun --wav)."""
import struct, sys, wave

path = sys.argv[1]
slice_s = float(sys.argv[2]) if len(sys.argv) > 2 else 0.5
with wave.open(path, 'rb') as w:
    rate, n = w.getframerate(), w.getnframes()
    data = struct.unpack(f'<{n}h', w.readframes(n))
step = int(rate * slice_s)
print(f'{path}: {n} samples, {n / rate:.2f} s')
for i in range(0, n, step):
    seg = data[i:i + step]
    peak = max(abs(x) for x in seg)
    rms = int((sum(x * x for x in seg) / len(seg)) ** 0.5)
    print(f'{i / rate:6.2f} s  peak {peak:6d}  rms {rms:6d}  ' + '#' * (rms // 300))
