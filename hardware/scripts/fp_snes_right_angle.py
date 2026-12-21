#!/usr/bin/env python3
"""SNES controller socket, PCB mount, right angle (face at the board edge).

Pin row as on the vertical socket (raphnet-tech drawing rev. 3): 0, 4, 8, 12, 18.5, 22.5, 26.5 mm.
Seen from the front (face toward the viewer, pins down), the flat end with pins 1-4 is on the left and the
round end with pins 5-7 on the right; in the top view below, with the face toward +y, pin 1 is at x = 0
and the pins run toward +x. DEPTH was checked against photos of the bought socket (about 15.0 mm from the pin
row to the flange face, flange about 2 mm thick, body about 38 mm and flange about 41.5 mm long)."""
import os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump, model

NAME = 'SNES_Controller_Socket_RightAngle'
NS = uuid.UUID('6a1c2e5b-7d0f-4b3a-9e18-2f4c6d8a0b13')
n = [0]
def uid():
    n[0] += 1
    return str(uuid.uuid5(NS, f'{NAME}/{n[0]}'))

PINS = [0, 4, 8, 12, 18.5, 22.5, 26.5]
BODY_L, FLANGE, FLANGE_T = 38.55, 42.44, 2.0  # from the vertical socket's housing
BX0 = -5.76                                   # body's flat end, 5.76 from pin 1
BX1 = BX0 + BODY_L
FX0 = BX0 - (FLANGE - BODY_L) / 2
FX1 = FX0 + FLANGE
DEPTH = 15.0                                  # pin row to the socket face (measured on the bought socket)
BACK = -1.5                                   # housing's back; the real ledge ends about 0.5 mm behind the pins
EDGE = DEPTH                                  # the face sits on the board edge

def stroke(w): return [S('stroke'), [S('width'), w], [S('type'), S('solid')]]
def line(a, b, layer, w):
    return [S('fp_line'), [S('start'), *a], [S('end'), *b], stroke(w), [S('layer'), layer], [S('uuid'), uid()]]
def rect(x0, y0, x1, y1, layer, w):
    return [S('fp_rect'), [S('start'), x0, y0], [S('end'), x1, y1], stroke(w), [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), uid()]]
def text(kind, value, at, layer, hide=False):
    eff = [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]
    p = [S('property'), kind, value, [S('at'), *at, 0], [S('layer'), layer]]
    if hide: p.append([S('hide'), S('yes')])
    return p + [[S('uuid'), uid()], eff]
def note(s, at, layer):
    return [S('fp_text'), S('user'), s, [S('at'), *at, 0], [S('layer'), layer], [S('uuid'), uid()],
            [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]]

fp = [S('footprint'), NAME, [S('version'), 20260206], [S('generator'), 'pcbnew'], [S('generator_version'), '10.0'],
      [S('layer'), 'F.Cu'],
      [S('descr'), 'SNES controller socket, 7 pins, PCB mount, right angle, face on the board edge; pin row from the '
                   'raphnet-tech vertical socket drawing rev. 3, housing depth estimated (check against a real socket)'],
      [S('tags'), 'SNES Super Nintendo controller pad socket connector right angle horizontal'],
      text('Reference', 'REF**', (13.25, BACK - 2.0), 'F.SilkS'),
      text('Value', NAME, (13.25, EDGE / 2 + 2), 'F.Fab'),
      text('Datasheet', 'https://www.raphnet-tech.com/products/snes_controller_connector/', (0, 0), 'F.Fab', True),
      text('Description', 'SNES controller socket, right angle', (0, 0), 'F.Fab', True),
      [S('attr'), S('through_hole')]]
# housing behind the flange, and the flange whose front is the socket face
fp.append(rect(BX0, BACK, BX1, EDGE - FLANGE_T, 'F.Fab', 0.1))
fp.append(rect(FX0, EDGE - FLANGE_T, FX1, EDGE, 'F.Fab', 0.1))
fp.append(rect(BX0 - 0.11, BACK - 0.11, BX1 + 0.11, EDGE - FLANGE_T, 'F.SilkS', 0.12))
fp.append(line((FX0 - 1, EDGE), (FX1 + 1, EDGE), 'Dwgs.User', 0.1))
fp.append(note('PCB edge', (13.25, EDGE + 1.2), 'Dwgs.User'))
fp.append(note('${REFERENCE}', (13.25, EDGE / 2), 'F.Fab'))
fp.append(note('flat end', (2.0, EDGE - 4.5), 'F.Fab'))
fp.append(note('round end', (24.5, EDGE - 4.5), 'F.Fab'))
# pin 1 marker
fp.append(line((-3.2, -1.2), (-3.2, 1.2), 'F.SilkS', 0.12))
c = 0.5
fp.append(rect(FX0 - c, BACK - c, FX1 + c, EDGE + c, 'F.CrtYd', 0.05))
for i, x in enumerate(PINS):
    fp.append([S('pad'), str(i + 1), S('thru_hole'), S('rect') if i == 0 else S('circle'), [S('at'), x, 0],
               [S('size'), 2.5, 2.5], [S('drill'), 1.25], [S('layers'), '*.Cu', '*.Mask'],
               [S('remove_unused_layers'), S('no')], [S('uuid'), uid()]])
fp.append([S('embedded_fonts'), S('no')])
fp.append(model('${KIPRJMOD}/console.3dshapes/SNES_Controller_Socket_RightAngle.wrl'))   # model_snes_socket.py
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
open(os.path.join(out, NAME + '.kicad_mod'), 'w').write(dump(fp) + '\n')
print('wrote', NAME)
