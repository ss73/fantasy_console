"""Builds a placement suggestion for the console PCB from the schematic netlist (run with KiCad's python)."""
import os, sys
import pcbnew
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import parse, find, first

NETLIST, OUT = sys.argv[1], sys.argv[2]
PRJ = sys.argv[3] if len(sys.argv) > 3 else os.path.dirname(OUT)     # project folder holding console.pretty
FPDIR = os.path.join(os.environ.get('KICAD_SHARE', os.path.expanduser('~/Applications/KiCad/KiCad.app/Contents/SharedSupport')), 'footprints')
W, H = 90.0, 90.0
mm = pcbnew.FromMM

def fp_path(lib):
    return os.path.join(PRJ, 'console.pretty') if lib == 'console' else f'{FPDIR}/{lib}.pretty'

net = parse(open(NETLIST).read())
comps = {}
for c in find(first(net, 'components'), 'comp'):
    comps[first(c, 'ref')[1]] = (first(c, 'value')[1], first(c, 'footprint')[1])

board = pcbnew.BOARD()
board.SetCopperLayerCount(2)
fps = {}
for ref, (val, fpid) in comps.items():
    lib, name = fpid.split(':')
    f = pcbnew.FootprintLoad(fp_path(lib), name)
    f.SetFPID(pcbnew.LIB_ID(lib, name))
    f.SetReference(ref); f.SetValue(val)
    board.Add(f); fps[ref] = f

for n in find(first(net, 'nets'), 'net'):
    name = first(n, 'name')[1]
    ni = pcbnew.NETINFO_ITEM(board, name); board.Add(ni)
    for node in find(n, 'node'):
        ref, pin = first(node, 'ref')[1], first(node, 'pin')[1]
        for p in fps[ref].Pads():
            if p.GetNumber() == pin: p.SetNet(ni)

def put(ref, x, y, rot=0, back=False):
    f = fps[ref]
    f.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    f.SetOrientationDegrees(rot)

def size(ref):
    bb = fps[ref].GetCourtyard(pcbnew.F_CrtYd).BBox()
    if fps[ref].GetCourtyard(pcbnew.F_CrtYd).IsEmpty():
        bb = fps[ref].GetBoundingBox(False)
    return pcbnew.ToMM(bb.GetWidth()), pcbnew.ToMM(bb.GetHeight())

def row(refs, x, y, rot=0, gap=0.6, vertical=False):
    """Place small parts side by side starting at (x, y) (centres on a line)."""
    for r in refs:
        put(r, x, y, rot)
        w, h = size(r)
        if vertical: y += h + gap
        else: x += w + gap

# ---- connectors at the edges, aligned by each footprint's own board-edge line
def rotvec(x, y, a):
    import math
    c, s = round(math.cos(math.radians(a))), round(math.sin(math.radians(a)))
    return x * c + y * s, -x * s + y * c

def at_edge(ref, mouth, edge_off, side, along, across=0.0):
    """Rotate so the footprint's mouth (local unit vector) points out of `side` ('rear', 'front', 'left',
    'right'), with its local board-edge line (edge_off along the mouth) on that edge; `along` is the
    footprint origin's position along the edge."""
    n = {'rear': (0, -1), 'front': (0, 1), 'left': (-1, 0), 'right': (1, 0)}[side]
    a = next(a for a in (0, 90, 180, 270) if rotvec(*mouth, a) == n)
    ex, ey = rotvec(mouth[0] * edge_off, mouth[1] * edge_off, a)
    if side == 'rear': x, y = along, 0 - ey
    elif side == 'front': x, y = along, H - ey
    elif side == 'left': x, y = 0 - ex, along
    else: x, y = W - ex, along
    put(ref, x + (across if side in ('left', 'right') else 0), y, a)

