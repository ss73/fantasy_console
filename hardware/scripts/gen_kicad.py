#!/usr/bin/env python3
"""Generates the console's PCB schematic as a hierarchical KiCad project.

Every pin is connected through a short wire to a net label, a power symbol or a
no-connect flag; parts on different sheets meet through global labels.
"""
import copy, math, os, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sexp import Sym, dump, find, first, lib_symbol, pins, KICAD, LIBPATHS

OUT = sys.argv[1]
LIBPATHS['console'] = os.path.join(OUT, 'console.kicad_sym')        # project symbol library
PROJECT = 'console'
NS = uuid.UUID('6f1c2b1e-3c55-4a7e-9a52-2f8f7f0c0de0')
def uid(*k): return str(uuid.uuid5(NS, '/'.join(map(str, k))))
S = Sym
G = 2.54
POWER = {'GND', '+5V', '+3V3', '+3V3_IO', '+3V3A'}
POWER_LIB = {'GND': 'power:GND'}  # others use power:+5V / power:+3V3 with their value as net name
DATE = '2026-11-27'
DNP = set()          # references placed as 'do not populate'

FP = {
    'R': 'Resistor_SMD:R_0603_1608Metric', 'C': 'Capacitor_SMD:C_0603_1608Metric',
    'C0805': 'Capacitor_SMD:C_0805_2012Metric', 'CP8': 'Capacitor_SMD:CP_Elec_8x10',
    'CP10': 'Capacitor_SMD:CP_Elec_10x10.5', 'CP6': 'Capacitor_SMD:CP_Elec_6.3x7.7', 'C1206': 'Capacitor_SMD:C_1206_3216Metric',
    'CPT6': 'Capacitor_THT:CP_Radial_D6.3mm_P2.50mm', 'F1206': 'Fuse:Fuse_1206_3216Metric',
    'F1812': 'Fuse:Fuse_1812_4532Metric', 'SMA': 'Diode_SMD:D_SMA',
}
def check_fp(fp):
    if not fp or fp.startswith('console:'): return
    libname, name = fp.split(':')
    path = f'{KICAD}/footprints/{libname}.pretty/{name}.kicad_mod'
    assert os.path.exists(path), f'missing footprint {fp}'

def r2(v): return round(v, 4)

def rot(x, y, a):  # rotate a screen vector visually counter-clockwise by a degrees
    c, s = round(math.cos(math.radians(a))), round(math.sin(math.radians(a)))
    return x * c + y * s, -x * s + y * c

def effects(size=1.27, justify=None, hide=False):
    e = [S('effects'), [S('font'), [S('size'), size, size]]]
    if justify: e.append([S('justify')] + [S(j) for j in justify.split()])
    if hide: e.append([S('hide'), S('yes')])
    return e

