#!/usr/bin/env python3
r"""keepsheet: builds Ramparts' graphics from Kenney's Tower Defense pack.

  keepsheet.py KENNEY_DIR [--out demos/ramparts] [--preview PNG]

KENNEY_DIR holds the unpacked pack in a folder named tower-defense
(https://kenney.nl/assets/tower-defense, CC0 by Kenney, www.kenney.nl).

Writes OUT.pal and OUT.gfx and rewrites the ATLAS block in OUT.lua, the same
way tools/townsheet.py does for Borough (whose helpers it borrows): the
pack's 132-pixel tiles are scaled to the console's 32x16 diamond, the towers
are stacked from the pack's pieces at full size first, everything is mapped
onto one palette, and the enemies, shots and cursor are drawn by hand here.

Needs Pillow (pip install pillow)."""
import argparse, os, re, struct, sys
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from townsheet import load, scaled, crop_tile, trim, pack, index_image, rgb565, BLD

ART = 200                       # palette entries for the art (1..ART)
SHEET_W = 256
ROOM = 0x1FA00 - 0x12C00        # VRAM between the 8 bpp screen and the palette

UI = [
    ('BLACK', (0, 0, 0)), ('WHITE', (255, 255, 255)), ('INK', (24, 28, 40)),
    ('PANEL', (44, 52, 72)), ('EDGE', (104, 120, 156)), ('GREY', (150, 160, 180)),
    ('DIM', (96, 104, 124)), ('YELLOW', (255, 214, 80)), ('RED', (232, 72, 64)),
    ('GREEN', (110, 210, 90)), ('ORANGE', (250, 150, 50)), ('GOLD', (255, 200, 60)),
    ('SKY', (58, 112, 170)), ('SKY2', (44, 88, 140)), ('CURSOR', (255, 255, 255)),
    ('HP', (90, 220, 90)), ('HPLOW', (60, 30, 30)), ('FROST', (150, 210, 255)),
    # the enemies
    ('SLIME', (110, 200, 80)), ('SLIME2', (50, 130, 60)), ('SKIN', (160, 190, 80)),
    ('CLOTH', (140, 90, 50)), ('STEEL', (190, 198, 210)), ('STEEL2', (110, 118, 138)),
    ('BAT', (150, 90, 190)), ('BAT2', (90, 50, 120)), ('OGRE', (200, 120, 90)),
    ('OGRE2', (140, 70, 60)), ('EYE', (255, 240, 120)),
]
UI_BASE = 256 - len(UI)
assert UI_BASE > ART

# path tiles by the sides that are open (N 1, E 2, S 4, W 8; N is the
# upper-left edge, E upper-right, S lower-right, W lower-left)
PATHS = {10: 29, 5: 32, 12: 38, 6: 2, 9: 3, 3: 7, 14: 6, 13: 10, 11: 14, 7: 11, 15: 30}
SCENERY = ['trees_1', 'trees_4', 'trees_10', 'trees_7', 'rocks_1', 'rocks_5', 'crystals_1', 'crystals_3']
# towers: (name, colour set, body piece, top piece); one to three storeys
TOWERS = [('archer', 'grey', 22, 29), ('cannon', 'brown', 11, 36), ('frost', 'red', 21, 23)]
KEEP = ('keep', 'grey', 22, 35)


def tile_pic(path):
    """A ground or scenery tile: the pack's tiles share their bottom corner."""
    src = load(path)
    src = src.crop((0, 0, 132, src.height))
    canvas = Image.new('RGBA', (132, src.height + 40), (0, 0, 0, 0))
    canvas.alpha_composite(src, (0, 40))
    ty = 40 + src.height - 99           # where a 99-high tile's top corner would be
    return canvas, ty


def tower(base, colour, body, top, storeys):
    T = os.path.join(base, f'Towers ({colour})', 'tower_%02d.png')
    ty = 300
    canvas = Image.new('RGBA', (132, ty + 140), (0, 0, 0, 0))
    b = load(T % body)
    w, h = b.size
    fc = ty + 33                        # the centre of the face it stands on
    for _ in range(storeys):
        canvas.alpha_composite(b, (int(round(66 - w / 2)), int(round(fc + w / 4 - h))))
        fc -= h - w / 2
    t = load(T % top)
    w2, h2 = t.size
    canvas.alpha_composite(t, (int(round(66 - w2 / 2)), int(round(fc + w2 / 4 - h2))))
    return canvas, ty


def pictures(base):
    out = []                            # (name, image, ox, oy)
    L = os.path.join(base, 'Landscape', 'landscape_%02d.png')
    D = os.path.join(base, 'Details', '%s.png')
    items = [('grass', L % 13)] + [(f'path{m}', L % n) for m, n in sorted(PATHS.items())]
    for name, path in items:
        canvas, ty = tile_pic(path)
        im, oy = crop_tile(canvas, ty)
        out.append((name, im, 0, oy))
    for name in SCENERY:
        canvas, ty = tile_pic(D % name)
        im, oy = crop_tile(canvas, ty)
        im, ox, oy = trim(im, oy)
        out.append((name, im, ox, oy))
    for name, colour, body, top in TOWERS:
        for lv in range(1, 4):
            canvas, ty = tower(base, colour, body, top, lv)
            im, oy = crop_tile(canvas, ty)
            im, ox, oy = trim(im, oy)
            out.append((f'{name}{lv}', im, ox, oy))
    canvas, ty = tower(base, *KEEP[1:], 2)
    im, oy = crop_tile(canvas, ty)
    im, ox, oy = trim(im, oy)
    out.append((KEEP[0], im, ox, oy))
    return out


