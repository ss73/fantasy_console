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
put('U2', QX, 49.63, 180)
QL = QX - 17.78                                 # its pins 21-40 column
PX = 60.0                                       # main Pico 2 pins 1-15 (rotated 180: HDMI face on the rear edge)
put('U1', PX, 62.5, 180)
# left edge: SNES ports, port 1 toward the front
at_edge('J7', (0, 1), 15.0, 'left', 54); at_edge('J8', (0, 1), 15.0, 'left', 9.5)
put('U4', 20, 38, 180); row(['R30', 'R31', 'R32'], 19, 24, 0, vertical=True)
put('U3', 21, 61, 180); row(['R27', 'R28', 'R29'], 19.5, 53, 0, vertical=True)
# rear edge, left of the Pico: USB-C power and its parts
at_edge('J3', (0, 1), 4.63, 'rear', 33)
put('R7', 33, 9.5); put('R8', 36, 9.5)
put('F1', 22.5, 15, 270); put('D1', 27, 15, 90); put('D2', 31.5, 15, 90)
row(['C3', 'C11', 'C12'], 25, 29, 90)                # input bulk: three 22 uF 1206
put('C15', 28.5, 36.5, 0)                           # optional electrolytic for the input (not assembled)
put('NT1', PX - 21.5, 44.7)
# under the main Pico: the audio filters, beside GP26/GP27 (pins 31/32), in signal order
row(['R9', 'C4', 'R10', 'C5', 'C6', 'R11'], PX - 15, 37, 90)     # left
row(['R12', 'C7', 'R13', 'C8', 'C9', 'R14'], PX - 15, 42, 90)    # right
# under the I/O Pico: USB series resistors by GP16/GP17, level shifters by GP10-GP13
row(['R15', 'R16'], QL + 3.5, 11.5, 90, gap=1.2)
row(['R19', 'R21', 'R23', 'R25'], QL + 3.5, 24.5, 90, gap=1.6)
put('Q1', QL + 5, 29.5); put('Q2', QL + 11, 29.5); put('Q3', QL + 5, 35); put('Q4', QL + 11, 35)
row(['R20', 'R22', 'R24', 'R26'], QL + 3.5, 40.5, 90, gap=1.6)
put('R33', QL + 4, 18, 90)                          # RUN's pull-up, by pin 30 (RUN)
# in front of the I/O Pico: its VSYS diode, debug UART, USB protection and pull-downs
put('D3', QL + 6, 56, 0)
put('J6', W - 2, 56, 270)
row(['R17', 'R18'], 66, 66, 90, gap=1.2); put('U5', 71.5, 70); put('F3', 78, 70, 0)
# front edge, left to right: line out, microSD, debug header, system button, USB-A
at_edge('J5', (0, -1), 5.16, 'front', 24)         # line out (PJ-313D): body face on the edge
at_edge('J2', (0, 1), 9.58, 'front', 40.5)
row(['R6', 'R4', 'R3', 'R2', 'R1', 'R5', 'C1', 'C2'], 33, 66.2, 90)
put('J1', PX - 6.5, 69, 90)
put('SW1', 56.75, 85)
at_edge('J9', (0, 1), 12.7, 'front', 68)
row(['C10', 'C13', 'C14'], 81.5, 77, 90)            # USB-A VBUS bulk: three 22 uF 1206
put('C16', 85, 67, 0)                               # optional electrolytic for USB-A VBUS (not assembled)