# 90 x 90 mm: pad ports on the left edge, both Picos along the rear right, other ports at the front.
# Low SMD parts sit under the plugged-in Picos, between their socket rows.
QX = W - 1.0 - 1.61                             # I/O Pico (Pico 2 W) pin 1, rotated 180: antenna end on the rear edge
put('U4', QX, 49.63, 180)
QL = QX - 17.78                                 # its pins 21-40 column
PX = 60.0                                       # main Pico 2 pins 1-15 (rotated 180: HDMI face on the rear edge)
put('U1', PX, 62.5, 180)
# left edge: SNES ports, port 1 toward the front
at_edge('J7', (0, 1), 15.0, 'left', 54); at_edge('J8', (0, 1), 15.0, 'left', 9.5)
put('U6', 20, 38, 180); row(['R26', 'R27', 'R28'], 19, 24, 0, vertical=True)
put('U5', 21, 61, 180); row(['R23', 'R24', 'R25'], 19.5, 53, 0, vertical=True)
# rear edge, left of the Pico: USB-C power and its parts, +5 V for the Sock
at_edge('J3', (0, 1), 4.63, 'rear', 33)
put('R7', 33, 9.5); put('R8', 36, 9.5)
put('F1', 22.5, 15, 270); put('D1', 27, 15, 90); put('D2', 31.5, 15, 90)
put('J4', 37.5, 14, 0); put('F2', 37.5, 21, 90)
row(['C3', 'C16', 'C17'], 25, 29, 90)                # input bulk: three 22 uF 1206
put('C20', 28.5, 36.5, 0)                           # optional electrolytic for the input (not assembled)
put('NT1', PX - 21.5, 44.7)
# under the main Pico: DAC and its filter, beside the I2S pins
put('U3', PX - 9, 42, 0)
row(['R9', 'R10'], PX - 14, 29.5, 0, vertical=True); row(['C13', 'C14'], PX - 11, 29.5, 0, vertical=True)
row(['C6', 'C7', 'C8'], PX - 3, 36, 0, vertical=True)
row(['C9', 'C10', 'C11', 'C12'], PX - 14.5, 50, 90)
put('U2', 37, 50); row(['C4', 'C5'], 32, 46, 0, vertical=True)
# under the I/O Pico: USB series resistors by GP16/GP17, level shifters by GP10-GP13
row(['R11', 'R12'], QL + 3.5, 11.5, 90, gap=1.2)
row(['R15', 'R17', 'R19', 'R21'], QL + 3.5, 24.5, 90, gap=1.6)
put('Q1', QL + 5, 29.5); put('Q2', QL + 11, 29.5); put('Q3', QL + 5, 35); put('Q4', QL + 11, 35)
row(['R16', 'R18', 'R20', 'R22'], QL + 3.5, 40.5, 90, gap=1.6)
# in front of the I/O Pico: its VSYS diode, debug UART, USB protection and pull-downs
put('D3', QL + 6, 56, 0)
put('J6', W - 2, 56, 270)
row(['R13', 'R14'], 66, 66, 90, gap=1.2); put('U7', 71.5, 70); put('F3', 78, 70, 0)
# front edge, left to right: line out, microSD, debug header, system button, USB-A
at_edge('J5', (0, -1), 5.16, 'front', 24)         # line out (PJ-313D): body face on the edge
at_edge('J2', (0, 1), 9.58, 'front', 40.5)
row(['R6', 'R4', 'R3', 'R2', 'R1', 'R5', 'C1', 'C2'], 33, 66.2, 90)
put('J1', PX - 6.5, 69, 90)
put('SW1', 56.75, 85)
at_edge('J9', (0, 1), 12.7, 'front', 68)
row(['C15', 'C18', 'C19'], 81.5, 77, 90)            # USB-A VBUS bulk: three 22 uF 1206
put('C21', 85, 67, 0)                               # optional electrolytic for USB-A VBUS (not assembled)

# small passives: reference on the fab layer only (silkscreen stays readable)
for ref, f in fps.items():
    if ref[0] in 'RC' and ref not in ('C3', 'C15', 'C16', 'C17', 'C18', 'C19', 'C20', 'C21') or ref.startswith('NT'):
        f.Reference().SetVisible(False)

# ---- outline, mounting holes, ground planes
def edge(x1, y1, x2, y2):
    s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_SEGMENT)
    s.SetStart(pcbnew.VECTOR2I(mm(x1), mm(y1))); s.SetEnd(pcbnew.VECTOR2I(mm(x2), mm(y2)))
    s.SetLayer(pcbnew.Edge_Cuts); s.SetWidth(mm(0.1)); board.Add(s)
for a, b, c, d in [(0, 0, W, 0), (W, 0, W, H), (W, H, 0, H), (0, H, 0, 0)]:
    edge(a, b, c, d)
for i, (x, y) in enumerate([(21, 4), (36, 60), ((PX + QL) / 2, 32), (W - 3.8, H - 3.8)]):
    h = pcbnew.FootprintLoad(f'{FPDIR}/MountingHole.pretty', 'MountingHole_3.2mm_M3')
    h.SetReference(f'H{i+1}'); h.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y))); board.Add(h)

gnd = board.FindNet('GND')
for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
    z = pcbnew.ZONE(board); z.SetLayer(layer); z.SetNet(gnd)
    z.SetLocalClearance(mm(0.3)); z.SetMinThickness(mm(0.25))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
    o = z.Outline(); o.NewOutline()
    for x, y in [(0.5, 0.5), (W - 0.5, 0.5), (W - 0.5, H - 0.5), (0.5, H - 0.5)]:
        o.Append(mm(x), mm(y))
    board.Add(z)
# antenna keep-out on all copper layers: the module's antenna end and the board beside it
ko = pcbnew.ZONE(board); ko.SetIsRuleArea(True); ko.SetLayerSet(pcbnew.LSET.AllCuMask())
ko.SetDoNotAllowTracks(True); ko.SetDoNotAllowVias(True); ko.SetDoNotAllowZoneFills(True); ko.SetDoNotAllowPads(False)
o = ko.Outline(); o.NewOutline()
for x, y in [(QX - 16.5, 0), (QX - 1.3, 0), (QX - 1.3, 9.0), (QX - 16.5, 9.0)]:    # the Pico 2 W's antenna
    o.Append(mm(x), mm(y))
board.Add(ko)

tb = board.GetTitleBlock()
tb.SetTitle('Pico Retro Console - PCB'); tb.SetRevision('0.1'); tb.SetDate('2026-11-27')
tb.SetComment(0, 'Not yet verified on hardware; may need updating after breadboard testing')
board.Save(OUT)
print('saved', OUT, len(fps), 'footprints')
