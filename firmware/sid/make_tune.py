#!/usr/bin/env python3
"""Builds console_test.sid: an original tune for testing the SID player, on the player in tune.s.

Writes tune_data.inc (instruments, wavetables, patterns, order lists, the frequency table),
assembles with the repository's cc65 (tools/cc65) and wraps the result in a PSID header.

The tune, in A minor at about 125 BPM, is meant to touch everything the SID-to-APU translation
does: an intro of a ring-modulated bell over 50 Hz chord arpeggios through a resonant low-pass
sweeping up; an A section with a pulse lead (width sweep, vibrato), an acid bass through a
resonant low-pass envelope and wavetable drums; a B section with a hard-sync lead whose
master, voice 3, is muted by 3OFF."""
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CC65 = os.path.join(HERE, '..', '..', 'tools', 'cc65', 'bin')
FRAMES_PER_ROW = 6                       # a row is a sixteenth note: 50 / 6 rows a second

NAMES = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}


def n(s):                                # 'A4', 'C#5', 'Bb3' -> note number, C0 = 0
    v = NAMES[s[0]]
    i = 1
    if s[i] == '#':
        v += 1; i += 1
    elif s[i] == 'b':
        v -= 1; i += 1
    return int(s[i:]) * 12 + v


# ---- wavetables: (control byte, note offset) per frame; ('abs', note) plays a fixed note;
# a table ends by holding its last entry, or by ('loop', k) back to its entry k

WAVES = {
    'silent':  [(0x00, 0)],
    'pulse':   [(0x41, 0)],
    'saw':     [(0x21, 0)],
    'kick':    [(0x41, ('abs', 'C5')), (0x11, ('abs', 'G3')), (0x11, ('abs', 'D3')), (0x11, ('abs', 'A2')),
                (0x11, ('abs', 'F2')), (0x10, ('abs', 'E2'))],
    'snare':   [(0x81, ('abs', 'C6')), (0x41, ('abs', 'E4')), (0x81, ('abs', 'A5')), (0x81, ('abs', 'G5')),
                (0x80, ('abs', 'G5'))],
    'hihat':   [(0x81, ('abs', 'C7')), (0x80, ('abs', 'C7'))],
    'minor':   [(0x41, 0), (0x41, 3), (0x41, 7), ('loop', 0)],
    'major':   [(0x41, 0), (0x41, 4), (0x41, 7), ('loop', 0)],
    'bell':    [(0x15, 0)],                       # triangle, ring modulated by voice 1
    'carrier': [(0x01, 12)],                      # no waveform: heard only through the ring; an
                                                  # octave up keeps the bell's partials harmonic
    'sync':    [(0x23, 7), (0x23, 7), (0x23, 12), (0x23, 12), (0x23, 14), (0x23, 14), (0x23, 19),
                (0x23, 19), (0x23, 24)],          # sawtooth synced to voice 3, the sweep rising
}

# ---- instruments

INSTRUMENTS = [  # name, AD, SR, wave, pulse width (top nibble), width sweep, vibrato delay,
                 # filter: (cutoff start, sweep per frame, mode, resonance) or None
    ('silent',  0x00, 0x00, 'silent',  8, 0x00, 0,  None),
    ('lead',    0x08, 0xA9, 'pulse',   4, 0x18, 10, None),
    ('bass',    0x05, 0x86, 'saw',     8, 0x00, 0,  (0x60, -6, 0x10, 0xC0)),
    ('kick',    0x00, 0xF5, 'kick',    8, 0x00, 0,  None),
    ('snare',   0x00, 0xF7, 'snare',   8, 0x00, 0,  None),
    ('hihat',   0x00, 0xA1, 'hihat',   8, 0x00, 0,  None),
    ('padmin',  0x48, 0xC8, 'minor',   6, 0x10, 0,  (0x10, 1, 0x10, 0x90)),
    ('padmaj',  0x48, 0xC8, 'major',   6, 0x10, 0,  (0x10, 1, 0x10, 0x90)),
    ('bell',    0x0B, 0x0B, 'bell',    8, 0x00, 0,  None),
    ('carrier', 0x00, 0xF0, 'carrier', 8, 0x00, 0,  None),
    ('synclead', 0x07, 0xA8, 'sync',   8, 0x00, 16, (0x48, 0, 0x10, 0x20)),   # low-pass at 3.4 kHz
                                                                            # against aliasing
    ('master',  0x00, 0xF0, 'pulse',   8, 0x00, 0,  None),
    ('bassdry', 0x05, 0x86, 'saw',     8, 0x00, 0,  None),   # the bridge's bass: the lead has the filter
]
INS = {name: i for i, (name, *_rest) in enumerate(INSTRUMENTS)}


