#!/usr/bin/env python3
"""Writes an order package for JLCPCB (or a similar fab) to hardware/fab/:

  console-gerbers.zip    Gerbers and Excellon drill files for the bare board
  console-bom.csv        JLC assembly BOM: Comment, Designator, Footprint, LCSC Part #
  console-cpl.csv        JLC placement file: Designator, Mid X, Mid Y, Layer, Rotation

Assembly covers every SMD part (including the line-out jack, the USB-C socket and the system button) plus the
through-hole USB-A socket.
The rest is soldered by hand (HAND_SOLDERED below). LCSC numbers come from hardware/jlc_parts.csv, keyed by value
and footprint. Rotations get the usual KiCad-to-JLC corrections (ROTATION below), and parts whose JLC footprint has its origin
elsewhere are moved to it (OFFSET below); check them, and the positions of
the through-hole parts, in JLC's placement preview before ordering.
   fab.py KICAD_CLI PROJECT_DIR OUT_DIR"""
import csv, math, os, re, subprocess, sys, tempfile, zipfile

KC, PRJ, OUT = sys.argv[1:4]
BOARD = os.path.join(PRJ, 'console.kicad_pcb')

# soldered by hand, not by the assembler: SNES sockets, the Picos' socket strips, pin headers; no part at all:
# mounting holes and the net tie
HAND_SOLDERED = {
    'SNES_Controller_Socket_RightAngle': 'SNES socket (hand-soldered)',
    'RaspberryPi_Pico_2_Socketed': 'two 1x20 2.54 mm female headers (hand-soldered; 1x15 on pins 1-15/26-40 for a Pico with a DVI Sock)',
    'RaspberryPi_Pico_2_W_Socketed': 'two 1x20 2.54 mm female headers (hand-soldered)',
    'PinHeader_1x02_P2.54mm_Vertical': 'pin header (hand-soldered)',
    'PinHeader_1x03_P2.54mm_Vertical': 'pin header (hand-soldered)',
    'CP_Radial_D6.3mm_P2.50mm': 'optional 6.3 mm radial electrolytic, fit only if needed (hand-soldered)',
    'MountingHole_3.2mm_M3': None,
    'NetTie-2_SMD_Pad0.5mm': None,
}
# KiCad footprint rotation -> JLC: added degrees, by footprint name (first match)
ROTATION = [
    (r'^SOT-23-6', 270),
    (r'^SOT-23', 180),
    (r'^TSSOP-', 270),
    (r'^CP_Elec_', 180),
]
# KiCad footprint origin -> JLC's (LCSC/EasyEDA footprint) origin, in the KiCad footprint's own frame (mm, y down),
# by footprint name (first match). HDMI: JLC's C427307 footprint has the same pads 2.05 mm nearer its origin; USB-A:
# KiCad's origin is pin 1, JLC's (C2798029) the middle of the pin row.
OFFSET = [
    (r'^HDMI_A_Amphenol_10029449', 0.0, -2.05),
    (r'^USB_A_Molex_67643', 3.5, 1.35),
]

def run(*args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

os.makedirs(OUT, exist_ok=True)

# ---- Gerbers and drill files
with tempfile.TemporaryDirectory() as tmp:
    layers = 'F.Cu,B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts'
    run(KC, 'pcb', 'export', 'gerbers', '--layers', layers, '--subtract-soldermask', '-o', tmp + '/', BOARD)
    run(KC, 'pcb', 'export', 'drill', '--format', 'excellon', '--excellon-units', 'mm', '-o', tmp + '/', BOARD)
    with zipfile.ZipFile(os.path.join(OUT, 'console-gerbers.zip'), 'w', zipfile.ZIP_DEFLATED) as z:
        for f in sorted(os.listdir(tmp)):
            z.write(os.path.join(tmp, f), f)
        names = z.namelist()
print('gerbers:', len(names), 'files')

# ---- placement data from the board
with tempfile.TemporaryDirectory() as tmp:
    pos = os.path.join(tmp, 'pos.csv')
    run(KC, 'pcb', 'export', 'pos', '--format', 'csv', '--units', 'mm', '--side', 'both', '-o', pos, BOARD)
    rows = list(csv.DictReader(open(pos)))

parts = {}
for r in csv.DictReader(open(os.path.join(PRJ, '..', 'jlc_parts.csv'))):
    parts[(r['Value'], r['Footprint'])] = r

bom, cpl, hand, missing = {}, [], {}, []
for r in rows:
    ref, val, fp = r['Ref'], r['Val'], r['Package']
    if fp in HAND_SOLDERED:
        if HAND_SOLDERED[fp]:
            hand.setdefault(HAND_SOLDERED[fp], []).append(ref)
        continue
    p = parts.get((val, fp))
    if not p:
        missing.append(f'{ref} {val} {fp}')
        continue
    bom.setdefault((val, fp, p['LCSC']), []).append(ref)
    rot = float(r['Rot'])
    for pat, add in ROTATION:
        if re.search(pat, fp):
            rot += add
            break
    x, y = float(r['PosX']), float(r['PosY'])      # the position file's Y points up: board y negated
    for pat, dx, dy in OFFSET:
        if re.search(pat, fp):
            a = math.radians(float(r['Rot']))
            x += dx * math.cos(a) + dy * math.sin(a)
            y -= -dx * math.sin(a) + dy * math.cos(a)
            break
    cpl.append([ref, f"{x:.4f}mm", f"{y:.4f}mm",
                'Top' if r['Side'] == 'top' else 'Bottom', f'{rot % 360:g}'])

def natural(ref):
    m = re.match(r'([A-Z]+)(\d+)', ref)
    return (m.group(1), int(m.group(2))) if m else (ref, 0)

with open(os.path.join(OUT, 'console-bom.csv'), 'w', newline='') as f:
    w = csv.writer(f)
    w.writerow(['Comment', 'Designator', 'Footprint', 'LCSC Part #'])
    for (val, fp, lcsc), refs in sorted(bom.items(), key=lambda kv: natural(sorted(kv[1], key=natural)[0])):
        w.writerow([val, ','.join(sorted(refs, key=natural)), fp, lcsc])
with open(os.path.join(OUT, 'console-cpl.csv'), 'w', newline='') as f:
    w = csv.writer(f)
    w.writerow(['Designator', 'Mid X', 'Mid Y', 'Layer', 'Rotation'])
    for row in sorted(cpl, key=lambda r: natural(r[0])):
        w.writerow(row)

print('assembled:', sum(len(v) for v in bom.values()), 'parts in', len(bom), 'BOM lines')
for what, refs in sorted(hand.items()):
    print('by hand:', ', '.join(sorted(refs, key=natural)), '-', what)
if missing:
    print('NOT IN jlc_parts.csv:', '; '.join(missing))
    sys.exit(1)