class Sheet:
    def __init__(self, key, name, file, title, page):
        self.key, self.name, self.file, self.title, self.page = key, name, file, title, page
        self.uuid = uid('sheet', key)
        self.items, self.libids, self.labels, self.n = [], set(), [], 0
        self.dense = True

    def _id(self, *k):
        self.n += 1
        return uid(self.key, self.n, *k)

    def wire(self, x1, y1, x2, y2):
        self.items.append([S('wire'), [S('pts'), [S('xy'), r2(x1), r2(y1)], [S('xy'), r2(x2), r2(y2)]],
                           [S('stroke'), [S('width'), 0], [S('type'), S('default')]], [S('uuid'), self._id('w')]])

    def nc(self, x, y):
        self.items.append([S('no_connect'), [S('at'), r2(x), r2(y)], [S('uuid'), self._id('nc')]])

    def text(self, x, y, s, size=1.27):
        self.items.append([S('text'), s, [S('exclude_from_sim'), S('no')], [S('at'), r2(x), r2(y), 0],
                           effects(size, 'left bottom'), [S('uuid'), self._id('t')]])

    def place(self, lib_id, ref, value, fp, x, y, a=0, props_extra=None, hidden_ref=False):
        """Place a symbol; returns its definition so the caller can find pins."""
        d = lib_symbol(lib_id)
        self.libids.add(lib_id)
        check_fp(fp)
        sid = self._id('sym', ref)
        inst = [S('symbol'), [S('lib_id'), lib_id], [S('at'), r2(x), r2(y), a], [S('unit'), 1],
                [S('exclude_from_sim'), S('no')], [S('in_bom'), S('no') if ref.startswith('#') else S('yes')],
                [S('on_board'), S('no') if ref.startswith('#') else S('yes')], [S('dnp'), S('yes') if ref in DNP else S('no')],
                [S('uuid'), sid]]
        if ref.startswith('#'): inst.insert(4, [S('fields_autoplaced'), S('yes')])
        vals = {'Reference': ref, 'Value': value}
        if fp is not None: vals['Footprint'] = fp
        for p in find(d, 'property'):
            name = p[1]
            at = first(p, 'at')
            dx, dy = rot(float(at[1]), -float(at[2]), a)
            eff = copy.deepcopy(first(p, 'effects'))
            prop = [S('property'), name, vals.get(name, p[2]),
                    [S('at'), r2(x + dx), r2(y + dy), (int(float(at[3])) if len(at) > 3 else 0)], eff]
            self_hide = name not in ('Reference', 'Value') or (ref.startswith('#') and name == 'Reference')
            if self_hide and not any(isinstance(c, list) and c[0] == 'hide' for c in eff):
                eff.append([S('hide'), S('yes')])
            inst.append(prop)
        for p in pins(d, 1):
            inst.append([S('pin'), p['number'], [S('uuid'), uid(sid, 'pin', p['number'])]])
        inst.append([S('instances'), [S('project'), PROJECT,
                     [S('path'), f'/{ROOT_UUID}/{self.uuid}', [S('reference'), ref], [S('unit'), 1]]]])
        self.items.append(inst)
        return d

    def part(self, lib_id, ref, value, fp, x, y, nets, a=0, stub=G):
        """Place a part and connect every visible pin. nets maps pin number (or name) to a net,
        'NC', or None for 'leave alone' (only allowed for hidden pins)."""
        x, y = r2(x), r2(y)
        d = self.place(lib_id, ref, value, fp, x, y, a)
        seen = set()
        for p in pins(d, 1):
            px, py = rot(p['x'], -p['y'], a)
            ax, ay = r2(x + px), r2(y + py)
            if p['hidden']:
                continue
            key = p['number'] if p['number'] in nets else p['name']
            if key not in nets:
                raise KeyError(f'{ref}: pin {p["number"]} ({p["name"]}) not assigned')
            seen.add(key)
            net = nets[key]
            # outward = away from the body
            body = {0: (1, 0), 90: (0, -1), 180: (-1, 0), 270: (0, 1)}[p['rot']]
            ox, oy = rot(-body[0], -body[1], a)
            self.attach(ax, ay, ox, oy, net, stub)
        extra = set(nets) - seen
        if extra: raise KeyError(f'{ref}: unknown pins {extra}')
        return d

    def attach(self, ax, ay, ox, oy, net, stub=G):
        if net == 'NC':
            self.nc(ax, ay); return
        ex, ey = r2(ax + ox * stub), r2(ay + oy * stub)
        self.wire(ax, ay, ex, ey)
        if net in POWER and (oy != 0 or not self.dense):
            self.power(net, ex, ey, ox, oy)
        else:
            self.labels.append((net, ex, ey, ox, oy, self._id('lbl', net)))

    def power(self, net, x, y, ox=0, oy=-1, flag=False):
        lib_id = 'power:GND' if net == 'GND' else ('power:+5V' if net == '+5V' else 'power:+3V3')
        if net == 'GND':  # symbol hangs below its pin by default
            a = {(0, 1): 0, (0, -1): 180, (1, 0): 90, (-1, 0): 270}[(ox, oy)]
        else:             # symbol points up by default
            a = {(0, -1): 0, (0, 1): 180, (-1, 0): 90, (1, 0): 270}[(ox, oy)]
        POWER_COUNT[0] += 1
        self.place(lib_id, f'#PWR{POWER_COUNT[0]:03d}', net, '', x, y, a)

    def flag(self, net, x, y):
        """PWR_FLAG on a net: tells ERC that the net is driven (by a connector or passive part)."""
        POWER_COUNT[1] += 1
        self.place('power:PWR_FLAG', f'#FLG{POWER_COUNT[1]:02d}', 'PWR_FLAG', '', x, y, 0)
        self.wire(x, y, x, y + G)
        if net in POWER: self.power(net, x, y + G, 0, 1)
        else: self.labels.append((net, x, y + G, 0, 1, self._id('flag', net)))

    # two-terminal helpers: vertical (pin 1 up) or horizontal (pin 1 left)
    def two(self, lib_id, prefix, value, fp, x, y, n1, n2, horiz=False, dnp=False):
        ref = nextref(prefix)
        if dnp: DNP.add(ref)
        a = 90 if horiz else 0
        self.part(lib_id, ref, value, fp, x, y, {'1': n1, '2': n2}, a)
        return ref
    def R(self, x, y, v, n1, n2, horiz=False): return self.two('Device:R', 'R', v, FP['R'], x, y, n1, n2, horiz)
    def C(self, x, y, v, n1, n2, fp='C', horiz=False): return self.two('Device:C', 'C', v, FP[fp], x, y, n1, n2, horiz)
    def CP(self, x, y, v, n1, n2, fp='CP8', dnp=False):
        return self.two('Device:C_Polarized', 'C', v, FP[fp], x, y, n1, n2, dnp=dnp)
    def F(self, x, y, v, n1, n2, fp='F1206', horiz=True): return self.two('Device:Polyfuse', 'F', v, FP[fp], x, y, n1, n2, horiz)

