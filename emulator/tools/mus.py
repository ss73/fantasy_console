#!/usr/bin/env python3
r"""mus: compiles a music text file into a MUS chunk for the kernal driver.

  mus.py tune.mus -o tune.mus.bin [--inc tune.mus.inc] [--samples LIST]

Text format (# starts a comment):

  instrument lead wave=pulse width=8 attack=0 decay=6 sustain=10 release=4 volume=48
  instrument bell wave=triangle decay=9 sustain=0 release=6 volume=40 ring

  song theme speed=5
    1: @lead o4 l8 $ c e g >c< g e c4 r4
    2: @bass o2 l4 c c g g
    4: %kick r8 %snare r8

  sfx zap speed=1          # a song whose channel 1 is used as a sound effect
    1: @zap o6 l32 c b a g f e d c

Instrument options: wave = pulse | triangle | saw | noise, width 0-15 (pulse
width (n+1)/32), attack/decay/sustain/release 0-15, volume 0-63, sync, ring.

Channels 1-4 play on APU voices 0-3. MML in a channel:
  c d e f g a b   notes, + or # sharp, - flat, then a length and dots
  r               rest, with a length and dots
  o4 < >          octave (C0..B7), down, up
  l8              default length (1, 2, 4, 8, 16, 32 and dotted)
  @name           instrument          v40   volume 0-63
  $               loop point: the channel repeats from here forever
  %name / %3      play a PCM sample on voice 4 (names from --samples)
A whole note is 32 ticks; speed is frames per tick. Songs and sound effects
are numbered in file order; --inc writes SONG_<NAME> constants for ca65."""
import argparse, re, struct, sys

WAVES = {'pulse': 0, 'triangle': 1, 'saw': 2, 'sawtooth': 2, 'noise': 3}
SEMI = {'c': 0, 'd': 2, 'e': 4, 'f': 5, 'g': 7, 'a': 9, 'b': 11}
WHOLE = 32


def fail(where, msg):
    sys.exit(f'mus: {where}: {msg}')


def ticks(where, n, dots):
    if n not in (1, 2, 4, 8, 16, 32):
        fail(where, f'length {n} not one of 1, 2, 4, 8, 16, 32')
    t = WHOLE // n
    add = t
    for _ in range(dots):
        add //= 2
        if add == 0:
            fail(where, 'too many dots')
        t += add
    return t


