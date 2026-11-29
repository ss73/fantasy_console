#!/usr/bin/env python3
r"""townsheet: builds Borough's graphics from three Kenney isometric packs.

  townsheet.py KENNEY_DIR [--out demos/borough]

KENNEY_DIR holds the unpacked packs, each in its own folder:
  isometric-roads            https://kenney.nl/assets/isometric-roads
  isometric-tiles-buildings  https://kenney.nl/assets/isometric-tiles-buildings
  isometric-tiles-city       https://kenney.nl/assets/isometric-tiles-city
All three are CC0 (public domain) by Kenney (www.kenney.nl).

Writes OUT.pal (256 RGB565 entries, loaded to VRAM $1FA00) and OUT.gfx (an
8 bpp sheet 256 pixels wide, then 32-byte aligned sprite graphics), and
rewrites the block between "-- ATLAS BEGIN" and "-- ATLAS END" in OUT.lua
with where each picture sits in the sheet.

The ground tiles are scaled to a 32x16 diamond (the roads pack's tiles are
100 wide, so x0.32). Buildings are stacked from the buildings pack's floors
at full size first and only then scaled (132 wide, so x32/132), so the floors
stay lined up. Every picture is then mapped onto one shared palette: index 0
is transparent, the art gets up to ART colours and the last UI colours are
fixed for the game's text and markers.

Needs Pillow (pip install pillow)."""
import argparse, math, os, re, struct, sys
from PIL import Image

ART = 216                       # palette entries for the art (1..ART)
SHEET_W = 256

# fixed colours for the interface, at the top of the palette
UI = [
    ('BLACK', (0, 0, 0)), ('WHITE', (255, 255, 255)), ('INK', (24, 28, 40)),
    ('PANEL', (44, 52, 72)), ('PANEL2', (64, 76, 104)), ('EDGE', (104, 120, 156)),
    ('GREY', (150, 160, 180)), ('YELLOW', (255, 214, 80)), ('RED', (232, 72, 64)),
    ('GREEN', (110, 210, 90)), ('BLUE', (90, 160, 255)), ('ORANGE', (250, 150, 50)),
    ('ZHOME', (120, 230, 100)), ('ZSHOP', (100, 170, 255)), ('ZWORK', (255, 200, 70)),
    ('CURSOR', (255, 255, 255)), ('SMOKE', (200, 200, 206)), ('SMOKE2', (150, 150, 160)),
    ('SKY', (36, 46, 70)), ('SKY2', (28, 36, 56)), ('DARK', (60, 60, 66)),
    ('CAR1', (220, 60, 50)), ('CAR2', (60, 120, 220)), ('CAR3', (250, 200, 60)),
    ('CAR4', (240, 240, 240)), ('GLASS', (40, 50, 70)), ('MONEY', (150, 240, 120)),
    ('DIM', (96, 104, 124)), ('LOW', (255, 120, 90)),
]
UI_BASE = 256 - len(UI)
assert UI_BASE > ART

NOVA = 32 / 100
BLD = 32 / 132

ROADS = ['road', 'roadNS', 'roadEW', 'roadNE', 'roadNW', 'roadES', 'roadSW',
         'crossroadNES', 'crossroadNEW', 'crossroadNSW', 'crossroadESW', 'crossroad',
         'endN', 'endE', 'endS', 'endW', 'bridgeNS', 'bridgeEW']
WATER = ['water', 'waterN', 'waterE', 'waterS', 'waterW', 'waterNE', 'waterES', 'waterSW',
         'waterNW', 'waterCornerNE', 'waterCornerES', 'waterCornerSW', 'waterCornerNW']
GROUND = ['grass'] + ROADS + WATER
TREES = ['treeTall', 'treeShort', 'coniferTall', 'coniferShort', 'treeAltTall', 'coniferAltTall']

# buildings: (name, ground floor, upper floors, roof) from the buildings pack
BUILDINGS = [
    ('homeA', 14, [38, 43], 65), ('homeB', 30, [45, 49], 69), ('homeC', 29, [39, 44], 62),
    ('shopA', 1, [16, 23], 94), ('shopB', 107, [0, 7], 86), ('workA', 85, [53, 55], 104),
]
STATIONS = [('station', 106, [52], 89)]   # the fire station: one size only
PARKS = [('garden', 59), ('fountain', 43), ('planter', 67)]


