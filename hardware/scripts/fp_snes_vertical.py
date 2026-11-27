#!/usr/bin/env python3
"""SNES controller socket, PCB mount, vertical (raphnet-tech drawing rev. 3)."""
import os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump

NAME = 'SNES_Controller_Socket_Vertical'
NS = uuid.UUID('3b0f5f3a-1d1e-4c8e-8f43-0a5e7c1d2b90')
n = [0]
def uid():
    n[0] += 1
    return str(uuid.uuid5(NS, f'{NAME}/{n[0]}'))

PINS = [0, 4, 8, 12, 18.5, 22.5, 26.5]       # pin x positions, single row
BODY_L, BODY_W = 38.55, 12.30                 # body, pin 1 is 5.76 from its left end
FLANGE = 42.44                                # flange around the top
X0 = -5.76 - (FLANGE - BODY_L) / 2            # left edge of the flange
X1 = X0 + FLANGE                              # right edge (round end)
R = BODY_W / 2                                # 6.15, the round end's radius
LIP = 1.39                                    # front lip below the outline in the top view

def stroke(w): return [S('stroke'), [S('width'), w], [S('type'), S('solid')]]
def line(a, b, layer, w):
    return [S('fp_line'), [S('start'), *a], [S('end'), *b], stroke(w), [S('layer'), layer], [S('uuid'), uid()]]
def arc(a, m, b, layer, w):
    return [S('fp_arc'), [S('start'), *a], [S('mid'), *m], [S('end'), *b], stroke(w), [S('layer'), layer], [S('uuid'), uid()]]
def outline(off, layer, w):
    r = R + off
    xl, xc = X0 - off, X1 - R
    return [line((xl, -r), (xc, -r), layer, w), arc((xc, -r), (xc + r, 0), (xc, r), layer, w),
            line((xc, r), (xl, r), layer, w), line((xl, r), (xl, -r), layer, w)]
def text(kind, value, at, layer, hide=False):
    eff = [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]
    p = [S('property'), kind, value, [S('at'), *at, 0], [S('layer'), layer]]
    if hide: p.append([S('hide'), S('yes')])
    return p + [[S('uuid'), uid()], eff]

fp = [S('footprint'), NAME, [S('version'), 20260206], [S('generator'), 'pcbnew'], [S('generator_version'), '10.0'],
      [S('layer'), 'F.Cu'],
      [S('descr'), 'SNES controller socket, 7 pins, PCB mount, vertical; dimensions from the raphnet-tech drawing rev. 3 '
                   '(https://www.raphnet-tech.com/products/snes_controller_connector/snes_connector_drawing.png)'],
      [S('tags'), 'SNES Super Nintendo controller pad socket connector'],
      text('Reference', 'REF**', (13.25, -R - LIP - 1.6), 'F.SilkS'),
      text('Value', NAME, (13.25, R + LIP + 1.6), 'F.Fab'),
      text('Datasheet', 'https://www.raphnet-tech.com/products/snes_controller_connector/', (0, 0), 'F.Fab', True),
      text('Description', 'SNES controller socket, vertical', (0, 0), 'F.Fab', True),
      [S('attr'), S('through_hole')]]
fp += outline(0, 'F.Fab', 0.1)
fp += outline(0.11, 'F.SilkS', 0.12)
# front lip (seen below the outline in the drawing's top view)
fp.append(line((X0 + 1.75, R + LIP), (X1 - R, R + LIP), 'F.Fab', 0.1))
# pin 1 marker
fp.append(line((-3.2, -1.2), (-3.2, 1.2), 'F.SilkS', 0.12))
fp.append([S('fp_text'), S('user'), '${REFERENCE}', [S('at'), 13.25, 0, 0], [S('layer'), 'F.Fab'], [S('uuid'), uid()],
           [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]])
c = 0.5
fp.append([S('fp_rect'), [S('start'), X0 - c, -R - c], [S('end'), X1 + c, R + LIP + c], stroke(0.05),
           [S('fill'), S('no')], [S('layer'), 'F.CrtYd'], [S('uuid'), uid()]])
for i, x in enumerate(PINS):
    fp.append([S('pad'), str(i + 1), S('thru_hole'), S('rect') if i == 0 else S('circle'), [S('at'), x, 0],
               [S('size'), 2.5, 2.5], [S('drill'), 1.25], [S('layers'), '*.Cu', '*.Mask'],
               [S('remove_unused_layers'), S('no')], [S('uuid'), uid()]])
fp.append([S('embedded_fonts'), S('no')])
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
open(os.path.join(out, NAME + '.kicad_mod'), 'w').write(dump(fp) + '\n')
