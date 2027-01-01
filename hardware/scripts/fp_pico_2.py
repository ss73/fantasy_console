#!/usr/bin/env python3
"""The main Pico 2: all 40 socket pins, for two 1x20 sockets (a bare Pico 2, video through the board's HDMI socket),
or two 1x15 sockets on pins 1-15 and 26-40 (a Pico 2 with a Pico DVI Sock soldered on, video through the Sock's
socket; the board's HDMI socket and its resistors then sit unused under the Sock)."""
import copy, os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump, parse, find, first, model, KICAD

NAME = 'RaspberryPi_Pico_2_Socketed'
NS = uuid.UUID('9d3f0e2a-5b1c-4f7e-8a61-3c2b1d0e9f44')
n = [0]
def uid():
    n[0] += 1
    return str(uuid.uuid5(NS, f'{NAME}/{n[0]}'))

src = parse(open(f'{KICAD}/footprints/Module.pretty/RaspberryPi_Pico_Common_THT.kicad_mod').read())
KEEP = {str(i) for i in range(1, 41)}

# Pico outline (fab): x -1.61..19.39, y -1.37..49.63; pin 1 at the origin, pin 20 at y 48.26.
# Sock (Wren6991/Pico-DVI-Sock, CC0): 22.5 mm wide, reaching 12.25 mm under the Pico's GP12-19 end
# and 13 mm beyond it, where the HDMI socket's face is.
PX0, PX1, PY0, PY1 = -1.61, 19.39, -1.37, 49.63
SX0, SX1 = (PX0 + PX1) / 2 - 11.25, (PX0 + PX1) / 2 + 11.25
SY0, SY1 = PY1 - 12.25, PY1 + 13.0

fp = [S('footprint'), NAME, [S('version'), 20260206], [S('generator'), 'pcbnew'], [S('generator_version'), '10.0'],
      [S('layer'), 'F.Cu'],
      [S('descr'), 'Raspberry Pi Pico 2 in two 1x20 sockets, or with a Pico DVI Sock (https://github.com/Wren6991/Pico-DVI-Sock) '
                   'on its GP12-19 end in two 1x15 sockets (pins 1-15 and 26-40); the Sock\'s outline on the fab layer'],
      [S('tags'), 'Raspberry Pi Pico 2 RP2350 DVI HDMI Sock socketed']]
def stroke(w): return [S('stroke'), [S('width'), w], [S('type'), S('solid')]]
def rect(x0, y0, x1, y1, layer, w):
    return [S('fp_rect'), [S('start'), x0, y0], [S('end'), x1, y1], stroke(w), [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), uid()]]
def text(kind, value, at, layer, hide=False):
    p = [S('property'), kind, value, [S('at'), *at, 0], [S('layer'), layer]]
    if hide: p.append([S('hide'), S('yes')])
    return p + [[S('uuid'), uid()], [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]]

fp += [text('Reference', 'REF**', (8.89, -3.2), 'F.SilkS'), text('Value', NAME, (8.89, 24), 'F.Fab'),
       text('Datasheet', 'https://datasheets.raspberrypi.com/pico/pico-2-datasheet.pdf', (0, 0), 'F.Fab', True),
       text('Description', 'Pico 2, socketed (optionally with a DVI Sock)', (0, 0), 'F.Fab', True),
       [S('attr'), S('through_hole')]]
# outlines: the Pico, and a Sock's outline (fab only: the board's own HDMI socket and parts may sit under a Sock,
# which is 10 mm up)
fp.append(rect(PX0, PY0, PX1, PY1, 'F.Fab', 0.1))
fp.append(rect(SX0, SY0, SX1, SY1, 'F.Fab', 0.1))
# silkscreen and courtyard only around the socket rows: low SMD parts may sit under the Pico
for x in (0.0, 17.78):
    fp.append(rect(x - 1.4, -1.4, x + 1.4, 48.26 + 1.4, 'F.SilkS', 0.12))
    fp.append(rect(x - 1.25, -1.25, x + 1.25, 48.26 + 1.25, 'F.CrtYd', 0.05))
for x, y in ((0.0, 15 * 2.54), (17.78, 15 * 2.54)):     # a tick at pins 16/25: 1x15 sockets end here
    fp.append([S('fp_line'), [S('start'), x - 1.4, y - 1.27], [S('end'), x + 1.4, y - 1.27], stroke(0.12), [S('layer'), 'F.SilkS'], [S('uuid'), uid()]])
fp.append([S('fp_text'), S('user'), 'DVI Sock (optional)', [S('at'), 8.89, PY1 + 6.5, 0], [S('layer'), 'F.Fab'], [S('uuid'), uid()],
           [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]])
fp.append([S('fp_text'), S('user'), 'with a Sock: 1x15 sockets only', [S('at'), 8.89, 30, 0], [S('layer'), 'F.Fab'], [S('uuid'), uid()],
           [S('effects'), [S('font'), [S('size'), 0.8, 0.8], [S('thickness'), 0.12]]]])
for p in find(src, 'pad'):
    if p[1] in KEEP:
        q = copy.deepcopy(p)
        for c in q:
            if isinstance(c, list) and c and c[0] == 'uuid': c[1] = uid()
        fp.append(q)
fp.append(model('${KIPRJMOD}/console.3dshapes/RaspberryPi_Pico_2_Socketed.step'))   # model_picos.py, sockets included
fp.append([S('embedded_fonts'), S('no')])
out = sys.argv[1]
open(os.path.join(out, NAME + '.kicad_mod'), 'w').write(dump(fp) + '\n')
print('pads', sum(1 for p in find(src, 'pad') if p[1] in KEEP))