def load(path):
    return Image.open(path).convert('RGBA')


def scaled(im, s, box=None, size=None):
    """Area-correct downscale with premultiplied alpha."""
    if box is None:
        box = (0, 0, im.width, im.height)
    if size is None:
        size = (round((box[2] - box[0]) * s), round((box[3] - box[1]) * s))
    return im.convert('RGBa').resize(size, Image.LANCZOS, box=box).convert('RGBA')


def building(dirs, ground, floors, roof):
    B = os.path.join(dirs['bld'], 'buildingTiles_%03d.png')
    top = 200
    canvas = Image.new('RGBA', (140, 127 + top), (0, 0, 0, 0))
    canvas.alpha_composite(load(B % ground), (0, top))
    y = top + 25.75                     # the ground floor body's roof, left corner
    for f in floors:
        canvas.alpha_composite(load(B % f), (16, int(round(y - 59))))
        y -= 34                         # one storey
    r = load(B % roof)
    a = r.getchannel('A')
    col = [yy for yy in range(r.height) if a.getpixel((1, yy)) > 128]
    canvas.alpha_composite(r, (16, int(round(y - col[-1]))))
    return crop_tile(canvas, top + 26)


def crop_tile(canvas, ty):
    """Scale a 132-wide tile picture whose top diamond starts at row ty so that
    corner lands on a whole pixel. Returns (image, offset y of its top left)."""
    bt, bb = canvas.getchannel('A').getbbox()[1::2]
    k = math.ceil((ty - bt) * BLD)
    y0 = ty - k / BLD
    h = math.ceil((bb - y0) * BLD)
    padded = Image.new('RGBA', (canvas.width, canvas.height + 16), (0, 0, 0, 0))
    padded.paste(canvas, (0, 0))
    canvas = padded
    im = scaled(canvas, BLD, box=(0, y0, 132, y0 + h / BLD), size=(32, h))
    return im, -k


def trim(im, oy=0, ox=0):
    bb = im.getchannel('A').point(lambda v: 255 if v >= 128 else 0).getbbox()
    if not bb:
        return im, ox, oy
    return im.crop(bb), ox + bb[0], oy + bb[1]