POWER_COUNT = [0, 0]
REFS = {}
def nextref(prefix):
    REFS[prefix] = REFS.get(prefix, 0) + 1
    return f'{prefix}{REFS[prefix]}'

ROOT_UUID = uid('root')
sheets = []
def new_sheet(*a):
    s = Sheet(*a); sheets.append(s); return s

# ======================================================================== main
M = new_sheet('main', 'Main board', 'main.kicad_sch', 'Pico 2, microSD, system button, debug', 2)
M.text(20.32, 20.32, 'Raspberry Pi Pico 2 in two 1x20 sockets; GP12-19 drive the board\'s HDMI socket (video sheet)', 2)
M.text(20.32, 27.94, 'Or a Pico 2 with a Pico DVI Sock, in two 1x15 sockets (pins 1-15 and 26-40): video then leaves through the Sock\'s own socket\n'
       'and the board\'s HDMI socket and resistors stay unconnected. SWD is on the Pico. Pico Plus 2 fits for PSRAM.', 1.27)
pico = {'1': 'DBG_TX', '2': 'DBG_RX', '3': 'GND', '4': 'IO_RUN', '5': 'NC', '6': 'LINK_TX', '7': 'LINK_RX',
        '9': 'LINK_IRQ', '10': 'SYS_BTN', '11': 'SD_MISO', '12': 'SD_CS', '14': 'SD_SCK', '15': 'SD_MOSI',
        '16': 'TMDS_D0_P', '17': 'TMDS_D0_N', '19': 'TMDS_CK_P', '20': 'TMDS_CK_N',
        '21': 'TMDS_D2_P', '22': 'TMDS_D2_N', '24': 'TMDS_D1_P', '25': 'TMDS_D1_N',
        '26': 'SD_DET', '27': 'NC', '29': 'NC', '30': 'NC', '31': 'AUDIO_PWM_L', '32': 'AUDIO_PWM_R', '33': 'AGND',
        '34': 'NC', '35': 'NC', '36': '+3V3', '37': 'NC', '39': 'VSYS', '40': 'NC',
        'D1': 'NC', 'D3': 'NC'}
M.part('MCU_Module:RaspberryPi_Pico_Debug', nextref('U'), 'RaspberryPi_Pico_2', 'console:RaspberryPi_Pico_2_Socketed',
       127.0, 116.84, pico)
M.part('Device:NetTie_2', nextref('NT'), 'NetTie_2', 'NetTie:NetTie-2_SMD_Pad0.5mm', 175.26, 147.32,
       {'1': 'AGND', '2': 'GND'})