# hand-drawn sprites: each a list of rows; letters map to UI colours
KEYS = {'k': 'INK', 'w': 'WHITE', 'g': 'SLIME', 'G': 'SLIME2', 's': 'SKIN', 'b': 'CLOTH',
        'a': 'STEEL', 'A': 'STEEL2', 'p': 'BAT', 'P': 'BAT2', 'o': 'OGRE', 'O': 'OGRE2',
        'e': 'EYE', 'y': 'YELLOW', 'r': 'RED', 'n': 'ORANGE', 'f': 'FROST', 'd': 'DIM'}
ENEMIES = {
    'slime': [["....kkkk....",
               "..kkggggkk..",
               ".kggwwgggGk.",
               ".kgwggggggk.",
               "kggkggggkggk",
               "kgggggggggGk",
               "kGggggggggGk",
               ".kkkkkkkkkk."],
              ["............",
               "....kkkk....",
               "..kkggwwkk..",
               ".kggwggggGk.",
               "kggkgggggkGk",
               "kgggggggggGk",
               "kGGggggggGGGk",
               "kkkkkkkkkkkkk"]],
    'goblin': [["...kkk....",
                "k.kssskk..",
                "kkskseskk.",
                ".kssssk...",
                "..kbbbk...",
                ".ksbbbsk..",
                "..kbbbk...",
                "..kb.kb...",
                ".kk...kk.."],
               ["...kkk....",
                "k.kssskk..",
                "kkskseskk.",
                ".kssssk...",
                "..kbbbk...",
                ".ksbbbsk..",
                "..kbbbk...",
                "...kbkb...",
                "...kkkk..."]],
    'knight': [["....kkkk....",
                "...kaaaak...",
                "...kakkAk...",
                "...kaaaAk...",
                "..kkAAAAkk..",
                ".kaaAaaAaak.",
                ".kakaaaaAkAk",
                "..kaaaaaAk..",
                "..kAaaaaAk..",
                "...kA.kAk...",
                "...kk..kk..."],
               ["....kkkk....",
                "...kaaaak...",
                "...kakkAk...",
                "...kaaaAk...",
                "..kkAAAAkk..",
                ".kaaAaaAaak.",
                ".kakaaaaAkAk",
                "..kaaaaaAk..",
                "..kAaaaaAk..",
                "...kAkkAk...",
                "....kkkk...."]],
    'bat': [["k..........k",
             "kpk......kpk",
             "kppkk..kkppk",
             ".kpppkkpppk.",
             "..kpPeePpk..",
             "...kPPPPk...",
             "....kkkk...."],
            ["............",
             "............",
             "....kkkk....",
             "..kkpeepkk..",
             ".kppPPPPppk.",
             "kpPk.kk.kPpk",
             "kk........kk"]],
    'ogre': [[".....kkkkk......",
              "....koooook.....",
              "...kokeokeok....",
              "...koooooook....",
              "...kOkkkkkOk....",
              "..kkOOOOOOOkk...",
              ".koobbbbbbbook..",
              "koookbbbbbkoook.",
              "kook.kbbbbk.kook",
              ".kk..kbbbbk..kk.",
              ".....kOOOOk.....",
              "....kOOkkOOk....",
              "....koOk.koOk...",
              "....kkkk.kkkk..."],
             [".....kkkkk......",
              "....koooook.....",
              "...kokeokeok....",
              "...koooooook....",
              "...kOkkkkkOk....",
              "..kkOOOOOOOkk...",
              ".koobbbbbbbook..",
              "koookbbbbbkoook.",
              "kook.kbbbbk.kook",
              ".kk..kbbbbk..kk.",
              ".....kOOOOk.....",
              "....kOOkkOOk....",
              "...koOk..kOok...",
              "...kkkk..kkkk..."]],
}
SHOTS = {
    'arrow': ["........", "........", "...ww...", "..wyyw..", "..wyyw..", "...ww...", "........", "........"],
    'ball': ["........", "........", "...kk...", "..kddk..", "..kdkk..", "...kk...", "........", "........"],
    'bolt': ["........", "...f....", "..fwf...", ".fwwwf..", "..fwf...", "...f....", "........", "........"],
    'dot': ["........", "........", "........", "...ww...", "........", "........", "........", "........"],
}
BOOM = [["................",
         "................",
         "......y.........",
         "...y..yn..y.....",
         "....nnyynn......",
         "...nyyyyyynr....",
         "..ynyywwyyynr...",
         "...nyywwwyyn....",
         "..rnyyywyynny...",
         "...rnnyyynnr....",
         "....rrnnnrr.....",
         ".....r..r.......",
         "................",
         "................",
         "................",
         "................"],
        ["................",
         "....r.....r.....",
         "..r...n.n....r..",
         "....nn....nn....",
         "...n........n...",
         "..n...d..d...n..",
         ".r..d......d..r.",
         "..n...d..d...n..",
         ".....d....d.....",
         "..n..........n..",
         "...nn..d...nn...",
         "..r..nn..nn..r..",
         "................",
         ".....r....r.....",
         "................",
         "................"]]


