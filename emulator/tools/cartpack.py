#!/usr/bin/env python3
r"""cartpack: builds a .cart file.

  cartpack.py -o game.cart --title "My Game" (--rom game.bin | --lua main.lua) \
      [--author NAME] [--id N] [--network] [--autoboot] \
      [--ram ADDR[:BANK]=FILE ...] [--vram ADDR=FILE ...] \
      [--asset NAME=FILE ...] [--assets-file LIST] [--label COVER.png] \
      [--mus MUSIC.bin] [--pcm SAMPLES.bin]

ROM is a binary of 16 KB banks loaded from ROM bank 3 (entry at $C000 of
bank 3). --lua makes a Lua cart instead: the source goes in the CODE chunk
(64 KB at most) and the 6502 stays halted. An assets file lists NAME=FILE lines (# comments allowed), with
paths relative to the list. The label is the launcher's cover image: any
8-bit PNG, scaled to 128x96 and mapped onto the console's default palette.
MUS and PCM are the outputs of mus.py and pcm.py; they load into RAM banks
14-15 and 6-13. See src/emu/host.c for the chunk layout."""
import argparse, os, struct, sys, zlib


def chunk(tag, data):
    assert len(tag) == 4
    return tag.encode() + struct.pack('<I', len(data)) + data


def num(s):
    return int(s, 0)


LABEL_W, LABEL_H = 128, 96


def read_png(path):
    """Minimal PNG reader: 8-bit greyscale, RGB, RGBA or palette, not
    interlaced. Returns (width, height, rows of (r, g, b) tuples)."""
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        sys.exit(f'cartpack: {path} is not a PNG')
    pos, idat, plte = 8, b'', None
    while pos < len(data):
        n, typ = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if typ == b'IHDR':
            w, h, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif typ == b'PLTE':
            plte = [tuple(body[i:i + 3]) for i in range(0, len(body), 3)]
        elif typ == b'IDAT':
            idat += body
        pos += 12 + n
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(ctype)
    if depth != 8 or interlace or channels is None:
        sys.exit(f'cartpack: {path}: only 8-bit, non-interlaced PNGs are supported')
    raw = zlib.decompress(idat)
    stride = w * channels
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - channels] if i >= channels else 0
            b = prev[i]
            c = prev[i - channels] if i >= channels else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        px = []
        for x in range(w):
            v = line[x * channels:(x + 1) * channels]
            if ctype == 3: px.append(plte[v[0]])
            elif channels <= 2: px.append((v[0], v[0], v[0]))
            else: px.append((v[0], v[1], v[2]))
        rows.append(px)
        prev = line
    return w, h, rows


