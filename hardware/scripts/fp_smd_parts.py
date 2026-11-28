#!/usr/bin/env python3
"""The board's surface-mount connectors and button, so the assembler can place them without through-hole soldering:

- SW_TS-1187A: 5.1 x 5.1 mm tactile switch (XKB TS-1187A-B-A-B, LCSC C318884, a JLC basic part). Pads 1/2 and 3/4
  are joined inside the switch (contacts A-B and C-D), so they are named 1, 1, 2, 2 for KiCad's SW_Push symbol.
- USB_C_Receptacle_TYPE-C-6P: power-only USB-C socket, top mount (TYPE-C 6P, LCSC C456012). Six SMD pads with the
  usual USB-C pin names; the four shell tabs are plated slots, named SH. The mouth faces +y; the board edge line is
  at y = 4.63.
- Jack_3.5mm_PJ-313D_Horizontal: SMD 3.5 mm TRS jack (PJ-313D, LCSC C668608). Each contact has a pad on both sides:
  S (sleeve), T and R, matching KiCad's AudioJack3 symbol. Two locating pegs go into unplated holes (1.4 mm per the
  datasheet). The mouth faces -y; the body face, at y = -5.16, is the board edge line.

Pads from the LCSC/EasyEDA footprints, checked against the datasheets. The 3D models are the LCSC/EasyEDA STEP
models (gzipped in console.3dshapes), with offsets measured from their vertices.
   fp_smd_parts.py OUT_DIR"""
import os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump, model

NS = uuid.UUID('5d2e8a41-7c3b-4f69-9a1e-3b6c0d8f2e17')

class FP:
    def __init__(self, name, descr, tags, datasheet, desc, attr='smd'):
        self.name, self.n = name, 0
        self.fp = [S('footprint'), name, [S('version'), 20260206], [S('generator'), 'pcbnew'],
                   [S('generator_version'), '10.0'], [S('layer'), 'F.Cu'], [S('descr'), descr], [S('tags'), tags]]
        self.ref_at = (0, 0)
        self.props = [('Datasheet', datasheet), ('Description', desc)]
        self.attr = attr
        self.items = []

    def uid(self):
        self.n += 1
        return str(uuid.uuid5(NS, f'{self.name}/{self.n}'))

    def stroke(self, w): return [S('stroke'), [S('width'), w], [S('type'), S('solid')]]

    def line(self, a, b, layer, w=0.12):
        self.items.append([S('fp_line'), [S('start'), *a], [S('end'), *b], self.stroke(w), [S('layer'), layer],
                           [S('uuid'), self.uid()]])

    def rect(self, x0, y0, x1, y1, layer, w=0.1):
        self.items.append([S('fp_rect'), [S('start'), x0, y0], [S('end'), x1, y1], self.stroke(w),
                           [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), self.uid()]])

    def circle(self, c, r, layer, w=0.12):
        self.items.append([S('fp_circle'), [S('center'), *c], [S('end'), c[0] + r, c[1]], self.stroke(w),
                           [S('fill'), S('no')], [S('layer'), layer], [S('uuid'), self.uid()]])

    def note(self, s, at, layer='Dwgs.User', size=0.8):
        self.items.append([S('fp_text'), S('user'), s, [S('at'), *at, 0], [S('layer'), layer], [S('uuid'), self.uid()],
                           [S('effects'), [S('font'), [S('size'), size, size], [S('thickness'), 0.12]]]])

    def smd(self, num, x, y, w, h):
        self.items.append([S('pad'), num, S('smd'), S('rect'), [S('at'), x, y], [S('size'), w, h],
                           [S('layers'), 'F.Cu', 'F.Paste', 'F.Mask'], [S('uuid'), self.uid()]])

    def slot(self, num, x, y, w, h, dw, dh):
        self.items.append([S('pad'), num, S('thru_hole'), S('oval'), [S('at'), x, y], [S('size'), w, h],
                           [S('drill'), S('oval'), dw, dh], [S('layers'), '*.Cu', '*.Mask'],
                           [S('remove_unused_layers'), S('no')], [S('uuid'), self.uid()]])

    def npth(self, x, y, d):
        self.items.append([S('pad'), '', S('np_thru_hole'), S('circle'), [S('at'), x, y], [S('size'), d, d],
                           [S('drill'), d], [S('layers'), '*.Cu', '*.Mask'], [S('uuid'), self.uid()]])

    def prop(self, kind, value, at, layer, hide=False):
        p = [S('property'), kind, value, [S('at'), *at, 0], [S('layer'), layer]]
        if hide: p.append([S('hide'), S('yes')])
        return p + [[S('uuid'), self.uid()], [S('effects'), [S('font'), [S('size'), 1, 1], [S('thickness'), 0.15]]]]

    def write(self, out, model_file, offset, rotate):
        fp = list(self.fp)
        fp.append(self.prop('Reference', 'REF**', self.ref_at, 'F.SilkS'))
        fp.append(self.prop('Value', self.name, (0, 0), 'F.Fab'))
        for k, v in self.props:
            fp.append(self.prop(k, v, (0, 0), 'F.Fab', True))
        fp.append([S('attr'), S(self.attr)])
        fp += self.items
        fp.append([S('fp_text'), S('user'), '${REFERENCE}', [S('at'), 0, 0, 0], [S('layer'), 'F.Fab'],
                   [S('uuid'), self.uid()], [S('effects'), [S('font'), [S('size'), 0.8, 0.8], [S('thickness'), 0.12]]]])
        fp.append([S('embedded_fonts'), S('no')])
        fp.append(model('${KIPRJMOD}/console.3dshapes/' + model_file, offset, rotate))
        open(os.path.join(out, self.name + '.kicad_mod'), 'w').write(dump(fp) + '\n')
        print('wrote', self.name)

