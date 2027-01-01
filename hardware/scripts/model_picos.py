#!/usr/bin/env python3
"""Simplified STEP models of the two plugged-in boards, sockets included, for the case and the board's STEP export:

  RaspberryPi_Pico_2_W_Socketed.step       the Pico 2 W in two 1x20 sockets
  RaspberryPi_Pico_DVI_Sock_Socketed.step  the Pico 2 with a Pico DVI Sock, in two 1x15 sockets (pins 1-15, 26-40)

Each in its footprint's frame (fp_pico_2_w.py, fp_pico_dvi_sock.py): pin 1 at the origin, pin 20 at y = 48.26,
pin 40 at x = 17.78, the USB end at y = -1.37; z up from the console board's top.

The stack, from the console board up:
- female sockets, 8.5 mm (the usual 2.54 mm pitch female header; the hardware README asks for these, not low ones);
- the Pico's male headers: 2.5 mm of plastic resting on the sockets, so the Pico's underside is at 11.0 mm;
- the Pico, 1.0 mm thick (top at 12.0), the header pins' short ends 2.0 mm above it, the micro-USB socket 2.7 mm;
- the DVI Sock (1.0 mm, github.com/Wren6991/Pico-DVI-Sock) soldered under the Pico's far end, so 10.0-11.0 mm,
  reaching 12.65 mm under the Pico and 12.6 mm beyond it (from the Sock's own board file); its HDMI socket
  (Stewart SS-53000-001) on top beside the Pico's end, its face on the Sock's edge.

From the Pico 2 / Pico 2 W datasheets: board 51 x 21 mm, holes 2.1 mm at 11.4 mm apart, 2.0 mm from the ends; the
micro-USB socket overhangs the end by 1.3 mm. Smaller parts (the RP2350, the BOOTSEL button, the Pico 2 W's
wireless chip) are placed roughly; only their height matters for a case. The HDMI socket's height (5.9 mm) is the
usual height of a right-angle Type A socket, not measured on this part.
   model_picos.py OUTDIR"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from step import box, prism, tube, circle, rounded_rect, write, PCB_GREEN, BLACK, NICKEL, GOLD, WHITE, GREY

PX0, PX1, PY0, PY1 = -1.61, 19.39, -1.37, 49.63       # the Pico's outline
CX = (PX0 + PX1) / 2                                   # 8.89: its middle
SOCKET, PLASTIC, PCB, STUB = 8.5, 2.5, 1.0, 2.0
Z_PICO = SOCKET + PLASTIC                              # its underside
Z_TOP = Z_PICO + PCB

def row(x, pins, parts):
    """A socket and the male header in it, along y from pin 1's place, at x."""
    pins = list(pins)
    for z0, z1 in ((0, SOCKET), (SOCKET, Z_PICO)):
        y0, y1 = pins[0] * 2.54 - 1.27, pins[-1] * 2.54 + 1.27
        parts.append(box(x - 1.27, x + 1.27, y0, y1, z0, z1, BLACK))
    for k in pins:                                     # the pins' short ends, through the Pico
        y = k * 2.54
        parts.append(box(x - 0.32, x + 0.32, y - 0.32, y + 0.32, Z_TOP, Z_TOP + STUB, GOLD))

def pico(parts, wireless, rows):
    holes = [circle(1.05, CX + dx, y, 16) for dx in (-5.7, 5.7) for y in (PY0 + 2.0, PY1 - 2.0)]
    parts.append(prism(rounded_rect(PX0, PX1, PY0, PY1, 0.5), 'z', Z_PICO, Z_TOP, PCB_GREEN, holes))
    for x, pins in rows:
        row(x, pins, parts)
    parts.append(box(CX - 4.0, CX + 4.0, PY0 - 1.3, PY0 + 4.45, Z_TOP, Z_TOP + 2.7, NICKEL))       # micro-USB
    parts.append(box(CX - 3.5, CX + 3.5, 19.5, 26.5, Z_TOP, Z_TOP + 0.9, BLACK))                    # RP2350
    parts.append(box(12.2, 15.7, 8.4, 12.9, Z_TOP, Z_TOP + 1.1, BLACK))                             # BOOTSEL
    parts.append(prism(circle(0.9, 13.95, 10.65, 12), 'z', Z_TOP + 1.1, Z_TOP + 1.6, WHITE))
    if wireless:                                                                                    # its shield
        parts.append(box(CX - 5.0, CX + 5.0, 33.0, 42.0, Z_TOP, Z_TOP + 1.2, NICKEL))

def pico_2_w():
    parts = []
    pico(parts, True, [(0.0, range(20)), (17.78, range(20))])
    return parts

def pico_2():
    parts = []
    pico(parts, False, [(0.0, range(20)), (17.78, range(20))])
    return parts

SOCK_IN, SOCK_OUT = 12.65, 12.6                        # under the Pico, and beyond its end
HDMI_W, HDMI_D, HDMI_H = 15.0, 8.4, 5.9

def pico_dvi_sock():
    parts = []
    pico(parts, False, [(0.0, range(15)), (17.78, range(15))])
    sy0, sy1 = PY1 - SOCK_IN, PY1 + SOCK_OUT
    parts.append(prism(rounded_rect(CX - 11.25, CX + 11.25, sy0, sy1, 0.5), 'z', Z_PICO - PCB, Z_PICO, PCB_GREEN))
    # the HDMI socket on the Sock, its face on the Sock's far edge: a shell with the plug's opening, closed at the back
    z0, face = Z_PICO, sy1
    shell = [(CX - HDMI_W / 2, z0), (CX + HDMI_W / 2, z0), (CX + HDMI_W / 2, z0 + HDMI_H), (CX - HDMI_W / 2, z0 + HDMI_H)]
    m = (HDMI_H - 4.45) / 2                            # the Type A opening: 14.0 wide at the top, 10.4 at the bottom
    opening = [(CX - 5.2, z0 + m), (CX + 5.2, z0 + m), (CX + 7.0, z0 + m + 1.6), (CX + 7.0, z0 + HDMI_H - m),
               (CX - 7.0, z0 + HDMI_H - m), (CX - 7.0, z0 + m + 1.6)]
    parts.append(tube(shell, [(u, v) for u, v in opening], 'y', face - 6.5, face, NICKEL))
    parts.append(prism(shell, 'y', face - HDMI_D, face - 6.5, NICKEL))
    parts.append(box(CX - 5.6, CX + 5.6, face - 6.5, face - 1.0, z0 + m + 1.7, z0 + m + 3.1, BLACK))  # the tongue
    return parts

out = sys.argv[1]
write(os.path.join(out, 'RaspberryPi_Pico_2_W_Socketed.step'), 'Pico 2 W in 1x20 sockets, simplified', pico_2_w())
write(os.path.join(out, 'RaspberryPi_Pico_2_Socketed.step'), 'Pico 2 in 1x20 sockets, simplified', pico_2())
write(os.path.join(out, 'RaspberryPi_Pico_DVI_Sock_Socketed.step'), 'Pico 2 with Pico DVI Sock in 1x15 sockets, simplified',
      pico_dvi_sock())