def compile_channel(where, text, instruments, samples):
    out = bytearray()
    octave, length, dots_default = 4, 4, 0
    loop = False
    i = 0
    tok = re.compile(r'\s*(?:([a-g])([+#-]?)(\d*)(\.*)|(r)(\d*)(\.*)|o(\d)|(<)|(>)|l(\d+)(\.*)'
                     r'|@(\w+)|v(\d+)|(\$)|%(\w+)|(\|))', re.I)
    text = text.strip()
    while i < len(text):
        m = tok.match(text, i)
        if not m or m.end() == i:
            fail(where, f'cannot read "{text[i:i + 12]}"')
        i = m.end()
        g = m.groups()
        if g[0]:
            note = octave * 12 + SEMI[g[0].lower()] + {'+': 1, '#': 1, '-': -1, '': 0}[g[1]]
            if not 0 <= note < 96:
                fail(where, 'note out of range (C0..B7)')
            n = int(g[2]) if g[2] else length
            d = len(g[3]) if g[2] or g[3] else dots_default
            out += bytes([note, ticks(where, n, d)])
        elif g[4]:
            n = int(g[5]) if g[5] else length
            d = len(g[6]) if g[5] or g[6] else dots_default
            out += bytes([0x60, ticks(where, n, d)])
        elif g[7]:
            octave = int(g[7])
        elif g[8]:
            octave -= 1
        elif g[9]:
            octave += 1
        elif g[10]:
            length, dots_default = int(g[10]), len(g[11])
            ticks(where, length, dots_default)
        elif g[12]:
            if g[12] not in instruments:
                fail(where, f'unknown instrument {g[12]}')
            out += bytes([0x61, instruments[g[12]]])
        elif g[13]:
            v = int(g[13])
            if v > 63:
                fail(where, 'volume is 0-63')
            out += bytes([0x62, v])
        elif g[14]:
            out.append(0x63)
            loop = True
        elif g[15]:
            name = g[15]
            idx = int(name) if name.isdigit() else samples.get(name)
            if idx is None:
                fail(where, f'unknown sample {name} (pass --samples)')
            out += bytes([0x66, idx])
    out.append(0x64 if loop else 0x65)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('source')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--inc', help='write SONG_<NAME> constants here')
    ap.add_argument('--samples', help='sample list (NAME=FILE lines), for %%name')
    a = ap.parse_args()

    samples = {}
    if a.samples:
        n = 0
        for line in open(a.samples):
            line = line.split('#', 1)[0].strip()
            if line:
                samples[line.split('=', 1)[0].strip()] = n
                n += 1

    instruments, inst_bytes, songs = {}, [], []
    current = None
    for lineno, raw in enumerate(open(a.source), 1):
        where = f'{a.source}:{lineno}'
        line = raw.split('#', 1)[0].strip()
        if not line:
            continue
        words = line.split()
        if words[0] == 'instrument':
            if len(words) < 2:
                fail(where, 'instrument needs a name')
            opts = {'wave': 'pulse', 'width': '8', 'attack': '0', 'decay': '6', 'sustain': '8',
                    'release': '4', 'volume': '48'}
            flags = 0
            for w in words[2:]:
                if w == 'sync': flags |= 2
                elif w == 'ring': flags |= 4
                elif '=' in w:
                    k, v = w.split('=', 1)
                    if k not in opts: fail(where, f'unknown option {k}')
                    opts[k] = v
                else: fail(where, f'cannot read {w}')
            if opts['wave'] not in WAVES: fail(where, f'unknown wave {opts["wave"]}')
            vals = {k: int(v) for k, v in opts.items() if k != 'wave'}
            for k in ('width', 'attack', 'decay', 'sustain', 'release'):
                if not 0 <= vals[k] <= 15: fail(where, f'{k} is 0-15')
            if not 0 <= vals['volume'] <= 63: fail(where, 'volume is 0-63')
            instruments[words[1]] = len(inst_bytes)
            inst_bytes.append(bytes([WAVES[opts['wave']] | vals['width'] << 4,
                                     vals['attack'] << 4 | vals['decay'],
                                     vals['sustain'] << 4 | vals['release'],
                                     vals['volume'], flags, 0]))
        elif words[0] in ('song', 'sfx'):
            if len(words) < 2:
                fail(where, f'{words[0]} needs a name')
            speed = 6
            for w in words[2:]:
                if w.startswith('speed='): speed = int(w[6:])
                else: fail(where, f'cannot read {w}')
            if not 1 <= speed <= 255: fail(where, 'speed is 1-255')
            current = {'name': words[1], 'speed': speed, 'ch': {}}
            songs.append(current)
        elif re.match(r'^[1-4]:', line):
            if current is None:
                fail(where, 'channel line outside a song')
            ch = int(line[0]) - 1
            current['ch'].setdefault(ch, []).append((where, line[2:]))
        else:
            fail(where, f'cannot read "{line}"')

    if not songs:
        sys.exit('mus: no songs')
    header = 2 + 9 * len(songs) + 6 * len(inst_bytes)
    streams = bytearray()
    table = bytearray()
    for s in songs:
        table.append(s['speed'])
        for ch in range(4):
            if ch in s['ch']:
                where = s['ch'][ch][0][0]
                text = ' '.join(t for _, t in s['ch'][ch])   # continuation lines join
                data = compile_channel(where, text, instruments, samples)
                table += struct.pack('<H', header + len(streams))
                streams += data
            else:
                table += struct.pack('<H', 0)
    out = bytes([len(songs), len(inst_bytes)]) + table + b''.join(inst_bytes) + streams
    if len(out) > 16384:
        sys.exit(f'mus: {len(out)} bytes, more than the 16 KB the MUS chunk allows')
    open(a.output, 'wb').write(out)
    if a.inc:
        with open(a.inc, 'w') as f:
            f.write(f'; generated by mus.py from {a.source}\n')
            for i, s in enumerate(songs):
                f.write(f'SONG_{s["name"].upper()} = {i}\n')
            for name, i in samples.items():
                f.write(f'SAMPLE_{name.upper()} = {i}\n')


if __name__ == '__main__':
    main()
