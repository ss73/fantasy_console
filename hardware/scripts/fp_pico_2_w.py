#!/usr/bin/env python3
"""Pico 2 W plugged into two 1x20 sockets, plus a 1x3 socket for its SWD debug pads.

Pin 1 at the origin, pin 20 at y = 48.26, pin 40 at x = 17.78 (as Module:RaspberryPi_Pico_Common_THT). The debug
pads (D1 SWCLK, D2 GND, D3 SWDIO) and the antenna keep-out come from Module:RaspberryPi_Pico_W_SMD, moved from its
centred origin by (+8.89, +24.13). The antenna is at the pin 20/21 end."""
import copy, os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump, parse, find, first, KICAD

NAME = 'RaspberryPi_Pico_2_W_Socketed'
NS = uuid.UUID('5c0e7a21-3b8d-4f62-a1e9-0d7c4b2a9f13')
n = [0]
def uid():
    n[0] += 1
    return str(uuid.uuid5(NS, f'{NAME}/{n[0]}'))

src = parse(open(f'{KICAD}/footprints/Module.pretty/RaspberryPi_Pico_Common_THT.kicad_mod').read())
PX0, PX1, PY0, PY1 = -1.61, 19.39, -1.37, 49.63       # board outline
DX, DY = 8.89, 24.13                                    # SMD footprint origin -> pin 1 origin
DEBUG = [('D1', 0.5841 + DX), ('D2', 3.1241 + DX), ('D3', 5.6641 + DX)]
DBG_Y = 5.7 + DY
ANT = [(-2.4, 24.99), (-7.1, 21.34), (-7.1, 17), (7.1, 17), (7.1, 21.34), (2.4, 24.99)]
ANT = [(round(x + DX, 2), round(y + DY, 2)) for x, y in ANT]

def stroke(w): return [S('stroke'), [S('width'), w], [S('type'), S('solid')]]
def rect(x0, y0, x1, y1, layer, w):
    return [S('fp_rect'), [S('start'), x0, y0], [S('end'), x1, y1], stroke(w), [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), uid()]]
def poly(pts, layer, w):
    return [S('fp_poly'), [S('pts'), *[[S('xy'), x, y] for x, y in pts]], stroke(w), [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), uid()]]
def text(kind, value, at, layer, hide=False):
    p = [S('property'), kind, value, [S('at'), *at, 0], [S('layer'), layer]]
    if hide: p.append([S('hide'), S('yes')])
    return p + [[S('uuid'), uid()], [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]]
def note(s, at, layer, size=1):
    return [S('fp_text'), S('user'), s, [S('at'), *at, 0], [S('layer'), layer], [S('uuid'), uid()],
            [S('effects'), [S('font'), [S('size'), size, size], [S('thickness'), 0.15 * size]]]]

fp = [S('footprint'), NAME, [S('version'), 20260206], [S('generator'), 'pcbnew'], [S('generator_version'), '10.0'],
      [S('layer'), 'F.Cu'],
      [S('descr'), 'Raspberry Pi Pico 2 W in two 1x20 sockets plus a 1x3 socket for a header soldered into its debug '
                   'pads (SWCLK, GND, SWDIO); antenna at the pin 20/21 end, keep copper away from it'],
      [S('tags'), 'Raspberry Pi Pico 2 W RP2350 CYW43439 socketed SWD'],
      text('Reference', 'REF**', (8.89, -3.2), 'F.SilkS'), text('Value', NAME, (8.89, 20), 'F.Fab'),
      text('Datasheet', 'https://datasheets.raspberrypi.com/picow/pico-2-w-datasheet.pdf', (0, 0), 'F.Fab', True),
      text('Description', 'Pico 2 W, socketed', (0, 0), 'F.Fab', True),
      [S('attr'), S('through_hole')]]
fp.append(rect(PX0, PY0, PX1, PY1, 'F.Fab', 0.1))
fp.append(poly(ANT, 'F.Fab', 0.1))
fp.append(note('antenna', (8.89, 45.5), 'F.Fab'))
fp.append(note('USB', (8.89, 0.5), 'F.Fab'))
# silkscreen and courtyard: socket rows, debug socket and the antenna area; low SMD parts may sit elsewhere underneath
for x in (0.0, 17.78):
    fp.append(rect(x - 1.4, -1.4, x + 1.4, 48.26 + 1.4, 'F.SilkS', 0.12))
    fp.append(rect(x - 1.25, -1.25, x + 1.25, 48.26 + 1.25, 'F.CrtYd', 0.05))
dx0, dx1 = DEBUG[0][1] - 1.4, DEBUG[-1][1] + 1.4
fp.append(rect(dx0, DBG_Y - 1.4, dx1, DBG_Y + 1.4, 'F.SilkS', 0.12))
fp.append(rect(dx0 + 0.15, DBG_Y - 1.25, dx1 - 0.15, DBG_Y + 1.25, 'F.CrtYd', 0.05))
fp.append(note('SWD', (DEBUG[1][1], DBG_Y + 2.4), 'F.SilkS', 0.8))
fp.append(rect(ANT[1][0], ANT[2][1], ANT[4][0], PY1 + 0.3, 'F.CrtYd', 0.05))
fp.append([S('fp_line'), [S('start'), PX0 - 1, PY1], [S('end'), PX1 + 1, PY1], stroke(0.1), [S('layer'), 'Dwgs.User'], [S('uuid'), uid()]])
fp.append(note('antenna end / PCB edge', (8.89, PY1 + 1.2), 'Dwgs.User', 0.8))
for p in find(src, 'pad'):
    if p[1].isdigit() and 1 <= int(p[1]) <= 40:
        q = copy.deepcopy(p)
        for c in q:
            if isinstance(c, list) and c and c[0] == 'uuid': c[1] = uid()
        fp.append(q)
for num, x in DEBUG:
    fp.append([S('pad'), num, S('thru_hole'), S('rect') if num == 'D1' else S('oval'), [S('at'), x, DBG_Y],
               [S('size'), 1.7, 1.7], [S('drill'), 1.0], [S('layers'), '*.Cu', '*.Mask'],
               [S('remove_unused_layers'), S('no')], [S('uuid'), uid()]])
fp.append([S('embedded_fonts'), S('no')])
out = sys.argv[1]
open(os.path.join(out, NAME + '.kicad_mod'), 'w').write(dump(fp) + '\n')
print('wrote', NAME, 'debug pads at y', round(DBG_Y, 2), [round(x, 2) for _, x in DEBUG])
