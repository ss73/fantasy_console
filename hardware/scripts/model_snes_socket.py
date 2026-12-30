#!/usr/bin/env python3
"""A simple 3D model (VRML) of the right-angle SNES controller socket, in the frame of
console:SNES_Controller_Socket_RightAngle (fp_snes_right_angle.py): pins along x at y = 0, the face toward +y on
the board edge at y = 15.

Measured from photos of the bought socket (scaled by its own 26.5 mm pin span):
- front: a grey flange 15.8 mm tall and about 42 mm long, square with rounded corners at the pin 1 end and fully
  round at the other; a solid body with a slot cut into it for the plug's shell (walls about 2 mm, 3.7 mm at the
  square end); inside the slot, two blocks of the same plastic about 6.3 mm tall with the contacts, four (pins 1-4) at the square end and three (pins 5-7) at the round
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
FLOOR = material(0.36, 0.36, 0.38, 0.05)        # the bottom of the slot, in shadow
HOLE = material(0.05, 0.05, 0.05, 0.0)

N = 96
WALL, WALL_SQ, WALL_RD = 2.0, 3.7, 2.4  # frame at the face: top and bottom, square end, round end
FLANGE = 2.4                            # flange depth
SLOT = 7.0                              # depth of the slot the plug's shell goes into
RIM = 1.95                              # how much shorter the housing is than the flange at each end
RIM_TOP = 1.2                           # and how much lower its top
BACKFACE = 1.6                          # the housing's back face, in front of the pin row
LEDGE = 3.0                             # height of the ledge the pins leave from
outer = resample(port_outline(FX0, FX1, 0, H, 1.75), N)
inner = resample(port_outline(FX0 + WALL_SQ, FX1 - WALL_RD, WALL, H - WALL, 0.8), N)
housing = resample(port_outline(FX0 + RIM, FX1 - RIM, 0, H - RIM_TOP, 1.0), N)

def island(x0, x1, round_right):
    h0, h1 = CZ - 3.15, CZ + 3.15
    if round_right:
        return port_outline(x0, x1, h0, h1, 0.6, 10)
    return [(x0, h0), (x1, h0), (x1, h1), (x0, h1)]

parts = [
    # front: one solid block with a slot cut around the two contact blocks
    tube(outer, inner, 'y', EDGE - FLANGE, EDGE, SHELL),
    tube(housing, inner, 'y', EDGE - SLOT, EDGE - FLANGE, SHELL),
    prism(inner, 'y', EDGE - SLOT - 0.2, EDGE - SLOT, FLOOR),
    prism(island(PINS[0] - 2.5, PINS[3] + 2.4, False), 'y', EDGE - SLOT, EDGE - 0.5, SHELL),
    prism(island(PINS[4] - 2.5, PINS[6] + 2.5, True), 'y', EDGE - SLOT, EDGE - 0.5, SHELL),
    # housing behind the slot, with two ribs along its top
    prism(housing, 'y', BACKFACE, EDGE - SLOT, SHELL),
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

# The same socket as STEP solids, beside the VRML file under the same name: kicad-cli's STEP export of the board
# (--subst-models) uses it in place of the VRML model, which a STEP file can't hold. Without the contact holes.
import step
S = step.colour(0.55, 0.56, 0.58)
solids = [
    step.tube(outer, inner, 'y', EDGE - FLANGE, EDGE, S),
    step.tube(housing, inner, 'y', EDGE - SLOT, EDGE - FLANGE, S),
    step.prism(island(PINS[0] - 2.5, PINS[3] + 2.4, False), 'y', EDGE - SLOT, EDGE - 0.5, S),
    step.prism(island(PINS[4] - 2.5, PINS[6] + 2.5, True), 'y', EDGE - SLOT, EDGE - 0.5, S),
    step.prism(housing, 'y', BACKFACE, EDGE - SLOT, S),
    step.box(PINS[0] - 1.8, PINS[6] + 1.8, -0.5, BACKFACE + 0.1, 0, LEDGE, S),
] + [step.box(x - 0.3, x + 0.3, -0.3, 0.3, -3.0, 0.2, step.NICKEL) for x in PINS]
step.write(os.path.splitext(sys.argv[1])[0] + '.step', 'SNES controller socket, right angle, simplified', solids)
