#!/usr/bin/env python3
"""Generates schematic.svg: a KiCad-style wiring schematic of the console."""
import sys
from html import escape

W, H = 1720, 1200
o = []
def e(s): o.append(s)

C_BODY, C_LINE, C_NUM, C_NAME = '#ffffc2', '#840000', '#a90000', '#006464'
C_WIRE, C_NC, C_NOTE = '#008400', '#0000c2', '#3a3a5a'

def text(x, y, s, size=11, anchor='start', color='#000', weight='normal', rot=0, italic=False):
    tr = f' transform="rotate({rot} {x} {y})"' if rot else ''
    st = ' font-style="italic"' if italic else ''
    e(f'<text x="{x}" y="{y}" font-size="{size}" text-anchor="{anchor}" fill="{color}" font-weight="{weight}"{st}{tr}>{escape(s)}</text>')

def line(x1, y1, x2, y2, color=C_WIRE, w=1.6, dash=None):
    d = f' stroke-dasharray="{dash}"' if dash else ''
    e(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{color}" stroke-width="{w}"{d}/>')

def wire(*pts):
    e('<polyline fill="none" stroke="%s" stroke-width="1.6" points="%s"/>' %
      (C_WIRE, ' '.join(f'{x},{y}' for x, y in pts)))

def dot(x, y): e(f'<circle cx="{x}" cy="{y}" r="3.2" fill="{C_WIRE}"/>')

def gnd(x, y):
    line(x, y, x, y + 10, C_LINE, 1.4)
    e(f'<polygon points="{x-8},{y+10} {x+8},{y+10} {x},{y+18}" fill="none" stroke="{C_LINE}" stroke-width="1.4"/>')

def pwr(x, y, name, down=False):
    if down:  # symbol hanging below (for rails that end at a pin pointing down)
        line(x, y, x, y + 10, C_LINE, 1.4); line(x - 8, y + 10, x + 8, y + 10, C_LINE, 1.4)
        text(x, y + 24, name, 10.5, 'middle', C_LINE)
        return
    line(x, y, x, y - 10, C_LINE, 1.4); line(x - 8, y - 10, x + 8, y - 10, C_LINE, 1.4)
    text(x, y - 15, name, 10.5, 'middle', C_LINE)

def nc(x, y):
    line(x - 5, y - 5, x + 5, y + 5, C_NC, 1.4); line(x - 5, y + 5, x + 5, y - 5, C_NC, 1.4)

def label(x, y, name, side):
    """Net label at a wire end; side is the direction the wire leaves the pin."""
    if side == 'L': text(x - 3, y - 3, name, 11, 'end')
    else: text(x + 3, y - 3, name, 11, 'start')

def attach(x, y, side, net):
    """Connect the outer end of a horizontal pin to a net."""
    sgn = -1 if side == 'L' else 1
    if net is None: return
    kind = net[0]
    if kind == 'nc': nc(x, y)
    elif kind in ('gnd', 'pwr'):  # power nets as labels in the symbol colour
        name = 'GND' if kind == 'gnd' else net[1]
        wire((x, y), (x + sgn * 24, y))
        text(x + sgn * 27, y + 4, name, 10.5, 'end' if side == 'L' else 'start', C_LINE, 'bold')
    elif kind == 'lbl':
        ln = net[2] if len(net) > 2 else 24
        wire((x, y), (x + sgn * ln, y)); label(x + sgn * ln, y, net[1], side)
    elif kind == 'wire':
        pass

def symbol(x, y, w, ref, value, left=(), right=(), bottom=(), pitch=20, top=20, h=None, sub=None):
    """Box symbol. left/right: list of (num, name, net); returns pin end coordinates by name."""
    n = max(len(left), len(right))
    if h is None: h = top + n * pitch
    e(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" fill="{C_BODY}" stroke="{C_LINE}" stroke-width="1.6"/>')
    text(x, y - 22, ref, 12, 'start', C_NUM, 'bold')
    text(x, y - 8, value, 11, 'start', C_NAME)
    if sub: text(x + w / 2, y + h + 16, sub, 10, 'middle', C_NOTE, italic=True)
    ends = {}
    for i, (num, name, net) in enumerate(left):
        if name is None: continue
        py = y + top + i * pitch
        line(x - 30, py, x, py, C_LINE, 1.4)
        text(x + 5, py + 4, name, 10.5, 'start', C_NAME)
        if num: text(x - 15, py - 3, str(num), 9, 'middle', C_NUM)
        attach(x - 30, py, 'L', net); ends[name] = (x - 30, py)
    for i, (num, name, net) in enumerate(right):
        if name is None: continue
        py = y + top + i * pitch
        line(x + w, py, x + w + 30, py, C_LINE, 1.4)
        text(x + w - 5, py + 4, name, 10.5, 'end', C_NAME)
        if num: text(x + w + 15, py - 3, str(num), 9, 'middle', C_NUM)
        attach(x + w + 30, py, 'R', net); ends[name] = (x + w + 30, py)
    for i, (num, name, net, px) in enumerate(bottom):
        bx, by = x + px, y + h
        line(bx, by, bx, by + 30, C_LINE, 1.4)
        text(bx + 4, by - 5, name, 10.5, 'start', C_NAME, rot=-90)
        if num: text(bx - 3, by + 18, str(num), 9, 'end', C_NUM)
        if net[0] == 'gnd': gnd(bx, by + 30)
        elif net[0] == 'lbl':
            wire((bx, by + 30), (bx, by + 44)); text(bx + 3, by + 56, net[1], 11, 'middle')
        ends[name] = (bx, by + 30)
    return ends

# two-terminal parts, drawn between (x1,y1) and (x2,y2) along one axis
def resistor(x, y1, y2, ref, val):  # vertical
    m = (y1 + y2) / 2
    wire((x, y1), (x, m - 18)); wire((x, m + 18), (x, y2))
    e(f'<rect x="{x-6}" y="{m-18}" width="12" height="36" fill="none" stroke="{C_LINE}" stroke-width="1.5"/>')
    text(x + 11, m - 2, ref, 10.5, 'start', C_NUM); text(x + 11, m + 11, val, 10.5, 'start', C_NAME)

def fuse(x1, x2, y, ref, val):  # horizontal, both texts above
    m = (x1 + x2) / 2
    wire((x1, y), (m - 18, y)); wire((m + 18, y), (x2, y))
    e(f'<rect x="{m-18}" y="{y-6}" width="36" height="12" fill="none" stroke="{C_LINE}" stroke-width="1.5"/>')
    line(m - 18, y, m + 18, y, C_LINE, 1.2)
    text(m, y - 24, ref, 10.5, 'middle', C_NUM); text(m, y - 11, val, 10.5, 'middle', C_NAME)

def diode_h(x1, x2, y, ref, val):  # anode left, cathode right
    m = (x1 + x2) / 2
    wire((x1, y), (m - 8, y)); wire((m + 8, y), (x2, y))
    e(f'<polygon points="{m-8},{y-8} {m-8},{y+8} {m+8},{y}" fill="none" stroke="{C_LINE}" stroke-width="1.5"/>')
    line(m + 8, y - 8, m + 8, y + 8, C_LINE, 1.5)
    text(m, y - 13, ref, 10.5, 'middle', C_NUM); text(m, y + 23, val, 10.5, 'middle', C_NAME)

def tvs_v(x, y1, y2, ref, val):  # cathode at top
    m = (y1 + y2) / 2
    wire((x, y1), (x, m - 8)); wire((x, m + 8), (x, y2))
    e(f'<polygon points="{x-8},{m+8} {x+8},{m+8} {x},{m-8}" fill="none" stroke="{C_LINE}" stroke-width="1.5"/>')
    e(f'<polyline points="{x-11},{m-12} {x-8},{m-8} {x+8},{m-8} {x+11},{m-4}" fill="none" stroke="{C_LINE}" stroke-width="1.5"/>')
    text(x + 14, m - 2, ref, 10.5, 'start', C_NUM); text(x + 14, m + 11, val, 10.5, 'start', C_NAME)

def resistor_h(x1, x2, y, ref, val):  # horizontal, texts above
    m = (x1 + x2) / 2
    wire((x1, y), (m - 18, y)); wire((m + 18, y), (x2, y))
    e(f'<rect x="{m-18}" y="{y-6}" width="36" height="12" fill="none" stroke="{C_LINE}" stroke-width="1.5"/>')
    text(m, y - 24, ref, 10.5, 'middle', C_NUM); text(m, y - 11, val, 10.5, 'middle', C_NAME)

def cap_v(x, y1, y2, ref, val):
    m = (y1 + y2) / 2
    wire((x, y1), (x, m - 4)); wire((x, m + 4), (x, y2))
    line(x - 10, m - 4, x + 10, m - 4, C_LINE, 1.8); line(x - 10, m + 4, x + 10, m + 4, C_LINE, 1.8)
    text(x + 13, m - 2, ref, 10.5, 'start', C_NUM); text(x + 13, m + 11, val, 10.5, 'start', C_NAME)

def cap_h(x1, x2, y, ref, val):
    m = (x1 + x2) / 2
    wire((x1, y), (m - 4, y)); wire((m + 4, y), (x2, y))
    line(m - 4, y - 10, m - 4, y + 10, C_LINE, 1.8); line(m + 4, y - 10, m + 4, y + 10, C_LINE, 1.8)
    text(m, y - 24, ref, 10.5, 'middle', C_NUM); text(m, y - 13, val, 10.5, 'middle', C_NAME)

def cap_pol_v(x, y1, y2, ref, val):
    m = (y1 + y2) / 2
    wire((x, y1), (x, m - 4)); wire((x, m + 4), (x, y2))
    line(x - 10, m - 4, x + 10, m - 4, C_LINE, 1.8)
    e(f'<path d="M{x-10},{m+8} Q{x},{m+2} {x+10},{m+8}" fill="none" stroke="{C_LINE}" stroke-width="1.8"/>')
    text(x - 9, m - 9, '+', 10, 'middle', C_LINE)
    text(x + 14, m - 2, ref, 10.5, 'start', C_NUM); text(x + 14, m + 11, val, 10.5, 'start', C_NAME)

def button_v(x, y1, y2, ref, val):
    m = (y1 + y2) / 2
    wire((x, y1), (x, m - 10)); wire((x, m + 10), (x, y2))
    e(f'<circle cx="{x}" cy="{m-10}" r="2.5" fill="none" stroke="{C_LINE}" stroke-width="1.4"/>')
    e(f'<circle cx="{x}" cy="{m+10}" r="2.5" fill="none" stroke="{C_LINE}" stroke-width="1.4"/>')
    line(x - 10, m - 14, x - 10, m + 14, C_LINE, 1.5)
    line(x - 10, m, x - 20, m, C_LINE, 1.5); line(x - 20, m - 5, x - 20, m + 5, C_LINE, 1.5)
    text(x + 10, m - 2, ref, 10.5, 'start', C_NUM); text(x + 10, m + 11, val, 10.5, 'start', C_NAME)

def section(x, y, s): text(x, y, s, 13, 'start', C_NOTE, 'bold')
def note(x, y, lines, size=10.5):
    for i, s in enumerate(lines): text(x, y + i * 14, s, size, 'start', C_NOTE, italic=True)

e(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" '
  f'font-family="Helvetica, Arial, sans-serif" role="img" aria-labelledby="t">')
e('<title id="t">Pico Retro Console wiring schematic</title>')
e(f'<rect width="{W}" height="{H}" fill="#f5f4ef"/>')
e(f'<rect x="12" y="12" width="{W-24}" height="{H-24}" fill="none" stroke="{C_LINE}" stroke-width="1"/>')

# ---------------------------------------------------------------- power input
section(40, 50, 'Power input')
symbol(60, 110, 90, 'J1', 'USB-C power socket', right=[
    ('A4', 'VBUS', ('wire',)), ('A5', 'CC1', ('wire',)), ('B5', 'CC2', ('wire',)), ('A1', 'GND', ('wire',))],
    pitch=30, top=20)
gnd(180, 220)
# VBUS rail: J1 -> F1 -> +5V -> D1, C1 -> D2 -> VSYS
fuse(180, 320, 130, 'F1', 'PTC fuse')
wire((320, 130), (520, 130))
dot(360, 130); pwr(360, 130, '+5V')
dot(400, 130); tvs_v(400, 130, 220, 'D1', 'TVS 5 V'); gnd(400, 220)
dot(470, 130); cap_pol_v(470, 130, 220, 'C1', '470 µF'); gnd(470, 220)
diode_h(520, 590, 130, 'D2', 'Schottky')
wire((590, 130), (620, 130)); label(620, 130, 'VSYS', 'R')
dot(500, 130); wire((500, 130), (500, 200), (520, 200))
diode_h(520, 590, 200, 'D3', 'Schottky')
wire((590, 200), (620, 200)); label(620, 200, 'IO_VSYS', 'R')
# CC pull-downs
wire((180, 160), (290, 160)); resistor(290, 160, 260, 'R1', '5.1 kΩ'); gnd(290, 260)
wire((180, 190), (210, 190)); resistor(210, 190, 260, 'R2', '5.1 kΩ'); gnd(210, 260)
note(40, 310, ['Any USB-C charger: the CC pull-downs request 5 V with no PD chip.',
               '≥ 1.5 A (3 A recommended). Optional power switch and LED after F1.',
               'D2 and D3 keep the 5 V rail apart from each Pico\'s micro-USB (development only).'])

# ---------------------------------------------------------- controls and debug
section(40, 400, 'Controls and debug')
symbol(90, 470, 70, 'J3', 'Debug UART', right=[
    (1, 'TX', ('lbl', 'DBG_TX')), (2, 'RX', ('lbl', 'DBG_RX')), (3, 'GND', ('gnd',))])
symbol(90, 610, 70, 'J4', 'SWD', right=[
    (1, 'SWCLK', ('lbl', 'SWCLK')), (2, 'GND', ('gnd',)), (3, 'SWDIO', ('lbl', 'SWDIO'))])
symbol(430, 610, 70, 'J8', 'I/O debug UART', right=[
    (1, 'TX', ('lbl', 'IO_DBG_TX')), (2, 'RX', ('lbl', 'IO_DBG_RX')), (3, 'GND', ('gnd',))])
note(40, 704, ['J3, J4 and J8 go to a Debugprobe.'])
wire((400, 470), (430, 470)); label(400, 470, 'SYS_BTN', 'L')
button_v(430, 470, 540, 'SW1', 'System button'); gnd(430, 540)
note(500, 466, ['Internal pull-up on GP7; works', 'while the I/O controller is busy.'])

# --------------------------------------------------------------- Pico 2
section(700, 50, 'Main board')
L = 'lbl'
pico_left = [
    (1, 'GP0', (L, 'DBG_TX')), (2, 'GP1', (L, 'DBG_RX')), (3, 'GND', ('gnd',)),
    (4, 'GP2', (L, 'IO_RUN')), (5, 'GP3', ('nc',)), (6, 'GP4', (L, 'LINK_TX')),
    (7, 'GP5', (L, 'LINK_RX')), (8, 'GND', ('gnd',)), (9, 'GP6', (L, 'LINK_IRQ')),
    (10, 'GP7', (L, 'SYS_BTN')), (11, 'GP8', (L, 'SD_MISO')), (12, 'GP9', (L, 'SD_CS')),
    (13, 'GND', ('gnd',)), (14, 'GP10', (L, 'SD_SCK')), (15, 'GP11', (L, 'SD_MOSI')),
    (16, 'GP12', (L, 'TMDS_D0+')), (17, 'GP13', (L, 'TMDS_D0−')), (18, 'GND', ('gnd',)),
    (19, 'GP14', (L, 'TMDS_CK+')), (20, 'GP15', (L, 'TMDS_CK−'))]
pico_right = [
    (40, 'VBUS', ('nc',)), (39, 'VSYS', (L, 'VSYS')), (38, 'GND', ('gnd',)),
    (37, '3V3_EN', ('nc',)), (36, '3V3_OUT', ('pwr', '+3V3')), (35, 'ADC_VREF', ('nc',)),
    (34, 'GP28', ('nc',)), (33, 'AGND', ('gnd',)), (32, 'GP27', (L, 'AUDIO_PWM_R')),
    (31, 'GP26', (L, 'AUDIO_PWM_L')), (30, 'RUN', ('nc',)), (29, 'GP22', ('nc',)),
    (28, 'GND', ('gnd',)), (27, 'GP21', ('nc',)), (26, 'GP20', ('nc',)),
    (25, 'GP19', (L, 'TMDS_D1−')), (24, 'GP18', (L, 'TMDS_D1+')), (23, 'GND', ('gnd',)),
    (22, 'GP17', (L, 'TMDS_D2−')), (21, 'GP16', (L, 'TMDS_D2+'))]
symbol(820, 90, 200, 'U1', 'Raspberry Pi Pico 2', pico_left, pico_right, pitch=20, top=20, h=440,
       bottom=[('D1', 'SWCLK', (L, 'SWCLK'), 50), ('D2', 'GND', ('gnd',), 100), ('D3', 'SWDIO', (L, 'SWDIO'), 150)])
note(700, 660, ['GP3, GP20–22 and GP28 free (GP20 is card detect on the PCB).', 'GP25 (status LED) is on the board; GP23 is driven high',
                'for the regulator\'s low-ripple mode.',
                'Pico Plus 2 drops in for optional PSRAM.'])

# ------------------------------------------------- video, audio, storage
section(1240, 50, 'Video, audio, storage')
symbol(1430, 90, 150, 'J2', 'Pico DVI Sock (HDMI)', left=[
    ('', 'D0+', (L, 'TMDS_D0+')), ('', 'D0−', (L, 'TMDS_D0−')), ('', 'CK+', (L, 'TMDS_CK+')),
    ('', 'CK−', (L, 'TMDS_CK−')), ('', 'D2+', (L, 'TMDS_D2+')), ('', 'D2−', (L, 'TMDS_D2−')),
    ('', 'D1+', (L, 'TMDS_D1+')), ('', 'D1−', (L, 'TMDS_D1−')), ('', 'GND', ('gnd',))])
# PWM audio: two RC stages, a DC-blocking capacitor and a bleed resistor per channel, to the line-out jack
symbol(1630, 355, 60, 'J9', 'Line out', left=[
    ('T', 'L', ('wire',)), ('R', 'R', ('wire',)), ('S', 'GND', ('wire',))])
wire((1600, 415), (1592, 415)); gnd(1592, 415)
for k, (src, y) in enumerate([('AUDIO_PWM_L', 375), ('AUDIO_PWM_R', 465)]):
    r = 7 + k * 3; c = 2 + k * 3
    label(1300, y, src, 'L'); wire((1300, y), (1306, y))
    resistor_h(1306, 1366, y, f'R{r}', '220 Ω')
    dot(1380, y); wire((1366, y), (1380, y)); cap_v(1380, y, y + 46, f'C{c}', '47 nF'); gnd(1380, y + 46)
    resistor_h(1380, 1446, y, f'R{r + 1}', '2.2 kΩ')
    dot(1460, y); wire((1446, y), (1460, y)); cap_v(1460, y, y + 46, f'C{c + 1}', '4.7 nF'); gnd(1460, y + 46)
    cap_h(1460, 1520, y, f'C{c + 2}', '10 µF')
    dot(1534, y); wire((1520, y), (1534, y)); resistor(1534, y, y + 46, f'R{r + 2}', '10 kΩ'); gnd(1534, y + 46)
wire((1534, 375), (1600, 375))
wire((1534, 465), (1580, 465), (1580, 395), (1600, 395))
symbol(1430, 575, 120, 'U4', 'microSD breakout (3.3 V)', left=[
    ('', '3V3', ('pwr', '+3V3')), ('', 'GND', ('gnd',)), ('', 'CS', (L, 'SD_CS')),
    ('', 'MOSI', (L, 'SD_MOSI')), ('', 'SCK', (L, 'SD_SCK')), ('', 'MISO', (L, 'SD_MISO'))])
note(1240, 300, ['DVI Sock pinout (pico-examples);', 'order set in firmware. A bare', 'HDMI socket needs ~270 Ω in series.'])
note(1240, 548, ['PWM from GP26/GP27,', 'about 15 kHz low-pass,', '1 V rms line out.', 'HDMI audio: no parts.'])

# ------------------------------------------------------------ I/O controller
section(40, 720, 'I/O controller')
symbol(260, 780, 170, 'U5', 'Raspberry Pi Pico 2 W (A4)', left=[
    (39, 'VSYS', (L, 'IO_VSYS')), (36, '3V3_OUT', ('pwr', '+3V3_IO')), (38, 'GND', ('gnd',)),
    (30, 'RUN', (L, 'IO_RUN')), (6, 'GP4', (L, 'LINK_RX')), (7, 'GP5', (L, 'LINK_TX')),
    (9, 'GP6', (L, 'LINK_IRQ')), (1, 'GP0', (L, 'IO_DBG_TX')), (2, 'GP1', (L, 'IO_DBG_RX'))], right=[
    (14, 'GP10', ('wire',)), (15, 'GP11', ('wire',)), (16, 'GP12', ('wire',)), (17, 'GP13', ('wire',)),
    ('', None, None), ('', None, None), ('', None, None),
    (21, 'GP16', (L, 'USB_DP_IO')), (22, 'GP17', (L, 'USB_DM_IO'))])
note(40, 1040, ['GP4 TX → Pico 2 GP5; GP5 RX ← Pico 2 GP4 (3 Mbaud).',
                'RUN is pulled low by Pico 2 GP2 (open-drain) to reset it.',
                'USB host: Pico-PIO-USB on GP16/17.',
                'Its 3V3 output feeds the level shifter\'s low side.',
                'Flashed over its own micro-USB; updated over Wi-Fi.'])

symbol(620, 780, 110, 'U6', 'BSS138 level shifter', left=[
    ('', 'LV1', ('wire',)), ('', 'LV2', ('wire',)), ('', 'LV3', ('wire',)), ('', 'LV4', ('wire',)),
    ('', 'LV', ('pwr', '+3V3_IO')), ('', 'GND', ('gnd',))], right=[
    ('', 'HV1', (L, 'PAD_CLK', 30)), ('', 'HV2', (L, 'PAD_LATCH', 30)), ('', 'HV3', (L, 'PAD1_DATA', 30)),
    ('', 'HV4', (L, 'PAD2_DATA', 30)), ('', 'HV', ('pwr', '+5V')), ('', 'GND', ('gnd',))])
for i, nm in enumerate(['CLOCK', 'LATCH', 'DATA 1', 'DATA 2']):
    y = 800 + i * 20
    wire((460, y), (590, y)); text(525, y - 4, nm, 9.5, 'middle', C_NOTE, italic=True)
note(560, 950, ['Module pull-ups; on the PCB: discrete BSS138s,',
                '4.7 kΩ pull-ups, 100–330 Ω series resistors at the',
                'pad sockets. Pads clocked at about 20 kHz.'])

# ------------------------------------------------------------- pads, USB-A
section(940, 720, 'Pads')
for n, (ref, data, y) in enumerate([('J5', 'PAD1_DATA', 780), ('J6', 'PAD2_DATA', 990)]):
    symbol(1060, y, 100, ref, f'SNES pad port {n+1}', left=[
        (1, '+5V', ('pwr', '+5V')), (2, 'CLOCK', (L, 'PAD_CLK')), (3, 'LATCH', (L, 'PAD_LATCH')),
        (4, 'DATA', (L, data)), (5, 'NC', ('nc',)), (6, 'NC', ('nc',)), (7, 'GND', ('gnd',))])

section(1260, 720, 'USB host')
symbol(1470, 780, 110, 'J7', 'USB-A socket', left=[
    (1, 'VBUS', ('wire',)), (2, 'D−', (L, 'USB_D−')), (3, 'D+', (L, 'USB_D+')), (4, 'GND', ('gnd',))])
fuse(1340, 1440, 800, 'F2', '500 mA PTC')
wire((1320, 800), (1340, 800)); pwr(1320, 800, '+5V')
note(1260, 900, ['Keyboard, mouse, USB pad or a hub.', 'PCB adds ESD diodes on all connectors.'])
# PIO-USB: 22 Ω in series from the Pico 2 W, 15 kΩ host pull-downs at the socket
for x, src, dst, rs, rp in [(1300, 'USB_DP_IO', 'USB_D+', 'R3', 'R5'), (1450, 'USB_DM_IO', 'USB_D−', 'R4', 'R6')]:
    text(x, 942, src, 11, 'middle')
    resistor(x, 948, 1000, rs, '22 Ω')
    dot(x, 1000); wire((x, 1000), (x + 40, 1000)); label(x + 40, 1000, dst, 'R')
    resistor(x, 1000, 1050, rp, '15 kΩ'); gnd(x, 1050)

# --------------------------------------------------------------- title block
tx, ty = 1290, 1080
e(f'<rect x="{tx}" y="{ty}" width="{W-12-tx}" height="{H-12-ty}" fill="none" stroke="{C_LINE}" stroke-width="1"/>')
line(tx, ty + 36, W - 12, ty + 36, C_LINE, 1)
text(tx + 10, ty + 24, 'Pico Retro Console — wiring (breadboard prototype)', 13, 'start', '#000', 'bold')
text(tx + 10, ty + 56, 'Connections only; no PCB layout. Source: SPEC.md, pin map and BOM.', 10.5, 'start', C_NOTE)
text(tx + 10, ty + 74, 'Labels with the same name are connected.', 10.5, 'start', C_NOTE)
text(tx + 10, ty + 92, 'Rev 0.1 · 2026-11-27', 10.5, 'start', C_NOTE)
e('</svg>')

open(sys.argv[1], 'w').write('\n'.join(o) + '\n')
