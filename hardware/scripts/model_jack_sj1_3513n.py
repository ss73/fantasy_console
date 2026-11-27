#!/usr/bin/env python3
"""A simple 3D model (VRML) of the CUI / Same Sky SJ1-3513N 3.5 mm jack, drawn from the dimensions in its datasheet
(https://www.sameskydevices.com/product/resource/sj1-351xn.pdf, rev 1.07): KiCad's footprint for this jack names
a STEP model that KiCad does not ship.

Footprint frame (Connector_Audio:Jack_3.5mm_CUI_SJ1-3513N_Horizontal): pin 1 (sleeve) at the origin on the plug
axis, x running from the jack's front to its back, y across. The body face is 1.8 mm in front of pin 1, the body is
13.9 mm long, 11.5 mm wide (the plug axis 5.95 mm from the ring side) and 6 mm tall, and the round bushing
(diameter 6, bore 3.6) sticks out 3.6 mm in front of the body.
   model_jack_sj1_3513n.py OUT.wrl"""
import sys

MM = 1 / 2.54           # KiCad VRML units are 0.1 inch

def box(x0, x1, y0, y1, z0, z1, colour):
    # footprint y points down the screen; VRML y points up
    cx, cy, cz = (x0 + x1) / 2, -(y0 + y1) / 2, (z0 + z1) / 2
    return (f'Transform {{ translation {cx*MM:.4f} {cy*MM:.4f} {cz*MM:.4f} children Shape {{ {colour} '
            f'geometry Box {{ size {abs(x1-x0)*MM:.4f} {abs(y1-y0)*MM:.4f} {abs(z1-z0)*MM:.4f} }} }} }}')

def cylinder_x(x0, x1, r, y, z, colour, sides=32):
    # a faceted cylinder along x as an IndexedFaceSet (KiCad's VRML reader ignores the Cylinder node)
    import math
    ring = [(r * math.cos(2 * math.pi * k / sides), r * math.sin(2 * math.pi * k / sides)) for k in range(sides)]
    pts = [(x, -(y + dy), z + dz) for x in (x0, x1) for dy, dz in ring]
    faces = [f'{sides + k} {sides + (k + 1) % sides} {(k + 1) % sides} {k} -1' for k in range(sides)]
    faces.append(' '.join(str(k) for k in range(sides)) + ' -1')                  # front cap
    faces.append(' '.join(str(sides + k) for k in reversed(range(sides))) + ' -1')  # back cap
    coords = ', '.join(f'{px*MM:.4f} {py*MM:.4f} {pz*MM:.4f}' for px, py, pz in pts)
    return (f'Shape {{ {colour} geometry IndexedFaceSet {{ solid FALSE coord Coordinate {{ point [ {coords} ] }} '
            f'coordIndex [ {", ".join(faces)} ] }} }}')

def material(r, g, b, shine=0.2):
    return (f'appearance Appearance {{ material Material {{ diffuseColor {r} {g} {b} '
            f'specularColor {shine} {shine} {shine} shininess {shine} }} }}')

BLACK = material(0.08, 0.08, 0.08, 0.1)
NICKEL = material(0.72, 0.72, 0.74, 0.6)
HOLE = material(0.01, 0.01, 0.01, 0.0)
PIN = material(0.85, 0.85, 0.87, 0.7)

FRONT, BACK = -1.8, -1.8 + 13.9           # body
Y0, Y1 = -5.95, 11.5 - 5.95               # ring side, tip side
H = 6.0
parts = [
    box(FRONT, BACK, Y0, Y1, 0, H, BLACK),                       # housing
    cylinder_x(FRONT - 3.6, FRONT, 3.0, 0, H / 2, NICKEL),       # bushing
    cylinder_x(FRONT - 3.62, FRONT - 0.5, 1.8, 0, H / 2, HOLE),  # bore, seen from the front
]
parts.append(box(-0.15, 0.15, -0.6, 0.6, -3.0, 0.2, PIN))         # sleeve leg, crosswise like its pad
for x, y in [(3.5, 4.5), (8.3, -5.0)]:                           # tip and ring legs (1.2 mm wide blades)
    parts.append(box(x - 0.6, x + 0.6, y - 0.15, y + 0.15, -3.0, 0.2, PIN))

open(sys.argv[1], 'w').write('#VRML V2.0 utf8\n# SJ1-3513N, simplified from its datasheet\n' + '\n'.join(parts) + '\n')
print('wrote', sys.argv[1])
