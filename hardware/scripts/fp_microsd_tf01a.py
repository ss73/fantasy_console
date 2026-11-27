#!/usr/bin/env python3
"""Generic push-push microSD socket with card detect, TF-01A type (LCSC C91145).

Pad geometry from the EasyEDA/LCSC library footprint for C91145 (fetched with easyeda2kicad). Pins 1-8 are the
card contacts in standard microSD order, 9 is the card-detect switch, the four shell tabs are SH. The card enters
from +y; the socket's front face is at y = 9.58."""
import os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump, model

NAME = 'microSD_PushPush_TF-01A'
NS = uuid.UUID('a4f1c0de-77b2-4e0a-9c35-1b2d3e4f5a61')
n = [0]
def uid():
    n[0] += 1
    return str(uuid.uuid5(NS, f'{NAME}/{n[0]}'))

X0, X1, Y0, Y1 = -7.37, 7.37, -4.93, 9.58       # body
CONTACTS = [(str(i + 1), 2.24 - 1.10 * i) for i in range(9)]   # 1..8 contacts, 9 card detect

def stroke(w): return [S('stroke'), [S('width'), w], [S('type'), S('solid')]]
def line(a, b, layer, w):
    return [S('fp_line'), [S('start'), *a], [S('end'), *b], stroke(w), [S('layer'), layer], [S('uuid'), uid()]]
def rect(x0, y0, x1, y1, layer, w):
    return [S('fp_rect'), [S('start'), x0, y0], [S('end'), x1, y1], stroke(w), [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), uid()]]
def text(kind, value, at, layer, hide=False):
    p = [S('property'), kind, value, [S('at'), *at, 0], [S('layer'), layer]]
    if hide: p.append([S('hide'), S('yes')])
    return p + [[S('uuid'), uid()], [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]]
def note(s, at, layer):
    return [S('fp_text'), S('user'), s, [S('at'), *at, 0], [S('layer'), layer], [S('uuid'), uid()],
            [S('effects'), [S('font'), [S('size'), 0.8, 0.8], [S('thickness'), 0.12]]]]
def smd(num, x, y, w, h):
    return [S('pad'), num, S('smd'), S('rect'), [S('at'), x, y], [S('size'), w, h],
            [S('layers'), 'F.Cu', 'F.Paste', 'F.Mask'], [S('uuid'), uid()]]

fp = [S('footprint'), NAME, [S('version'), 20260206], [S('generator'), 'pcbnew'], [S('generator_version'), '10.0'],
      [S('layer'), 'F.Cu'],
      [S('descr'), 'Generic push-push microSD (TF) socket with card detect, TF-01A type (Hroparts TF-01A, LCSC C91145); '
                   'pads from the LCSC/EasyEDA footprint'],
      [S('tags'), 'microSD TF card socket push-push detect'],
      text('Reference', 'REF**', (0, Y0 - 1.6), 'F.SilkS'),
      text('Value', NAME, (0, 3), 'F.Fab'),
      text('Datasheet', 'https://www.lcsc.com/product-detail/C91145.html', (0, 0), 'F.Fab', True),
      text('Description', 'microSD push-push socket, TF-01A type', (0, 0), 'F.Fab', True),
      [S('attr'), S('smd')]]
fp.append(rect(X0, Y0, X1, Y1, 'F.Fab', 0.1))
fp += [line((X0, -3.4), (X0, 4.1), 'F.SilkS', 0.12), line((X1, -3.3), (X1, 4.1), 'F.SilkS', 0.12),
       line((X0, 6.6), (X0, Y1), 'F.SilkS', 0.12), line((X1, 6.6), (X1, Y1), 'F.SilkS', 0.12)]
fp.append(line((X0 - 1, Y1), (X1 + 1, Y1), 'Dwgs.User', 0.1))
fp.append(note('card in / PCB edge', (0, Y1 + 1.0), 'Dwgs.User'))
fp.append(note('${REFERENCE}', (0, 1), 'F.Fab'))
fp.append(rect(X0 - 1.25, -6.25, X1 + 1.25, Y1 + 0.3, 'F.CrtYd', 0.05))   # around the pads and the body
for num, x in CONTACTS:
    fp.append(smd(num, x, -5.28, 0.6, 1.3))
fp += [smd('SH', -7.76, -4.43, 1.2, 1.4), smd('SH', 6.92, -4.43, 1.2, 1.4),
       smd('SH', -7.76, 5.28, 1.2, 2.0), smd('SH', 7.76, 5.28, 1.2, 2.0)]
for x in (-4.95, 3.05):     # locating pegs
    fp.append([S('pad'), '', S('np_thru_hole'), S('circle'), [S('at'), x, 5.57], [S('size'), 1.0, 1.0],
               [S('drill'), 1.0], [S('layers'), '*.Cu', '*.Mask'], [S('uuid'), uid()]])
fp.append([S('embedded_fonts'), S('no')])
# 3D model from the LCSC/EasyEDA library (C91145), gzipped STEP kept in the project. Its origin is not the
# footprint's: the contact legs sit at model y = +10.4 (3D y points up), the pads at footprint y = -5.28, so the
# model moves 5.1 mm toward the card slot; its front face then lands at y = 9.52, on the board edge line.
fp.append(model('${KIPRJMOD}/console.3dshapes/microSD_PushPush_TF-01A.stpz', (0, -5.1, 0)))
out = sys.argv[1]
open(os.path.join(out, NAME + '.kicad_mod'), 'w').write(dump(fp) + '\n')
print('wrote', NAME)
