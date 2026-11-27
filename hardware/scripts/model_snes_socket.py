#!/usr/bin/env python3
"""A simple 3D model (VRML) of the right-angle SNES controller socket, in the frame of
console:SNES_Controller_Socket_RightAngle (fp_snes_right_angle.py): pins along x at y = 0, the face toward +y on
the board edge at y = 15.

Modelled on photos of the part:
- front: a grey flange, square with rounded corners at the pin 1 end and fully round at the other, around a
  recessed opening; inside, two lighter islands with the contacts, four (pins 1-4) at the square end and three
  (pins 5-7) at the round end, each a round hole with the pin tip in it;
- behind: a housing of the same shape, about 1.2 mm smaller all round, with two ribs along its top;
- back: the pins leave the back face at mid-height through small square bosses under a rib, then bend 90 degrees
  down into the board, just behind the housing.
Face 12.3 mm tall (raphnet-tech drawing); like the footprint's 15 mm depth, the other sizes are estimates.
   model_snes_socket.py OUT.wrl"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vrml import box, prism, tube, resample, port_outline, circle, material, write, PIN

# from fp_snes_right_angle.py
PINS = [0, 4, 8, 12, 18.5, 22.5, 26.5]
FX0 = -5.76 - (42.44 - 38.55) / 2       # face: x -7.705 .. 34.735
FX1 = FX0 + 42.44
EDGE = 15.0
H = 12.3
CZ = H / 2

SHELL = material(0.55, 0.56, 0.58, 0.15)        # the grey of the console ports
ISLAND = material(0.62, 0.63, 0.65, 0.15)
FLOOR = material(0.30, 0.30, 0.32, 0.05)
HOLE = material(0.05, 0.05, 0.05, 0.0)

N = 96
WALL, FLANGE = 1.9, 2.4                 # frame thickness at the face; flange (and opening) depth
RIM = 1.2                               # how much smaller the housing is than the flange
BACKFACE = 2.5                          # the housing's back face; the pins bend down 2.5 mm behind it
outer = resample(port_outline(FX0, FX1, 0, H, 1.75), N)
inner = resample(port_outline(FX0 + WALL, FX1 - WALL, WALL, H - WALL, 0.8), N)
housing = port_outline(FX0 + RIM, FX1 - RIM, RIM, H - RIM, 1.0)

def island(x0, x1, round_right):
    h0, h1 = CZ - 2.6, CZ + 2.6
    if round_right:
        return port_outline(x0, x1, h0, h1, 0.6, 10)
    return [(x0, h0), (x1, h0), (x1, h1), (x0, h1)]

parts = [
    # front: flange and opening
    tube(outer, inner, 'y', EDGE - FLANGE, EDGE, SHELL),
    prism(inner, 'y', EDGE - FLANGE - 0.2, EDGE - FLANGE, FLOOR),
    prism(island(PINS[0] - 2.1, PINS[3] + 2.1, False), 'y', EDGE - FLANGE, EDGE - 0.5, ISLAND),
    prism(island(PINS[4] - 2.1, PINS[6] + 2.8, True), 'y', EDGE - FLANGE, EDGE - 0.5, ISLAND),
    # housing, with two ribs along its top
    prism(housing, 'y', BACKFACE, EDGE - FLANGE, SHELL),
    box(FX0 + 4.0, FX0 + 5.6, BACKFACE, EDGE - FLANGE, H - RIM - 0.1, H - RIM + 0.5, SHELL),
    box(FX1 - 9.0, FX1 - 7.4, BACKFACE, EDGE - FLANGE, H - RIM - 0.1, H - RIM + 0.5, SHELL),
    # back: rib above the pin exits
    box(PINS[0] - 1.6, PINS[6] + 1.6, BACKFACE - 0.9, BACKFACE + 0.1, CZ + 0.9, CZ + 2.2, SHELL),
]
for x in PINS:
    parts.append(prism(circle(1.15, x, CZ, 20), 'y', EDGE - 2.0, EDGE - 0.45, HOLE))   # contact hole
    parts.append(prism(circle(0.45, x, CZ, 12), 'y', EDGE - 0.6, EDGE - 0.42, PIN))    # pin tip seen in it
    parts.append(box(x - 0.9, x + 0.9, BACKFACE - 0.9, BACKFACE + 0.1, CZ - 0.9, CZ + 0.9, SHELL))  # boss
    parts.append(box(x - 0.3, x + 0.3, -0.3, BACKFACE - 0.8, CZ - 0.3, CZ + 0.3, PIN))   # out of the back
    parts.append(box(x - 0.3, x + 0.3, -0.3, 0.3, -3.0, CZ + 0.3, PIN))                  # bent down into the board
write(sys.argv[1], 'SNES controller socket, right angle, simplified', parts)