M.text(165.1, 142.24, 'AGND joins GND at one point', 1.27)
M.text(160.02, 165.1, 'GP2 drives the I/O controller\'s RUN pin (open-drain).\n'
       'GP20 card detect; GP26/GP27 PWM audio; GP3, GP21, GP22 free, GP28 (ADC) kept for CC sensing.\n'
       'GPIO 25 (status LED) and GPIO 23 (regulator mode, driven high for low ripple) are on the module.', 1.27)
M.part('Switch:SW_Push', nextref('SW'), 'System button', 'console:SW_TS-1187A', 45.72, 185.42,
       {'1': 'SYS_BTN', '2': 'GND'})
M.text(30.48, 175.26, 'System button (internal pull-up on GP7)', 1.27)
M.part('Connector_Generic:Conn_01x03', nextref('J'), 'Debug UART',
       'Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical', 50.8, 215.9,
       {'1': 'DBG_TX', '2': 'DBG_RX', '3': 'GND'})
M.text(30.48, 200.66, 'Debug UART header; SWD uses the debug pins through the DVI Sock', 1.27)
M.text(243.84, 50.8, 'microSD, SPI mode (generic push-push socket with card detect, TF-01A type, LCSC C91145)', 1.5)
M.part('Connector:Micro_SD_Card_Det1', nextref('J'), 'microSD TF-01A',
       'console:microSD_PushPush_TF-01A', 330.2, 104.14,
       {'1': 'SD_DAT2', '2': 'SD_CS', '3': 'SD_MOSI', '4': '+3V3', '5': 'SD_SCK', '6': 'GND', '7': 'SD_MISO',
        '8': 'SD_DAT1', '9': 'SD_DET', 'SH': 'GND'})
M.text(243.84, 172.72, 'Card detect: a switch from pin 9 to the shell (GND), its only other contact; firmware reads either polarity.', 1.27)
for i, n in enumerate(['SD_CS', 'SD_MOSI', 'SD_MISO', 'SD_DAT1', 'SD_DAT2', 'SD_DET']):
    M.R(246.38 + i * 12.7, 152.4, '47k', '+3V3', n)
M.C(330.2, 152.4, '10u', '+3V3', 'GND', fp='C0805')
M.C(342.9, 152.4, '100n', '+3V3', 'GND')

# ======================================================================= power
P = new_sheet('power', 'Power', 'power.kicad_sch', 'Power input', 3)
P.text(20.32, 20.32, 'USB-C power input (5 V only: CC pull-downs, no PD) and both Picos\' VSYS diodes', 2)
P.part('Connector:USB_C_Receptacle_PowerOnly_6P', nextref('J'), 'USB_C_Power',
       'console:USB_C_Receptacle_TYPE-C-6P', 50.8, 76.2,
       {'A9': 'VBUS_IN', 'A5': 'CC1', 'B5': 'CC2', 'A12': 'GND', 'SH': 'GND'})
P.R(88.9, 104.14, '5.1k', 'CC1', 'GND')
P.R(101.6, 104.14, '5.1k', 'CC2', 'GND')
P.F(91.44, 50.8, '1.5A hold', 'VBUS_IN', '+5V', fp='F1812')
ref = nextref('D'); P.part('Device:D_TVS', ref, 'SMAJ5.0CA', FP['SMA'], 127.0, 76.2, {'1': '+5V', '2': 'GND'}, a=270)
P.C(142.24, 76.2, '22u', '+5V', 'GND', fp='C1206')
P.text(132.08, 93.98, 'Input bulk: 3 x 22u ceramic (C3 and two more beside it); the TVS clamps hot-plug overshoot', 1.27)
ref = nextref('D'); P.part('Device:D_Schottky', ref, 'SS34', FP['SMA'], 167.64, 50.8, {'1': 'VSYS', '2': '+5V'}, a=180)
P.text(147.32, 63.5, 'To the Pico 2 VSYS; keeps its micro-USB (development) apart', 1.27)
P.flag('+5V', 116.84, 40.64)
P.flag('VSYS', 185.42, 40.64)
ref = nextref('D'); P.part('Device:D_Schottky', ref, 'SS34', FP['SMA'], 167.64, 101.6, {'1': 'IO_VSYS', '2': '+5V'}, a=180)
P.text(147.32, 114.3, 'To the Pico 2 W (I/O controller) VSYS, likewise', 1.27)
P.flag('IO_VSYS', 185.42, 91.44)