# ---- patterns: lists of ('i', name), (note, rows), ('r', rows), ('3off', bool)

def pat(*bars):
    out = []
    for b in bars:
        out += b
    return out


def notes(spec, rows_each=None):         # 'A4:4 C5:2 r:2' -> events
    ev = []
    for tok in spec.split():
        name, rows = tok.split(':')
        ev.append(('r', int(rows)) if name == 'r' else (name, int(rows)))
    return ev


def rows_of(p):
    return sum(e[1] for e in p if e[0] not in ('i', '3off'))


# intro, 4 bars: Am F C G
INTRO_BELL = [('i', 'bell')] + notes('A5:8 E5:4 C5:4 F5:8 C5:4 A4:4 G5:8 E5:4 C5:4 B4:8 D5:4 G5:4')
INTRO_CARRIER = [('i', 'carrier')] + notes('A5:8 E5:4 C5:4 F5:8 C5:4 A4:4 G5:8 E5:4 C5:4 B4:8 D5:4 G5:4')
INTRO_PAD = [('3off', False), ('i', 'padmin'), ('A3', 16), ('i', 'padmaj'), ('F3', 16), ('C4', 16), ('G3', 16)]

# A, 8 bars: Am F C G twice
LEAD_A = [('i', 'lead')] + notes(
    'E5:4 D5:2 C5:2 B4:2 C5:2 A4:4 '
    'A4:2 C5:2 F5:4 E5:2 D5:2 C5:4 '
    'E5:4 G5:4 E5:2 D5:2 C5:4 '
    'D5:6 B4:2 G4:4 B4:4 '
    'A5:4 G5:2 E5:2 C5:4 E5:4 '
    'F5:4 E5:2 F5:2 A5:4 C6:4 '
    'G5:6 E5:2 C5:4 D5:2 E5:2 '
    'D5:8 B4:4 r:4')


def bass_bar(root):                      # eighth notes bouncing an octave
    lo, hi = root, root[:-1] + str(int(root[-1]) + 1)
    return [(lo, 2), (hi, 2)] * 4


BASS_A = [('i', 'bass')] + pat(*[bass_bar(r) for r in ['A1', 'F1', 'C2', 'G1'] * 2])


def drum_bar(fill=False):
    k, s, h = ('i', 'kick'), ('i', 'snare'), ('i', 'hihat')
    bar = [k, ('C4', 2), h, ('C4', 2), s, ('C4', 2), h, ('C4', 2),
           k, ('C4', 2), h, ('C4', 2), s, ('C4', 2)]
    bar += [s, ('C4', 1), ('C4', 1)] if fill else [h, ('C4', 1), ('C4', 1)]
    return bar


DRUMS_A = [('3off', False)] + pat(*[drum_bar(i % 4 == 3) for i in range(8)])

# B, 8 bars: F G Em Am twice; the sync lead and its muted master play the same melody
B_MELODY = notes('A4:8 C5:8 B4:8 D5:4 G5:4 E5:12 D5:4 C5:8 A4:8 '
                 'A4:4 C5:4 F5:8 G5:8 F5:4 D5:4 E5:8 B4:8 A4:16')
SYNC_B = [('i', 'synclead')] + B_MELODY
MASTER_B = [('3off', True), ('i', 'master')] + [(name, r) if name != 'r' else ('r', r) for name, r in B_MELODY]
BASS_B = [('i', 'bassdry')] + pat(*[bass_bar(r) for r in ['F1', 'G1', 'E1', 'A1'] * 2])

PATTERNS = [INTRO_CARRIER, INTRO_BELL, INTRO_PAD, LEAD_A, BASS_A, DRUMS_A, SYNC_B, BASS_B, MASTER_B]
ORDERS = [
    [0, 3, 6, 3],                         # voice 1: carrier, lead, sync lead, lead
    [1, 4, 7, 4],                         # voice 2: bell, bass, bass, bass
    [2, 5, 8, 5],                         # voice 3: pad, drums, sync master, drums
]


def encode(p):
    out, length = [], None
    for e in p:
        if e[0] == 'i':
            out += [0x61, INS[e[1]]]
        elif e[0] == '3off':
            out += [0x64, 0x80 if e[1] else 0x00]
        else:
            frames = e[1] * FRAMES_PER_ROW
            if frames != length:
                out += [0x62, frames]
                length = frames
            out.append(0x60 if e[0] == 'r' else n(e[0]))
    return out + [0xFE]