def grid(rows, w, h, ui, bottom=True):
    """Rows of letters into a w x h block of colour indices, centred, feet at the bottom."""
    out = [[0] * w for _ in range(h)]
    top = h - len(rows) if bottom else (h - len(rows)) // 2
    x0 = (w - max(len(r) for r in rows)) // 2
    for y, r in enumerate(rows):
        for x, ch in enumerate(r):
            if ch != '.':
                out[top + y][x0 + x] = ui[KEYS[ch]]
    return out


def sprites():
    ui = {n: UI_BASE + i for i, (n, _) in enumerate(UI)}
    spr = []
    rows = []
    for y in range(16):
        row = [0] * 32
        for x in range(32):
            d = abs(x - 15.5) / 16 + abs(y - 7.5) / 8
            if 0.62 <= d <= 1.0:
                row[x] = ui['INK'] if d > 0.9 or d < 0.7 else ui['CURSOR']
        rows.append(row)
    spr.append(('cursor', rows))
    for name, frames in ENEMIES.items():
        for n, f in enumerate(frames):
            spr.append((f'{name}{n + 1}', grid(f, 16, 16, ui)))
    for name, f in SHOTS.items():
        spr.append((name, grid(f, 8, 8, ui, bottom=False)))
    for n, f in enumerate(BOOM):
        spr.append((f'boom{n + 1}', grid(f, 16, 16, ui, bottom=False)))
    return spr


def build_palette(pics):
    total = []
    for _, im, _, _ in pics:
        rgb = im.convert('RGB').tobytes()
        a = im.getchannel('A').tobytes()
        total.extend(rgb[i * 3:i * 3 + 3] for i in range(len(a)) if a[i] >= 128)
    strip = Image.frombytes('RGB', (len(total), 1), b''.join(total))
    q = strip.quantize(colors=ART, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = q.getpalette()[:ART * 3]
    return [tuple(pal[i * 3:i * 3 + 3]) for i in range(ART)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('kenney')
    ap.add_argument('--out', default=os.path.join(os.path.dirname(__file__), '..', 'demos', 'ramparts'))
    ap.add_argument('--preview', help='also write the sheet as a PNG')
    a = ap.parse_args()
    base = os.path.join(a.kenney, 'tower-defense', 'PNG')
    if not os.path.isdir(base):
        sys.exit(f'keepsheet: {base} not found')

    pics = pictures(base)
    art = build_palette(pics)
    pos, height = pack(pics)
    sheet = bytearray(SHEET_W * height)
    for (name, im, ox, oy), (px, py) in zip(pics, pos):
        idx = index_image(im, art)
        for y in range(im.height):
            sheet[(py + y) * SHEET_W + px:(py + y) * SHEET_W + px + im.width] = bytes(idx[y * im.width:(y + 1) * im.width])
    sheet += bytes((-len(sheet)) % 32)
    spr_at = {}
    for name, rows in sprites():
        spr_at[name] = len(sheet)
        for row in rows:
            sheet += bytes(row)
    font = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'rom', 'font.bin'), 'rb').read()
    spr_at['font'] = len(sheet)
    sheet += font[32 * 8:128 * 8]
    if len(sheet) > ROOM:
        sys.exit(f'keepsheet: the graphics take {len(sheet)} bytes, VRAM has room for {ROOM}')
    palette = [(0, 0, 0)] + art + [(0, 0, 0)] * (UI_BASE - 1 - len(art)) + [c for _, c in UI]
    assert len(palette) == 256
    open(a.out + '.pal', 'wb').write(b''.join(struct.pack('<H', rgb565(c)) for c in palette))
    open(a.out + '.gfx', 'wb').write(bytes(sheet))

    lines = ['-- ATLAS BEGIN (written by tools/keepsheet.py)',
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
            sys.exit(f'keepsheet: no ATLAS block in {lua}')
        open(lua, 'w').write(new)
    else:
        print(block)

    if a.preview:
        p = Image.new('P', (SHEET_W, len(sheet) // SHEET_W + 1))
        p.putdata(sheet + bytes(p.width * p.height - len(sheet)))
        flat = []
        for c in palette:
            flat.extend(c)
        p.putpalette(flat)
        p.save(a.preview)
    print(f'keepsheet: {len(pics)} pictures, sheet {SHEET_W}x{height}, {len(sheet)} bytes with sprites',
          file=sys.stderr)


if __name__ == '__main__':
    main()