def make_label(path):
    """128x96, 8 bpp, indices into the console's default palette."""
    here = os.path.dirname(os.path.abspath(__file__))
    pal_bytes = open(os.path.join(here, '..', 'rom', 'palette.bin'), 'rb').read()
    pal = []
    for i in range(256):
        v = pal_bytes[i * 2] | pal_bytes[i * 2 + 1] << 8
        pal.append((((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
    w, h, rows = read_png(path)
    cache, out = {}, bytearray()
    for y in range(LABEL_H):
        for x in range(LABEL_W):
            # average the source pixels that fall in this label pixel
            x0, x1 = x * w // LABEL_W, max(x * w // LABEL_W + 1, (x + 1) * w // LABEL_W)
            y0, y1 = y * h // LABEL_H, max(y * h // LABEL_H + 1, (y + 1) * h // LABEL_H)
            area = [rows[j][i] for j in range(y0, y1) for i in range(x0, x1)]
            c = tuple(sum(p[k] for p in area) // len(area) for k in range(3))
            if c not in cache:
                cache[c] = min(range(256), key=lambda i: (pal[i][0] - c[0]) ** 2 * 3 +
                               (pal[i][1] - c[1]) ** 2 * 4 + (pal[i][2] - c[2]) ** 2 * 2)
            out.append(cache[c])
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--title', default='Untitled')
    ap.add_argument('--author', default='')
    ap.add_argument('--id', type=num, default=None, help='cart id (default: CRC32 of the title)')
    kind = ap.add_mutually_exclusive_group(required=True)
    kind.add_argument('--rom', help='6502 cart: ROM banks')
    kind.add_argument('--lua', help='Lua cart: the program source')
    ap.add_argument('--network', action='store_true')
    ap.add_argument('--autoboot', action='store_true')
    ap.add_argument('--ram', action='append', default=[])
    ap.add_argument('--vram', action='append', default=[])
    ap.add_argument('--asset', action='append', default=[])
    ap.add_argument('--assets-file')
    ap.add_argument('--label', help='cover image (PNG) for the launcher')
    ap.add_argument('--mus', help='music data from mus.py')
    ap.add_argument('--pcm', help='sample data from pcm.py')
    a = ap.parse_args()

    if a.rom:
        rom = open(a.rom, 'rb').read()
        if len(rom) > 128 * 16384:
            sys.exit('cartpack: ROM larger than 2 MB')
    else:
        code = open(a.lua, 'rb').read()
        if len(code) > 65536:
            sys.exit('cartpack: Lua source larger than the 64 KB CODE chunk')

    flags = (1 if a.network else 0) | (2 if a.autoboot else 0)
    cart_id = a.id if a.id is not None else zlib.crc32(a.title.encode())
    head = bytearray(128)
    head[0:4] = b'RCRT'
    head[4] = 1                                     # format version
    head[5] = 0 if a.rom else 1                     # personality: 6502 or Lua
    struct.pack_into('<H', head, 6, flags)
    head[8:8 + 32] = a.title.encode()[:31].ljust(32, b'\0')
    head[40:40 + 32] = a.author.encode()[:31].ljust(32, b'\0')
    struct.pack_into('<I', head, 72, cart_id & 0xFFFFFFFF)

    out = bytearray(chunk('HEAD', bytes(head)))
    out += chunk('ROM ', rom) if a.rom else chunk('CODE', code)
    if a.label:
        out += chunk('LABL', make_label(a.label))
    for tag, path, limit in (('MUS ', a.mus, 16384), ('PCM ', a.pcm, 65536)):
        if path:
            data = open(path, 'rb').read()
            if len(data) > limit:
                sys.exit(f'cartpack: {path} is larger than {limit} bytes')
            out += chunk(tag, data)

    if a.ram:
        recs = bytearray()
        for spec in a.ram:
            where, path = spec.split('=', 1)
            addr, _, bank = where.partition(':')
            data = open(path, 'rb').read()
            for off in range(0, len(data), 0xFFFF):
                part = data[off:off + 0xFFFF]
                recs += struct.pack('<HBH', (num(addr) + off) & 0xFFFF, num(bank) if bank else 0, len(part)) + part
        out += chunk('RAM ', bytes(recs))

    if a.vram:
        recs = bytearray()
        for spec in a.vram:
            addr, path = spec.split('=', 1)
            data = open(path, 'rb').read()
            recs += struct.pack('<II', num(addr), len(data)) + data
        out += chunk('VRAM', bytes(recs))

    assets = list(a.asset)
    if a.assets_file:
        base = os.path.dirname(a.assets_file)
        for line in open(a.assets_file):
            line = line.split('#', 1)[0].strip()
            if line:
                name, path = line.split('=', 1)
                assets.append(f'{name.strip()}={os.path.join(base, path.strip())}')
    if assets:
        entries, blobs = [], []
        for spec in assets:
            name, path = spec.split('=', 1)
            if len(name) > 15:
                sys.exit(f'cartpack: asset name too long (15 max): {name}')
            entries.append(name)
            blobs.append(open(path, 'rb').read())
        adir = bytearray()
        adat_start = len(out) + 8 + 32 * len(entries) + 8    # file offset of ADAT data
        data = bytearray()
        for name, blob in zip(entries, blobs):
            pad = (-(adat_start + len(data))) % 512         # each asset on a 512 B boundary
            data += b'\0' * pad
            e = bytearray(32)
            e[0:16] = name.encode().ljust(16, b'\0')
            struct.pack_into('<II', e, 20, len(data), len(blob))
            adir += e
            data += blob
        out += chunk('ADIR', bytes(adir))
        out += chunk('ADAT', bytes(data))

    open(a.output, 'wb').write(out)


if __name__ == '__main__':
    main()