def pictures(dirs):
    out = []                            # (name, image, ox, oy)
    R = os.path.join(dirs['roads'], '%s.png')
    for n in GROUND:
        # the pack's tiles share their bottom corner: water and bridges are
        # shorter because their surface sits lower
        src = load(R % n)
        tile = Image.new('RGBA', (100, 65), (0, 0, 0, 0))
        tile.alpha_composite(src, (0, 65 - src.height))
        im = scaled(tile, NOVA)
        out.append((n, im, 0, 0))
    for n in TREES:
        im = scaled(load(R % n), NOVA)
        im, ox, oy = trim(im)
        out.append((n, im, -(im.width // 2), -im.height))
    for name, g, fl, roof in BUILDINGS:
        for lv in range(3):
            im, oy = building(dirs, g, fl[:lv], roof)
            im, ox, oy = trim(im, oy)
            out.append((f'{name}{lv + 1}', im, ox, oy))
    for name, g, fl, roof in STATIONS:
        im, oy = building(dirs, g, fl, roof)
        im, ox, oy = trim(im, oy)
        out.append((name, im, ox, oy))
    C = os.path.join(dirs['city'], 'cityTiles_%03d.png')
    for name, n in PARKS:
        c = load(C % n)
        a = c.getchannel('A')
        ty = min(y for y in range(c.height) if a.getpixel((66, y)) > 128)
        # the planter's tree sticks up: find the paving's top corner instead
        if name == 'planter':
            ty = c.height - 101
        canvas = Image.new('RGBA', (140, c.height + 40), (0, 0, 0, 0))
        canvas.alpha_composite(c, (0, 40))
        im, oy = crop_tile(canvas, ty + 40)
        im, ox, oy = trim(im, oy)
        out.append((name, im, ox, oy))
    return out


def sprites():
    """Hand-made sprite graphics in UI colours: (name, w, h, rows of indices)."""
    ui = {n: UI_BASE + i for i, (n, _) in enumerate(UI)}
    spr = []
    # the cursor: a diamond ring on the 32x16 tile, light inside a dark edge
    # so it shows on grass, water and pale paving alike
    rows = []
    for y in range(16):
        row = [0] * 32
        for x in range(32):
            d = abs(x - 15.5) / 16 + abs(y - 7.5) / 8
            if d <= 1.0:
                row[x] = ui['INK'] if d > 0.9 or d < 0.62 else ui['CURSOR'] if d >= 0.7 else 0
                if d < 0.62:
                    row[x] = 0
        rows.append(row)
    spr.append(('cursor', 32, 16, rows))
    # cars: one going along the roads' NW-SE axis; the other axis is a flip
    car = ["........",
           "........",
           "..cc....",
           ".ccggc..",
           "ccgcccc.",
           "dcccgcd.",
           ".dd.dd..",
           "........"]
    for i, body in enumerate(['CAR1', 'CAR2', 'CAR3', 'CAR4']):
        rows = []
        for line in car:
            rows.append([{'.': 0, 'c': ui[body], 'g': ui['GLASS'], 'd': ui['INK']}[ch] for ch in line])
        spr.append((f'car{i + 1}', 8, 8, rows))
    puff = ["........",
            "...ss...",
            "..sSSs..",
            ".sSSSSs.",
            ".sSSSSs.",
            "..sSSs..",
            "...ss...",
            "........"]
    rows = [[{'.': 0, 's': ui['SMOKE2'], 'S': ui['SMOKE']}[ch] for ch in line] for line in puff]
    spr.append(('puff', 8, 8, rows))
    # flames, two frames to flicker between
    flames = [["........",
               "...y....",
               "..yo..y.",
               "..ooy.o.",
               ".yoroyo.",
               ".orrrro.",
               "orrrrrro",
               ".rrrrrr."],
              ["....y...",
               ".y..o...",
               ".o.yo...",
               ".oyoo.y.",
               ".oorroo.",
               "yorrrroy",
               "orrrrrro",
               ".rrrrrr."]]
    for n, fl in enumerate(flames):
        rows = [[{'.': 0, 'y': ui['YELLOW'], 'o': ui['ORANGE'], 'r': ui['RED']}[ch] for ch in line] for line in fl]
        spr.append((f'fire{n + 1}', 8, 8, rows))
    return spr


def pack(pics):
    """Skyline packing into a SHEET_W-wide sheet: each picture, tallest
    first, goes where its top is highest. Returns positions and height."""
    order = sorted(range(len(pics)), key=lambda i: (-pics[i][1].height, -pics[i][1].width))
    sky = [0] * SHEET_W
    pos = [None] * len(pics)
    for i in order:
        w, h = pics[i][1].size
        best = None
        for x in range(0, SHEET_W - w + 1):
            y = max(sky[x:x + w])
            if best is None or y < best[1]:
                best = (x, y)
        x, y = best
        pos[i] = best
        for c in range(x, x + w):
            sky[c] = y + h
    return pos, max(sky)


def build_palette(pics):
    total = sum(im.width * im.height for _, im, _, _ in pics)
    strip = Image.new('RGB', (total, 1))
    x = 0
    for _, im, _, _ in pics:
        rgb = Image.new('RGB', im.size)
        rgb.paste(im.convert('RGB'))
        data = list(zip(*[iter(rgb.tobytes())] * 3))
        alpha = im.getchannel('A').tobytes()
        for p, a in zip(data, alpha):
            if a >= 128:
                strip.putpixel((x, 0), p)
                x += 1
    strip = strip.crop((0, 0, x, 1))
    q = strip.quantize(colors=ART, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = q.getpalette()[:ART * 3]
    return [tuple(pal[i * 3:i * 3 + 3]) for i in range(ART)]


def index_image(im, art):
    """Map an RGBA picture onto the art palette (shifted to start at 1)."""
    pimg = Image.new('P', (1, 1))
    flat = []
    for c in art:
        flat.extend(c)
    flat.extend([0, 0, 0] * (256 - len(art)))
    pimg.putpalette(flat)
    rgb = Image.new('RGB', im.size)
    rgb.paste(im.convert('RGB'))
    q = rgb.quantize(palette=pimg, dither=Image.Dither.NONE)
    idx = q.tobytes()
    alpha = im.getchannel('A').tobytes()
    return [i + 1 if a >= 128 else 0 for i, a in zip(idx, alpha)]


def rgb565(c):
    r, g, b = c
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('kenney')
    ap.add_argument('--out', default=os.path.join(os.path.dirname(__file__), '..', 'demos', 'borough'))
    ap.add_argument('--preview', help='also write the sheet as a PNG')
    a = ap.parse_args()
    dirs = {'roads': os.path.join(a.kenney, 'isometric-roads', 'png'),
            'bld': os.path.join(a.kenney, 'isometric-tiles-buildings', 'PNG'),
            'city': os.path.join(a.kenney, 'isometric-tiles-city', 'PNG')}
    for d in dirs.values():
        if not os.path.isdir(d):
            sys.exit(f'townsheet: {d} not found')

    pics = pictures(dirs)
    art = build_palette(pics)
    pos, height = pack(pics)
    sheet = bytearray(SHEET_W * height)
    for (name, im, ox, oy), (px, py) in zip(pics, pos):
        idx = index_image(im, art)
        for y in range(im.height):
            sheet[(py + y) * SHEET_W + px:(py + y) * SHEET_W + px + im.width] = bytes(idx[y * im.width:(y + 1) * im.width])
    sheet += bytes((-len(sheet)) % 32)
    spr_at = {}
    for name, w, h, rows in sprites():
        spr_at[name] = len(sheet)
        for row in rows:
            sheet += bytes(row)
    # the console font, characters 32-127, 8 bytes each: the game reads it
    # back with vpeek rather than keep it on its small Lua heap
    font = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'rom', 'font.bin'), 'rb').read()
    spr_at['font'] = len(sheet)
    sheet += font[32 * 8:128 * 8]
    room = 0x1FA00 - 0x12C00            # VRAM between the 8 bpp screen and the palette
    if len(sheet) > room:
        sys.exit(f'townsheet: the graphics take {len(sheet)} bytes, VRAM has room for {room}')
    palette = [(0, 0, 0)] + art + [(0, 0, 0)] * (UI_BASE - 1 - len(art)) + [c for _, c in UI]
    assert len(palette) == 256
    open(a.out + '.pal', 'wb').write(b''.join(struct.pack('<H', rgb565(c)) for c in palette))
    open(a.out + '.gfx', 'wb').write(bytes(sheet))

    lines = ['-- ATLAS BEGIN (written by tools/townsheet.py)',
             f'local SHEET_W, SHEET_BYTES = {SHEET_W}, {len(sheet)}',
             '-- name = one integer of 8-bit fields, low to high: sheet x, sheet y, width,',
             '-- height, x and y offset from the tile\'s corner (signed)',
             'local ATLAS = {']
    for (name, im, ox, oy), (px, py) in zip(pics, pos):
        v = px | py << 8 | im.width << 16 | im.height << 24 | (ox & 255) << 32 | (oy & 255) << 40
        lines.append(f'  {name} = 0x{v:012X}, -- {px}, {py}, {im.width}, {im.height}, {ox}, {oy}')
    lines.append('}')
    lines.append('-- sprite graphics and the font: byte offset into the sheet')
    lines.append('local SPRITE = { ' + ', '.join(f'{k} = {v}' for k, v in spr_at.items()) + ' }')
    lines.append('local C = { ' + ', '.join(f'{n} = {UI_BASE + i}' for i, (n, _) in enumerate(UI)) + ' }')
    lines.append('-- ATLAS END')
    block = '\n'.join(lines)
    lua = a.out + '.lua'
    if os.path.exists(lua):
        src = open(lua).read()
        new, n = re.subn(r'-- ATLAS BEGIN.*?-- ATLAS END', lambda m: block, src, flags=re.S)
        if n != 1:
            sys.exit(f'townsheet: no ATLAS block in {lua}')
        open(lua, 'w').write(new)
    else:
        print(block)

    if a.preview:
        p = Image.new('P', (SHEET_W, height))
        p.putdata(sheet[:SHEET_W * height])
        flat = []
        for c in palette:
            flat.extend(c)
        p.putpalette(flat)
        p.save(a.preview)
    print(f'townsheet: {len(pics)} pictures, sheet {SHEET_W}x{height}, {len(sheet)} bytes with sprites',
          file=sys.stderr)


if __name__ == '__main__':
    main()