# =================================================================== video, audio
A = new_sheet('av', 'Video and audio', 'video_audio.kicad_sch', 'HDMI socket with 270 ohm series resistors; PWM audio line out', 4)
A.text(20.32, 20.32, 'Video: DVI/HDMI from HSTX on GP12-19, 270 ohm in series with each TMDS line (as on the Pico DVI Sock)', 2)
A.text(20.32, 27.94, 'Pin order as the Sock\'s: GP12/13 D0, GP14/15 clock, GP16/17 D2, GP18/19 D1 (firmware DVI_PINS_PICO_DVI_SOCK).\n'
       'HDMI pin 18 gets current-limited +5 V (some displays need it); DDC, CEC and hot-plug detect are not connected.', 1.27)
A.F(76.2, 50.8, '500mA hold', '+5V', 'HDMI_5V', fp='F1206')
A.flag('HDMI_5V', 96.52, 40.64)
hdmi = {'1': 'HDMI_D2_P', '3': 'HDMI_D2_N', '4': 'HDMI_D1_P', '6': 'HDMI_D1_N', '7': 'HDMI_D0_P', '9': 'HDMI_D0_N',
        '10': 'HDMI_CK_P', '12': 'HDMI_CK_N', '2': 'GND', '5': 'GND', '8': 'GND', '11': 'GND', '17': 'GND', 'SH': 'GND',
        '13': 'NC', '14': 'NC', '15': 'NC', '16': 'NC', '18': 'HDMI_5V', '19': 'NC'}
A.part('Connector:HDMI_A', nextref('J'), 'HDMI', 'Connector_Video:HDMI_A_Amphenol_10029449-x01xLF_Horizontal',
       200.66, 83.82, hdmi)
A.text(177.8, 124.46, 'Amphenol 10029449-111RLF (LCSC C427307)', 1.27)

A.text(20.32, 147.32, 'Audio: PWM from GP26 (left) and GP27 (right), filtered to a line out; HDMI audio needs no parts', 2)
A.text(20.32, 154.94, 'Each channel: two RC low-pass stages (about 15 kHz; the PWM carrier is 246 kHz), a DC-blocking capacitor\n'
       'and a 10k bleed to ground. About 1 V rms full scale from about 2.4k: a line out, not a headphone amplifier.', 1.27)
for k, (src, out, y) in enumerate([('AUDIO_PWM_L', 'AUDIO_L', 182.88), ('AUDIO_PWM_R', 'AUDIO_R', 223.52)]):
    n1, n2 = f'{out}_F1', f'{out}_F2'
    A.R(55.88, y, '220', src, n1, horiz=True)
    A.C(76.2, y + 10.16, '47n', n1, 'GND')
    A.R(96.52, y, '2.2k', n1, n2, horiz=True)
    A.C(116.84, y + 10.16, '4.7n', n2, 'GND')
    A.C(137.16, y, '10u', n2, out, fp='C0805', horiz=True)
    A.R(157.48, y + 10.16, '10k', out, 'GND')
A.text(50.8, 172.72, 'Placed between the main Pico\'s socket rows, by GP26/GP27, so the carrier stays on short traces', 1.27)
A.part('Connector_Audio:AudioJack3', nextref('J'), 'Line out',
       'console:Jack_3.5mm_PJ-313D_Horizontal', 223.52, 203.2,
       {'T': 'AUDIO_L', 'R': 'AUDIO_R', 'S': 'GND'}, a=180)
A.text(198.12, 228.6, 'PJ-313D SMD jack (LCSC C668608)', 1.27)

# ================================================================ I/O controller
I = new_sheet('io', 'IO controller', 'io_controller.kicad_sch', 'Pico 2 W in sockets, USB host resistors, debug UART', 5)
I.text(20.32, 20.32, 'Raspberry Pi Pico 2 W (RP2350 A4 or later): SNES pads, USB host, Bluetooth, Wi-Fi; UART link to the Pico 2', 2)
I.text(20.32, 27.94, 'Plugged into two 1x20 sockets; flashed over its own micro-USB port, updated over Wi-Fi.\n'
       'The Pico 2 can reset it through RUN (10k pull-up, so RUN stays high while the Pico 2\'s GP2 floats or\n'
       'pulls down at reset). Its 3V3 output supplies the level shifters\' low side.', 1.27)
