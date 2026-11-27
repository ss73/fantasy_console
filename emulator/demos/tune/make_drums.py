#!/usr/bin/env python3
"""Synthesises the tune demo's drum samples (kick, snare, hat) as 8-bit WAVs."""
import math, os, random, struct, wave

RATE = 11025
here = os.path.dirname(os.path.abspath(__file__))
random.seed(1)


def save(name, samples):
    with wave.open(os.path.join(here, name), 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(1)
        w.setframerate(RATE)
        w.writeframes(bytes(max(0, min(255, int(128 + s * 127))) for s in samples))


def kick():
    out, phase = [], 0.0
    for i in range(int(RATE * 0.22)):
        t = i / RATE
        f = 40 + 110 * math.exp(-t * 30)      # pitch drops from 150 Hz to 40 Hz
        phase += 2 * math.pi * f / RATE
        out.append(math.sin(phase) * math.exp(-t * 14))
    return out


def snare():
    out = []
    for i in range(int(RATE * 0.16)):
        t = i / RATE
        tone = math.sin(2 * math.pi * 190 * t) * math.exp(-t * 30) * 0.5
        noise = (random.random() * 2 - 1) * math.exp(-t * 22) * 0.8
        out.append(max(-1, min(1, tone + noise)))
    return out


def hat():
    out, prev = [], 0.0
    for i in range(int(RATE * 0.05)):
        t = i / RATE
        n = random.random() * 2 - 1
        out.append((n - prev) * 0.5 * math.exp(-t * 70))   # differenced noise: brighter
        prev = n
    return out


save('kick.wav', kick())
save('snare.wav', snare())
save('hat.wav', hat())
