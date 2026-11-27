#!/usr/bin/env python3
"""Writes the project symbol library console.kicad_sym.

RaspberryPi_Pico_2_W_Socketed: KiCad's MCU_Module:RaspberryPi_Pico_W_Debug, with pin 3 (GND) made passive like the
board's other GND pins. With two Picos on one board, the stock symbol puts two power outputs on GND and fails the
electrical rules check; this copy also carries the project footprint."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym as S, dump, find, first, lib_symbol

NAME = 'RaspberryPi_Pico_2_W_Socketed'
s = lib_symbol('MCU_Module:RaspberryPi_Pico_W_Debug')
s[1] = NAME
for sub in find(s, 'symbol'):
    sub[1] = sub[1].replace('RaspberryPi_Pico_W_Debug', NAME).replace('RaspberryPi_Pico_Debug', NAME)
changed = 0
for sub in find(s, 'symbol'):
    for p in find(sub, 'pin'):
        if first(p, 'number')[1] == '3' and p[1] == 'power_out':
            p[1] = S('passive'); changed += 1
for p in find(s, 'property'):
    if p[1] == 'Footprint': p[2] = f'console:{NAME}'
    if p[1] == 'Value': p[2] = 'RaspberryPi_Pico_2_W'
    if p[1] == 'Description': p[2] = 'Raspberry Pi Pico 2 W in sockets, SWD debug pads on a 1x3 socket'
assert changed == 1, changed
out = [S('kicad_symbol_lib'), [S('version'), 20241209], [S('generator'), 'console_gen'], [S('generator_version'), '10.0'], s]
open(sys.argv[1], 'w').write(dump(out) + '\n')
print('wrote', sys.argv[1])