iop = {'1': 'IO_DBG_TX', '2': 'IO_DBG_RX', '3': 'GND', '6': 'LINK_RX', '7': 'LINK_TX', '9': 'LINK_IRQ',
       '14': 'PAD_CLK_3V', '15': 'PAD_LATCH_3V', '16': 'PAD1_DATA_3V', '17': 'PAD2_DATA_3V',
       '21': 'USB_DP_IO', '22': 'USB_DM_IO', '30': 'IO_RUN', '33': 'NC', '36': '+3V3_IO',
       '39': 'IO_VSYS'}     # the other GND pins are stacked on pin 3
# AGND (33) stays open: the I/O controller uses no ADC, and the Pico joins AGND to GND on its own board
for p in ['4', '5', '10', '11', '12', '19', '20', '24', '25', '26', '27', '29', '31', '32', '34', '35', '37', '40']:
    iop[p] = 'NC'
I.part('console:RaspberryPi_Pico_2_W_Socketed', nextref('U'), 'RaspberryPi_Pico_2_W', 'console:RaspberryPi_Pico_2_W_Socketed',
       152.4, 116.84, iop)
I.text(185.42, 50.8, 'GP4 = link TX to Pico 2 GP5, GP5 = link RX from Pico 2 GP4 (3 Mbaud); GP6 data-waiting interrupt.\n'
       'GP10-13 SNES CLOCK, LATCH, DATA 1, DATA 2 (PIO). GP16/GP17 USB D+/D- (Pico-PIO-USB).\n'
       'GP23-25 and GP29 belong to the wireless chip. Antenna end at the board edge, no copper under it.', 1.27)
I.text(220.98, 116.84, 'USB host (Pico-PIO-USB): 22 ohm in series, 15k host pull-downs', 1.5)
I.R(233.68, 132.08, '22', 'USB_DP_IO', 'USB_DP', horiz=True)
I.R(233.68, 147.32, '22', 'USB_DM_IO', 'USB_DM', horiz=True)
I.R(264.16, 165.1, '15k', 'USB_DP', 'GND')
I.R(276.86, 165.1, '15k', 'USB_DM', 'GND')
I.part('Connector_Generic:Conn_01x03', nextref('J'), 'I/O debug UART',
       'Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical', 63.5, 190.5,
       {'1': 'IO_DBG_TX', '2': 'IO_DBG_RX', '3': 'GND'})
I.text(45.72, 177.8, 'I/O controller debug UART (UART0)', 1.27)

# ================================================================== pads and USB
D = new_sheet('pads', 'Pads and USB', 'pads_usb.kicad_sch', 'SNES pad ports, level shifters, USB-A host port', 6)
D.text(20.32, 20.32, 'Level shifters: I/O controller side 3.3 V, pads always at 5 V; 4.7k pull-ups both sides, pads clocked at about 20 kHz', 2)
lines = [('PAD_CLK', 'CLOCK'), ('PAD_LATCH', 'LATCH'), ('PAD1_DATA', 'DATA 1'), ('PAD2_DATA', 'DATA 2')]
for i, (n, _) in enumerate(lines):
    x = 50.8 + i * 45.72
    D.part('Transistor_FET:BSS138', nextref('Q'), 'BSS138', None, x, 71.12,
           {'1': '+3V3_IO', '2': f'{n}_3V', '3': n})
    D.R(x - 12.7, 93.98, '4.7k', '+3V3_IO', f'{n}_3V')
    D.R(x + 12.7, 55.88, '4.7k', '+5V', n)