out = sys.argv[1]

# --- tactile switch, 5.1 x 5.1 mm
f = FP('SW_TS-1187A', 'Tactile switch 5.1 x 5.1 mm, SMD, TS-1187A-B-A-B (LCSC C318884); pads from the LCSC/EasyEDA '
       'footprint', 'switch tactile push button SMD 5.1mm TS-1187A', 'https://www.lcsc.com/product-detail/C318884.html',
       'Tactile switch, 5.1 x 5.1 mm, SMD')
f.ref_at = (0, -3.6)
f.rect(-2.55, -2.55, 2.55, 2.55, 'F.Fab')
f.circle((0, 0), 1.28, 'F.Fab', 0.1)
for y in (-2.66, 2.66):
    f.line((-2.0, y), (2.0, y), 'F.SilkS')
for x in (-2.66, 2.66):
    f.line((x, -1.1), (x, 1.1), 'F.SilkS')
f.rect(-3.75, -2.8, 3.75, 2.8, 'F.CrtYd', 0.05)
for num, x, y in (('1', -3.0, -1.85), ('1', 3.0, -1.85), ('2', -3.0, 1.85), ('2', 3.0, 1.85)):
    f.smd(num, x, y, 1.0, 0.75)
f.write(out, 'SW_TS-1187A.stpz', (0, 0, 0), (0, 0, 0))

# --- USB-C power-only socket, top mount
f = FP('USB_C_Receptacle_TYPE-C-6P', 'USB-C receptacle, power only (6 pins), top mount, SMD with plated shell tabs, '
       'TYPE-C 6P (LCSC C456012); pads from the LCSC/EasyEDA footprint', 'USB-C type-C receptacle power 6P SMD',
       'https://www.lcsc.com/product-detail/C456012.html', 'USB-C receptacle, power only, 6 pins')
f.ref_at = (0, -4.0)
EDGE = 4.63
f.rect(-4.47, -2.2, 4.47, EDGE, 'F.Fab')
f.line((-4.58, -0.6), (-4.58, 0.6), 'F.SilkS')
f.line((4.58, -0.6), (4.58, 0.6), 'F.SilkS')
f.line((-5.5, EDGE), (5.5, EDGE), 'Dwgs.User', 0.1)
f.note('PCB edge', (0, EDGE - 1.0))
f.rect(-5.2, -3.0, 5.2, EDGE + 0.5, 'F.CrtYd', 0.05)
for num, x, w in (('B12', -2.7, 0.8), ('B9', -1.5, 0.7), ('A5', -0.5, 0.7), ('B5', 0.5, 0.7), ('A9', 1.5, 0.7),
                  ('A12', 2.7, 0.8)):
    f.smd(num, x, -2.03, w, 1.2)
for x in (-4.32, 4.32):
    for y in (2.03, -1.78):
        f.slot('SH', x, y, 1.1, 1.9, 0.6, 1.3)
# the model is turned 180 degrees and its origin sits 2.0 mm behind the footprint's
f.write(out, 'USB_C_Receptacle_TYPE-C-6P.stpz', (0, -2.0, 0), (0, 0, 180))

# --- SMD 3.5 mm TRS jack
f = FP('Jack_3.5mm_PJ-313D_Horizontal', 'TRS 3.5 mm jack, horizontal, SMD, PJ-313D (LCSC C668608); pads from the '
       'LCSC/EasyEDA footprint, peg holes per the datasheet', 'audio jack 3.5mm TRS PJ-313D SMD line out',
       'https://www.lcsc.com/product-detail/C668608.html', '3.5 mm stereo jack, SMD, PJ-313D')
f.ref_at = (0, 7.4)
FACE, BACK = -5.16, 6.34
f.rect(-3.0, FACE, 3.0, BACK, 'F.Fab')
f.rect(-2.5, -7.66, 2.5, FACE, 'F.Fab')            # bushing
f.line((-3.11, 4.3), (-3.11, BACK + 0.11), 'F.SilkS')
f.line((3.11, 4.3), (3.11, BACK + 0.11), 'F.SilkS')
f.line((-3.11, BACK + 0.11), (3.11, BACK + 0.11), 'F.SilkS')
f.line((-5.5, FACE), (5.5, FACE), 'Dwgs.User', 0.1)
f.note('PCB edge', (0, FACE + 1.0))
f.rect(-5.1, -7.9, 5.1, BACK + 0.5, 'F.CrtYd', 0.05)
for num, y in (('S', -3.36), ('T', -0.14), ('R', 3.36)):
    for x in (-3.6, 3.6):
        f.smd(num, x, y, 2.5, 1.25)
f.npth(0, -2.66, 1.4)
f.npth(0, 3.36, 1.4)
# the model's origin sits 0.64 mm off the footprint's along the jack's axis
f.write(out, 'Jack_3.5mm_PJ-313D_Horizontal.stpz', (0, 0.64, 0), (0, 0, 0))
