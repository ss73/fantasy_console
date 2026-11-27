#!/usr/bin/env python3
"""A simple 3D model (VRML) of the CUI / Same Sky SJ1-3513N 3.5 mm jack, drawn from the dimensions in its datasheet
(https://www.sameskydevices.com/product/resource/sj1-351xn.pdf, rev 1.07): KiCad's footprint for this jack names
a STEP model that KiCad does not ship.

Footprint frame (Connector_Audio:Jack_3.5mm_CUI_SJ1-3513N_Horizontal): pin 1 (sleeve) at the origin on the plug
axis, x running from the jack's front to its back, y across. The body face is 1.8 mm in front of pin 1, the body is
13.9 mm long, 11.5 mm wide (the plug axis 5.95 mm from the ring side) and 6 mm tall, and the round bushing
(diameter 6, bore 3.6) sticks out 3.6 mm in front of the body.
   model_jack_sj1_3513n.py OUT.wrl"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vrml import box, prism, circle, write, BLACK, NICKEL, DARK, PIN

FRONT, BACK = -1.8, -1.8 + 13.9           # body
Y0, Y1 = -5.95, 11.5 - 5.95               # ring side, tip side
H = 6.0
parts = [
    box(FRONT, BACK, Y0, Y1, 0, H, BLACK),                         # housing
    prism(circle(3.0, 0, H / 2), 'x', FRONT - 3.6, FRONT, NICKEL),  # bushing
    prism(circle(1.8, 0, H / 2), 'x', FRONT - 3.62, FRONT - 0.5, DARK),   # bore, seen from the front
    box(-0.15, 0.15, -0.6, 0.6, -3.0, 0.2, PIN),                   # sleeve leg, crosswise like its pad
]
for x, y in [(3.5, 4.5), (8.3, -5.0)]:                             # tip and ring legs (1.2 mm wide blades)
    parts.append(box(x - 0.6, x + 0.6, y - 0.15, y + 0.15, -3.0, 0.2, PIN))
write(sys.argv[1], 'SJ1-3513N, simplified from its datasheet', parts)
