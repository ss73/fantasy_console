#!/usr/bin/env python3
"""Pico 2 with a Pico DVI Sock, plugged into two 1x15 sockets (pins 1-15 and 26-40)."""
import copy, os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump, parse, find, first, model, KICAD

NAME = 'RaspberryPi_Pico_DVI_Sock_Socketed'
NS = uuid.UUID('9d3f0e2a-5b1c-4f7e-8a61-3c2b1d0e9f44')
n = [0]
def uid():
    n[0] += 1
    return str(uuid.uuid5(NS, f'{NAME}/{n[0]}'))

src = parse(open(f'{KICAD}/footprints/Module.pretty/RaspberryPi_Pico_Common_THT.kicad_mod').read())
KEEP = {str(i) for i in list(range(1, 16)) + list(range(26, 41))}

# Pico outline (fab): x -1.61..19.39, y -1.37..49.63; pin 1 at the origin, pin 20 at y 48.26.
# Sock (Wren6991/Pico-DVI-Sock, CC0): 22.5 mm wide, reaching 12.25 mm under the Pico's GP12-19 end
# and 13 mm beyond it, where the HDMI socket's face is.
PX0, PX1, PY0, PY1 = -1.61, 19.39, -1.37, 49.63
SX0, SX1 = (PX0 + PX1) / 2 - 11.25, (PX0 + PX1) / 2 + 11.25
SY0, SY1 = PY1 - 12.25, PY1 + 13.0

fp = [S('footprint'), NAME, [S('version'), 20260206], [S('generator'), 'pcbnew'], [S('generator_version'), '10.0'],
      [S('layer'), 'F.Cu'],
      [S('descr'), 'Raspberry Pi Pico 2 with a Pico DVI Sock (https://github.com/Wren6991/Pico-DVI-Sock) on its '
                   'GP12-19 end, plugged into 1x15 sockets on pins 1-15 and 26-40; the HDMI socket faces away from pin 1'],
      [S('tags'), 'Raspberry Pi Pico RP2350 DVI HDMI Sock socketed']]
def stroke(w): return [S('stroke'), [S('width'), w], [S('type'), S('solid')]]
def rect(x0, y0, x1, y1, layer, w):
    return [S('fp_rect'), [S('start'), x0, y0], [S('end'), x1, y1], stroke(w), [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), uid()]]
def text(kind, value, at, layer, hide=False):
    p = [S('property'), kind, value, [S('at'), *at, 0], [S('layer'), layer]]
    if hide: p.append([S('hide'), S('yes')])
    return p + [[S('uuid'), uid()], [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]]

fp += [text('Reference', 'REF**', (8.89, -3.2), 'F.SilkS'), text('Value', NAME, (8.89, 24), 'F.Fab'),
       text('Datasheet', 'https://datasheets.raspberrypi.com/pico/pico-2-datasheet.pdf', (0, 0), 'F.Fab', True),
       text('Description', 'Pico 2 + DVI Sock, socketed', (0, 0), 'F.Fab', True),
       [S('attr'), S('through_hole')]]
# outlines: Pico, Sock, and the HDMI socket on the Sock
fp.append(rect(PX0, PY0, PX1, PY1, 'F.Fab', 0.1))
fp.append(rect(SX0, SY0, SX1, SY1, 'F.Fab', 0.1))
# silkscreen and courtyard only around the socket rows and the Sock: low SMD parts may sit under the Pico
for x in (0.0, 17.78):
    fp.append(rect(x - 1.4, -1.4, x + 1.4, 35.56 + 1.4, 'F.SilkS', 0.12))
    fp.append(rect(x - 1.25, -1.25, x + 1.25, 35.56 + 1.25, 'F.CrtYd', 0.05))
fp.append(rect(SX0 - 0.11, SY0 - 0.11, SX1 + 0.11, SY1 + 0.11, 'F.SilkS', 0.12))
fp.append([S('fp_text'), S('user'), 'DVI Sock / HDMI', [S('at'), 8.89, PY1 + 6.5, 0], [S('layer'), 'F.SilkS'], [S('uuid'), uid()],
           [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]])
fp.append([S('fp_text'), S('user'), 'no pins 16-25', [S('at'), 8.89, 20, 0], [S('layer'), 'F.Fab'], [S('uuid'), uid()],
           [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]])
fp.append(rect(SX0 - 0.5, SY0 - 0.5, SX1 + 0.5, SY1 + 0.5, 'F.CrtYd', 0.05))   # nothing under the Sock
for p in find(src, 'pad'):
    if p[1] in KEEP:
        q = copy.deepcopy(p)
        for c in q:
            if isinstance(c, list) and c and c[0] == 'uuid': c[1] = uid()
        fp.append(q)
fp.append(model('${KIPRJMOD}/console.3dshapes/RaspberryPi_Pico_DVI_Sock_Socketed.step'))   # model_picos.py, sockets included
fp.append([S('embedded_fonts'), S('no')])
out = sys.argv[1]
open(os.path.join(out, NAME + '.kicad_mod'), 'w').write(dump(fp) + '\n')
print('pads', sum(1 for p in find(src, 'pad') if p[1] in KEEP))