# ---- HDMI: the socket on the rear edge beyond the main Pico's GP12-19 end (where a DVI Sock's socket would be,
# 10 mm below it), a 270 ohm resistor in each TMDS line on the Pico's pin rows, routed here and locked
HX = PX - 8.89                                  # the Pico's middle
at_edge('J4', (0, 1), 3.5, 'rear', HX)          # pads along y = 8.5, pin 1 (D2+) at HX - 4.75
put('F2', PX + 4.5, 11, 90)                     # HDMI pin 18's +5 V, to the right of the pairs
RL, RR = PX - 15.0, PX - 2.9                    # resistor centres: left (pins 21-25) and right (pins 16-20) of the rows
def pin_y(k): return 62.5 - ((k - 1) if k <= 20 else (40 - k)) * 2.54
# (pair, socket pin, Pico pin, resistor): D2, D1 go left to pins 21-25, D0, CK right to pins 16-20
TMDS = [('D2_P', 1, 21, 'R38'), ('D2_N', 3, 22, 'R39'), ('D1_P', 4, 24, 'R40'), ('D1_N', 6, 25, 'R41'),
        ('D0_P', 7, 16, 'R34'), ('D0_N', 9, 17, 'R35'), ('CK_P', 10, 19, 'R36'), ('CK_N', 12, 20, 'R37')]
def track(net, pts, w=0.25):
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        if abs(x0 - x1) < 1e-6 and abs(y0 - y1) < 1e-6: continue
        t = pcbnew.PCB_TRACK(board); t.SetStart(pcbnew.VECTOR2I(mm(x0), mm(y0))); t.SetEnd(pcbnew.VECTOR2I(mm(x1), mm(y1)))
        t.SetWidth(mm(w)); t.SetLayer(pcbnew.F_Cu); t.SetNet(board.FindNet(net)); t.SetLocked(True); board.Add(t)
def via(net, x, y):
    v = pcbnew.PCB_VIA(board); v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y))); v.SetNet(board.FindNet(net))
    v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3)); v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); v.SetLocked(True); board.Add(v)
def spad(k): return HX - 4.75 + (k - 1) * 0.5          # socket pin k's x (pads' middle at y = 8.5)
for pair, sp, pp, r in TMDS:
    left = pp >= 21
    y, xv = pin_y(pp), spad(sp)
    rx = RL if left else RR
    put(r, rx, y, 0 if left else 180)                  # pad 1 (the Pico's side) toward the Pico's pin
    p2 = rx + 0.825 if left else rx - 0.825            # pad 2: the socket's side
    p1 = rx - 0.825 if left else rx + 0.825
    d = min(0.6, abs(xv - p2)); sx = -1 if left else 1
    track('HDMI_' + pair, [(xv, 8.5), (xv, y - d), (xv + sx * d, y), (p2, y)])
    track('TMDS_' + pair, [(p1, y), (PX if not left else PX - 17.78, y)])
# the socket's ground pins (the pairs' shields, and 17) to vias just behind them, under the socket's body
for k in (2, 5, 8, 11, 17):
    track('GND', [(spad(k), 8.5), (spad(k), 7.0)], 0.2); via('GND', spad(k), 7.0)

# small passives: reference on the fab layer only (silkscreen stays readable)
for ref, f in fps.items():
    if ref[0] in 'RC' and ref not in ('C3', 'C10', 'C11', 'C12', 'C13', 'C14', 'C15', 'C16') or ref.startswith('NT'):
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
# no tracks on the bottom under the HDMI pairs: the ground plane there is their return path
ko = pcbnew.ZONE(board); ko.SetIsRuleArea(True); ko.SetLayer(pcbnew.B_Cu)
ko.SetDoNotAllowTracks(True); ko.SetDoNotAllowVias(False); ko.SetDoNotAllowZoneFills(False); ko.SetDoNotAllowPads(False)
o = ko.Outline(); o.NewOutline()
for x, y in [(PX - 17.78 + 1.0, 6.0), (PX - 1.0, 6.0), (PX - 1.0, pin_y(16) + 1.0), (PX - 17.78 + 1.0, pin_y(16) + 1.0)]:
    o.Append(mm(x), mm(y))
board.Add(ko)

tb = board.GetTitleBlock()
tb.SetTitle('Pico Retro Console - PCB'); tb.SetRevision('0.1'); tb.SetDate('2026-11-27')
tb.SetComment(0, 'Not yet verified on hardware; may need updating after breadboard testing')
board.Save(OUT)
print('saved', OUT, len(fps), 'footprints')
