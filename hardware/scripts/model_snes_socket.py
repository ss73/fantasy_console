#!/usr/bin/env python3
"""A simple 3D model (VRML) of the right-angle SNES controller socket, in the frame of
console:SNES_Controller_Socket_RightAngle (fp_snes_right_angle.py): pins along x at y = 0, the face toward +y on
the board edge at y = 15.

Measured from photos of the bought socket (scaled by its own 26.5 mm pin span):
- front: a grey flange 15.8 mm tall and about 42 mm long, square with rounded corners at the pin 1 end and fully
  round at the other, around a recessed opening (walls about 2 mm, 3.7 mm at the square end); inside, two lighter
  islands about 6.3 mm tall with the contacts, four (pins 1-4) at the square end and three (pins 5-7) at the round
  end, each a round hole with the pin tip in it;
- behind: a housing about 38 mm long, with two ribs along its top;
- back: a ledge along the bottom of the back face, from which the pins go straight down into the board, about
  1.6 mm behind the housing.
   model_snes_socket.py OUT.wrl"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vrml import box, prism, tube, resample, port_outline, circle, material, write, PIN

# from fp_snes_right_angle.py
PINS = [0, 4, 8, 12, 18.5, 22.5, 26.5]
FX0 = -5.76 - (42.44 - 38.55) / 2       # face: x -7.705 .. 34.735
FX1 = FX0 + 42.44
EDGE = 15.0
H = 15.8
CZ = H / 2

SHELL = material(0.55, 0.56, 0.58, 0.15)        # the grey of the console ports
ISLAND = material(0.62, 0.63, 0.65, 0.15)
FLOOR = material(0.30, 0.30, 0.32, 0.05)
HOLE = material(0.05, 0.05, 0.05, 0.0)

N = 96
WALL, WALL_SQ, WALL_RD = 2.0, 3.7, 2.4  # frame at the face: top and bottom, square end, round end
FLANGE = 2.4                            # flange (and opening) depth
RIM = 1.95                              # how much shorter the housing is than the flange at each end
RIM_TOP = 1.2                           # and how much lower its top
BACKFACE = 1.6                          # the housing's back face, in front of the pin row
LEDGE = 3.0                             # height of the ledge the pins leave from
outer = resample(port_outline(FX0, FX1, 0, H, 1.75), N)
inner = resample(port_outline(FX0 + WALL_SQ, FX1 - WALL_RD, WALL, H - WALL, 0.8), N)
housing = port_outline(FX0 + RIM, FX1 - RIM, 0, H - RIM_TOP, 1.0)

def island(x0, x1, round_right):
    h0, h1 = CZ - 3.15, CZ + 3.15
    if round_right:
        return port_outline(x0, x1, h0, h1, 0.6, 10)
    return [(x0, h0), (x1, h0), (x1, h1), (x0, h1)]

parts = [
    # front: flange and opening
    tube(outer, inner, 'y', EDGE - FLANGE, EDGE, SHELL),
    prism(inner, 'y', EDGE - FLANGE - 0.2, EDGE - FLANGE, FLOOR),
    prism(island(PINS[0] - 2.5, PINS[3] + 2.4, False), 'y', EDGE - FLANGE, EDGE - 0.5, ISLAND),
    prism(island(PINS[4] - 2.5, PINS[6] + 2.5, True), 'y', EDGE - FLANGE, EDGE - 0.5, ISLAND),
    # housing, with two ribs along its top
    prism(housing, 'y', BACKFACE, EDGE - FLANGE, SHELL),
    box(FX0 + 4.0, FX0 + 5.6, BACKFACE, EDGE - FLANGE, H - RIM_TOP - 0.1, H - RIM_TOP + 0.5, SHELL),
    box(FX1 - 9.0, FX1 - 7.4, BACKFACE, EDGE - FLANGE, H - RIM_TOP - 0.1, H - RIM_TOP + 0.5, SHELL),
    # back: the ledge along the bottom that the pins leave from
    box(PINS[0] - 1.8, PINS[6] + 1.8, -0.5, BACKFACE + 0.1, 0, LEDGE, SHELL),
]
for x in PINS:
    parts.append(prism(circle(1.3, x, CZ, 20), 'y', EDGE - 2.0, EDGE - 0.45, HOLE))   # contact hole
    parts.append(prism(circle(0.45, x, CZ, 12), 'y', EDGE - 0.6, EDGE - 0.42, PIN))    # pin tip seen in it
    parts.append(box(x - 0.3, x + 0.3, -0.3, 0.3, -3.0, 0.2, PIN))                       # down into the board
write(sys.argv[1], 'SNES controller socket, right angle, simplified', parts)