for j, (port, data) in enumerate([('J1', 'PAD1_DATA'), ('J2', 'PAD2_DATA')]):
    y0 = 134.62 + j * 68.58
    pre = f'P{j+1}'
    for k, (src, dst) in enumerate([('PAD_CLK', f'{pre}_CLK'), ('PAD_LATCH', f'{pre}_LATCH'), (data, f'{pre}_DATA')]):
        D.R(50.8, y0 + k * 10.16, '220', src, dst, horiz=True)
    D.part('Power_Protection:SRV05-4', nextref('U'), 'SRV05-4', None, 101.6, y0 + 10.16,
           {'1': f'{pre}_CLK', '3': f'{pre}_LATCH', '4': f'{pre}_DATA', '6': 'NC', '5': '+5V', '2': 'GND'})
    D.part('Connector_Generic:Conn_01x07', nextref('J'), f'SNES pad port {j+1}', 'console:SNES_Controller_Socket_RightAngle', 160.02, y0 + 10.16,
           {'1': '+5V', '2': f'{pre}_CLK', '3': f'{pre}_LATCH', '4': f'{pre}_DATA', '5': 'NC', '6': 'NC', '7': 'GND'})
D.text(30.48, 124.46, 'SNES sockets (5 V): 1 +5V, 2 CLOCK, 3 LATCH, 4 DATA, 7 GND; series resistors and ESD at each socket.\n'
       'Footprint console:SNES_Controller_Socket_RightAngle (project library); pin row from the raphnet-tech socket drawing.', 1.27)
D.text(220.98, 124.46, 'USB-A host port (keyboard, mouse, USB pads or a hub)', 1.5)
D.F(246.38, 147.32, '500mA hold', '+5V', 'USB_VBUS')
D.flag('USB_VBUS', 287.02, 137.16)
D.C(271.78, 172.72, '22u', 'USB_VBUS', 'GND', fp='C1206')
D.text(259.08, 160.02, 'USB-A VBUS: 3 x 22u (C10 and two more below)', 1.27)
D.part('Power_Protection:SRV05-4', nextref('U'), 'SRV05-4', None, 254.0, 205.74,
       {'1': 'USB_DP', '6': 'USB_DP', '3': 'USB_DM', '4': 'USB_DM', '5': '+5V', '2': 'GND'})
D.text(231.14, 223.52, 'Same ESD array as the pad ports; two channels on each USB line', 1.27)
D.part('Connector:USB_A', nextref('J'), 'USB_A', 'Connector_USB:USB_A_Molex_67643_Horizontal', 325.12, 177.8,
       {'1': 'USB_VBUS', '2': 'USB_DM', '3': 'USB_DP', '4': 'GND', 'Shield': 'GND'}, a=0)

# Extra bulk capacitors, created last so every earlier reference stays as it was (the board layout uses them):
# the USB-C input and the USB-A VBUS each have three 22 uF 1206 ceramics instead of one electrolytic.
for k in range(2):
    P.C(154.94 + k * 12.7, 76.2, '22u', '+5V', 'GND', fp='C1206')
for k in range(2):
    D.C(284.48 + k * 12.7, 172.72, '22u', 'USB_VBUS', 'GND', fp='C1206')
# Optional through-hole electrolytics (not assembled): fit one by hand if plugging in a live charger rings the
# ceramic-only input, or if a device misbehaves when plugged into USB-A. Its internal resistance damps the ringing.
P.CP(180.34, 76.2, '100-470u opt', '+5V', 'GND', fp='CPT6', dnp=True)
P.text(172.72, 93.98, 'Optional, not assembled: 6.3 mm radial electrolytic, 10 V or more', 1.27)
D.CP(309.88, 172.72, '100-470u opt', 'USB_VBUS', 'GND', fp='CPT6', dnp=True)
D.text(302.26, 190.5, 'Optional, not assembled: 6.3 mm radial electrolytic, 10 V or more', 1.27)

# RUN's pull-up, added last so the other references keep their numbers
I.R(203.2, 165.1, '10k', '+3V3_IO', 'IO_RUN')
I.text(193.04, 177.8, 'RUN pull-up', 1.27)

# the HDMI socket's series resistors (numbered last, after R33, so the other parts keep their references)
for k, pair in enumerate(['D0', 'CK', 'D2', 'D1']):
    for j, pol in enumerate('PN'):
        A.R(134.62, 50.8 + (2 * k + j) * 10.16, '270', f'TMDS_{pair}_{pol}', f'HDMI_{pair}_{pol}', horiz=True)