def main():
    for i, order in enumerate(ORDERS):    # every section lines up across the voices
        lens = [rows_of(PATTERNS[p]) for p in order]
        assert lens == [rows_of(PATTERNS[p]) for p in ORDERS[0]], (i, lens)

    lines = ['; Generated by make_tune.py; do not edit.', '']
    # wavetables: entry 0 is silence; byte offsets for jumps
    wtab, start = [], {}
    for name, entries in WAVES.items():
        start[name] = len(wtab) * 2
        base = len(wtab)
        for e in entries:
            if e[0] == 'loop':
                wtab.append((0xFF, (base + e[1]) * 2))
            else:
                ctrl, off = e
                wtab.append((ctrl, 0x80 | n(off[1]) if isinstance(off, tuple) else off & 0x7F))
        if entries[-1][0] != 'loop':      # hold the last entry
            wtab.append((0xFF, (len(wtab) - 1) * 2))
    assert len(wtab) * 2 <= 256
    lines.append('wtab:')
    for c, o in wtab:
        lines.append(f'        .byte ${c:02X}, ${o:02X}')

    cols = list(zip(*INSTRUMENTS))
    def table(label, vals):
        lines.append(f'{label}: .byte ' + ', '.join(f'${v & 0xFF:02X}' for v in vals))
    table('ins_ad', cols[1])
    table('ins_sr', cols[2])
    table('ins_wave', [start[w] for w in cols[3]])
    table('ins_pw', cols[4])
    table('ins_pwspd', cols[5])
    table('ins_vib', cols[6])
    table('ins_filt', [f[0] if f else 0 for f in cols[7]])
    table('ins_fspd', [f[1] if f else 0 for f in cols[7]])
    table('ins_fmode', [f[2] if f else 0 for f in cols[7]])
    table('ins_fres', [f[3] if f else 0 for f in cols[7]])

    freqs = []
    for k in range(96):                   # PAL: f = Hz x 2^24 / 985,248
        hz = 440 * 2 ** ((k - 57) / 12)
        freqs.append(min(65535, round(hz * 16777216 / 985248)))
    table('ftab_lo', [f & 0xFF for f in freqs])
    table('ftab_hi', [f >> 8 for f in freqs])

    for i, p in enumerate(PATTERNS):
        b = encode(p)
        lines.append(f'pat{i}:')
        for j in range(0, len(b), 16):
            lines.append('        .byte ' + ', '.join(f'${x:02X}' for x in b[j:j + 16]))
    lines.append('pat_lo: .byte ' + ', '.join(f'<pat{i}' for i in range(len(PATTERNS))))
    lines.append('pat_hi: .byte ' + ', '.join(f'>pat{i}' for i in range(len(PATTERNS))))
    for i, o in enumerate(ORDERS):
        lines.append(f'ord{i}: .byte ' + ', '.join(f'${x:02X}' for x in o) + ', $FF, $00')
    lines.append('ord_lo: .byte <ord0, <ord1, <ord2')
    lines.append('ord_hi: .byte >ord0, >ord1, >ord2')
    with open(os.path.join(HERE, 'tune_data.inc'), 'w') as f:
        f.write('\n'.join(lines) + '\n')

    build = os.path.join(HERE, 'build')
    os.makedirs(build, exist_ok=True)
    cfg = os.path.join(build, 'tune.cfg')
    with open(cfg, 'w') as f:
        f.write('MEMORY { RAM: start = $1000, size = $8000, file = %O; }\n'
                'SEGMENTS { CODE: load = RAM, type = ro; BSS: load = RAM, type = bss; }\n')
    obj, binf = os.path.join(build, 'tune.o'), os.path.join(build, 'tune.bin')
    subprocess.run([os.path.join(CC65, 'ca65'), '-o', obj, '-I', HERE, os.path.join(HERE, 'tune.s')], check=True)
    subprocess.run([os.path.join(CC65, 'ld65'), '-C', cfg, '-o', binf, obj], check=True)
    code = open(binf, 'rb').read()

    def field(s):
        return s.encode('latin-1')[:32].ljust(32, b'\0')
    header = (b'PSID' + struct.pack('>HHHHHHHI', 2, 0x7C, 0x1000, 0x1000, 0x1003, 1, 1, 0)
              + field('Console Test Tune') + field('Pico Retro Console') + field('2026 Pico Retro Console')
              + struct.pack('>HBBH', 0x0024, 0, 0, 0))   # PAL, 8580
    assert len(header) == 0x7C
    out = os.path.join(HERE, 'console_test.sid')
    with open(out, 'wb') as f:
        f.write(header + code)
    total_rows = sum(rows_of(PATTERNS[p]) for p in ORDERS[0])
    print(f'{out}: {len(code)} bytes at $1000, {total_rows * FRAMES_PER_ROW / 50:.1f} s before it loops')


if __name__ == '__main__':
    sys.exit(main())