# ======================================================================= output
def label_items(sheet, global_nets):
    out = []
    for net, x, y, ox, oy, lid in sheet.labels:
        angle, just = {(1, 0): (0, 'left'), (-1, 0): (180, 'right'), (0, -1): (90, 'left'), (0, 1): (270, 'right')}[(ox, oy)]
        if net in global_nets:
            out.append([S('global_label'), net, [S('shape'), S('bidirectional')], [S('at'), x, y, angle],
                        [S('fields_autoplaced'), S('yes')], effects(1.27, just), [S('uuid'), lid],
                        [S('property'), 'Intersheetrefs', '${INTERSHEET_REFS}', [S('at'), x, y, 0],
                         effects(1.27, just, hide=True)]])
        else:
            out.append([S('label'), net, [S('at'), x, y, angle],
                        effects(1.27, just + ' bottom'), [S('uuid'), lid]])
    return out

def title_block(title, page_comment):
    return [S('title_block'), [S('title'), title], [S('date'), DATE], [S('rev'), '0.1'],
            [S('company'), 'Pico Retro Console'],
            [S('comment'), 1, 'Not yet verified on hardware; may need updating after breadboard testing'],
            [S('comment'), 2, page_comment]]

def header(u, paper, title, comment):
    return [S('kicad_sch'), [S('version'), 20250114], [S('generator'), 'eeschema'], [S('generator_version'), '9.0'],
            [S('uuid'), u], [S('paper'), paper], title_block(title, comment)]

nets_by_sheet = {}
for s in sheets:
    for l in s.labels: nets_by_sheet.setdefault(l[0], set()).add(s.key)
global_nets = set(nets_by_sheet)
singles = sorted(n for n, ss in nets_by_sheet.items()
                 if sum(1 for s in sheets for l in s.labels if l[0] == n) < 2)
if singles: print('WARNING nets with one label only:', singles)

os.makedirs(OUT, exist_ok=True)
for s in sheets:
    doc = header(s.uuid if False else uid('file', s.key), 'A3', s.title, s.name)
    doc.append([S('lib_symbols')] + [lib_symbol(l) for l in sorted(s.libids)])
    doc += s.items + label_items(s, global_nets)
    doc.append([S('embedded_fonts'), S('no')])
    open(os.path.join(OUT, s.file), 'w', encoding='utf-8').write(dump(doc) + '\n')

root = header(ROOT_UUID, 'A4', 'Pico Retro Console - PCB', 'Hierarchy')
root.append([S('lib_symbols')])
root.append([S('text'), 'Not yet verified on hardware. This design may need updating once\nbreadboard testing is complete (see SPEC.md, PCB version).', [S('exclude_from_sim'), S('no')], [S('at'), 25.4, 30.48, 0],
             effects(2, 'left bottom'), [S('uuid'), uid('root', 'note')]])
for i, s in enumerate(sheets):
    x, y = 25.4 + (i % 3) * 88.9, 63.5 + (i // 3) * 50.8
    w, h = 63.5, 25.4
    root.append([S('sheet'), [S('at'), x, y], [S('size'), w, h], [S('exclude_from_sim'), S('no')],
                 [S('in_bom'), S('yes')], [S('on_board'), S('yes')], [S('dnp'), S('no')],
                 [S('fields_autoplaced'), S('yes')], [S('stroke'), [S('width'), 0.1524], [S('type'), S('solid')]],
                 [S('fill'), [S('color'), 0, 0, 0, 0.0]], [S('uuid'), s.uuid],
                 [S('property'), 'Sheetname', s.name, [S('at'), x, r2(y - 0.7116), 0], effects(1.27, 'left bottom')],
                 [S('property'), 'Sheetfile', s.file, [S('at'), x, r2(y + h + 0.5846), 0], effects(1.27, 'left top')],
                 [S('instances'), [S('project'), PROJECT, [S('path'), f'/{ROOT_UUID}', [S('page'), str(s.page)]]]]])
root.append([S('sheet_instances'), [S('path'), '/', [S('page'), '1']]])
root.append([S('embedded_fonts'), S('no')])
open(os.path.join(OUT, f'{PROJECT}.kicad_sch'), 'w', encoding='utf-8').write(dump(root) + '\n')
print('wrote', len(sheets) + 1, 'sheets;', sum(REFS.values()), 'parts')
