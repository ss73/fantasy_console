# Hardware

> **Not yet verified.** The PCB design has not been tested on hardware and may
> need updating once breadboard testing is complete.

| Path | Contents |
| --- | --- |
| [`../schematic.svg`](../schematic.svg) | Breadboard prototype wiring: the modules and how they connect |
| `console-pcb/` | KiCad 10 project: PCB schematic and board |
| [`case/`](case/README.md) | Brief for a 3D-printed case: the assembled board as a STEP file, openings, heights |
| `scripts/` | The generators that produce everything above (see Regenerating) |

## Board placement suggestion

`console-pcb/console.kicad_pcb` is a 90 × 90 mm two-layer board, placed and
autorouted with Freerouting. `render-top.png`, `render-angle.png` and
`render-ports.png` (from the pad ports' side) are 3D renders of it.

Every connection is routed, and the design rules check finds only
silkscreen warnings.

The autorouter did not route GND. Every SMD ground pad has its own via, and
stitching vias tie the top and bottom ground planes together.

- **Left edge:** both SNES ports (right-angle sockets, their faces on the
  board edge), port 1 toward the front.
- **Rear right corner:** the Pico 2 W I/O controller in two 1×20 sockets, its
  antenna end on the rear edge over a copper keep-out.
- **Main Pico 2:** right beside it, so the UART link and RUN line are short.
  It plugs into two 1×20 sockets, and its GP12–19 end drives the board's own
  HDMI socket (J4) on the rear edge, through a 270 Ω resistor in each TMDS line
  (R34–R41), with the same pin order as the Pico DVI Sock. The pairs are routed
  by script and locked before the autorouter runs: on the top layer, over an
  unbroken ground plane (no bottom tracks are allowed under them), with the
  socket's ground pins tied to vias behind them, as on the Sock. HDMI pin 18
  gets +5 V through F2. Both Picos' micro-USB ports (development only) face
  into the board.
- **Or a Pico 2 with a DVI Sock:** fit two 1×15 sockets (pins 1–15 and 26–40)
  instead. The Sock then sits 10 mm up, over the board's HDMI socket, with
  its own socket above it. Use the Sock's socket; the board's socket and
  resistors are left unconnected. Never fit 1×20 sockets under a Pico with a
  Sock, or pins 16–25 would drive both.
- **Rear edge, left of the Pico:** USB-C power, aligned to its footprint's
  board-edge line.
- **Front edge, left to right:** line out, the microSD socket (card in from
  the front), the system button and USB-A.
- **Under the plugged-in boards:** the audio filters sit between the main
  Pico's socket rows, next to GP26 and GP27, so the PWM carrier stays on short
  traces; the level shifters and the USB series resistors
  sit between the I/O Pico's rows. These are all low surface-mount parts.
  Standard 8.5 mm female headers leave plenty of room, but avoid low-profile
  sockets. The footprints keep only their socket rows, the antenna area and
  so other low parts can go under them too.
- **Support parts:** next to the chips they serve.

There are four M3 mounting holes (one between the two Picos) and ground planes on both layers. The design
rules use 0.25 mm signal tracks and 0.8 mm power tracks.

## The PCB schematic

Open `console-pcb/console.kicad_pro` in KiCad 10 or later. The root sheet
holds five sheets:

| Sheet | Contents |
| --- | --- |
| Main board | Pico 2 (socketed), microSD socket with pull-ups and card detect, system button, debug UART header |
| Power | USB-C power input (CC pull-downs, PTC fuse, TVS, 3 × 22 µF ceramic bulk capacitors, room for an optional electrolytic), a Schottky diode into each Pico's VSYS |
| Video and audio | HDMI socket (Amphenol 10029449-111RLF, LCSC C427307) with 270 Ω in series with each TMDS line and fused +5 V on pin 18; PWM audio from GP26/GP27 through two-stage RC filters, DC-blocking capacitors and 10k bleeds to the line-out jack (HDMI audio needs no parts) |
| IO controller | Pico 2 W (socketed, RUN driven by the main Pico, with a 10 kΩ pull-up so it stays high while the main Pico's GP2 floats or pulls down at reset), 22 Ω series resistors and 15 kΩ pull-downs for the PIO-USB host, its debug UART header |
| Pads and USB | Four BSS138 level shifters, SNES sockets with series resistors and ESD, USB-A port with PTC fuse, 3 × 22 µF (room for an optional electrolytic) and ESD |

Every connection is made with net labels, so a net's name says where it goes
(for example `LINK_TX` joins the main Pico's GP4 and the I/O Pico's GP5). The
electrical rules check passes with no violations or warnings. The parts come
from KiCad's standard libraries, except the project's own:

- **Footprints (`console.pretty`):**
  - the SNES sockets;
  - `RaspberryPi_Pico_2_Socketed`: 40 socket pins for the main Pico, with a DVI Sock's outline on the fab layer and silkscreen ticks where 1×15 sockets end;
  - `RaspberryPi_Pico_2_W_Socketed`: 40 socket pins and the antenna area, taken from KiCad's `Module:RaspberryPi_Pico_W_SMD`;
  - `microSD_PushPush_TF-01A`: a generic push-push socket with card detect (Hroparts TF-01A, LCSC C91145), with pads from the LCSC/EasyEDA footprint;
  - `Jack_3.5mm_PJ-313D_Horizontal`: the SMD line-out jack (PJ-313D, LCSC C668608), pin names matching KiCad's `AudioJack3` symbol;
  - `USB_C_Receptacle_TYPE-C-6P`: the SMD power-only USB-C socket (TYPE-C 6P, LCSC C456012), with plated shell tabs;
  - `SW_TS-1187A`: the 5.1 mm SMD system button (XKB TS-1187A-B-A-B, LCSC C318884).

  The last three come from `fp_smd_parts.py`, with pads from the LCSC/EasyEDA footprints checked against the datasheets.
- **3D models (`console.3dshapes`):** the TF-01A socket, the jack, the USB-C socket, the button and the 1812 input fuse (KiCad names a model for that footprint but doesn't ship it) (the LCSC/EasyEDA STEP models, gzipped, with their offsets corrected in the footprints) and a simple model of the right-angle SNES socket (modelled on the usual console port; housing depth estimated). The Picos have no model on purpose, so the renders show the parts underneath them.
- **Symbol (`console.kicad_sym`):** `RaspberryPi_Pico_2_W_Socketed` is KiCad's Pico W symbol with pin 3 (GND) made passive like its other GND pins. With two Picos on one board, the stock symbol puts two power outputs on GND and fails the electrical rules check.

## Regenerating

The schematic, the project footprints and symbol, the board and the wiring
diagram are all generated; edit the scripts rather than the files they write.

```sh
hardware/scripts/build.sh            # footprints, symbol, schematic (+ ERC), schematic.svg
FREEROUTING=/path/to/freerouting-1.9.0.jar hardware/scripts/build.sh board
                                     # also place, autoroute, check and render the board
```

It needs KiCad 10 (set `KICAD_APP` if it isn't in `~/Applications`), and for
`board` Java 17+ and [Freerouting 1.9.0](https://github.com/freerouting/freerouting/releases).
Work files go to `hardware/build/` (not committed); the design rules report is
`hardware/build/drc.rpt`. Freerouting runs with its window open and its result
varies between runs: if the report shows unconnected items or errors, run
`board` again or nudge a part in `place_pcb.py`.

| Script | Writes |
| --- | --- |
| `sexp.py` | Shared: a small S-expression reader and writer for KiCad files |
| `gen_kicad.py` | The hierarchical schematic (every connection as a net label) |
| `gen_symlib.py` | `console.kicad_sym` (the socketed Pico 2 W symbol) |
| `fp_*.py` | The project footprints in `console.pretty` |
| `place_pcb.py` | Board outline, part placement, mounting holes, ground planes and the antenna keep-out (KiCad's Python) |
| `route_pcb.py` | Design rules, ground fanout and Freerouting export (`rules`); import, stitching vias and island fixes (`finish`) |
| `gndgroups.py` | Reports ground copper not joined to the main plane |
| `model_snes_socket.py` | A simple 3D model of the right-angle SNES socket |
| `vrml.py` | Shared: writes the simple models as VRML that KiCad renders |
| `refresh_models.py` | Updates the board's 3D models from the footprints, without moving or rerouting anything |
| `gen_wiring_svg.py` | `../schematic.svg`, the breadboard wiring diagram |
| `fab.py` | The order package in `fab/` (run as `build.sh fab`) |

## Ordering boards

`fab/` holds an order package for JLCPCB (other fabs take the same files),
regenerated from the current board with `hardware/scripts/build.sh fab`:

| File | Use |
| --- | --- |
| `console-gerbers.zip` | Gerbers and drill file: upload it for the bare board (2 layers, 1.6 mm, standard 0.25 mm tracks, 0.2 mm clearance, 0.3 mm vias) |
| `console-bom.csv` | Assembly BOM with LCSC part numbers |
| `console-cpl.csv` | Assembly placement file |

The assembler places every surface-mount part (including the line-out jack,
the USB-C socket and the system button) plus the through-hole USB-A socket.
Seven BOM lines are JLC extended parts, each with a small setup fee: the two
PTC fuses, the microSD socket, the jack, both USB sockets and the HDMI socket.
The rest are basic or preferred parts, with no fee. These are soldered by hand:
the two SNES sockets, the Picos' female headers (2 × 1×20 each, or 2 × 1×15
for a main Pico with a DVI Sock) and the two pin headers (J1, J6).

C15 (input) and C16 (USB-A) are optional 6.3 mm radial electrolytics, 2.5 mm
lead spacing, 100–470 µF at 10 V or more. They are marked do-not-populate and
left out of the order. Both 5 V rails rely on ceramics alone. Fit C15 if
plugging in a live charger rings the input well above 5.5 V on a scope (the
Picos' VSYS limit, less their Schottky diodes' drop). Fit C16 if a USB device resets when plugged in, or drops off while in use: on the breadboard, with no bulk capacitance at the USB-A socket, a wired keyboard dropped off the bus while typing until a 470 µF capacitor went across VBUS, and the board's three 22 µF ceramics are the same kind of fix, if smaller. Fitting it is cheap insurance. The LCSC numbers are in `jlc_parts.csv`, chosen on 2026-11-28 from JLC's
catalogue, preferring basic parts and genuine TI and ST chips; stock changes,
so check it when ordering. Check the rotations and the through-hole parts'
positions in JLC's placement preview before confirming: `fab.py` applies the
usual KiCad-to-JLC rotation corrections, but they are worth a look.

Not on this board: the Pico 2 and the Pico 2 W (RP2350 A4 or later). A
[Pico DVI Sock](https://github.com/Wren6991/Pico-DVI-Sock) is not needed, but a
Pico 2 that already has one fits (see above).

The HDMI footprint is KiCad's `HDMI_A_Amphenol_10029449-x01xLF_Horizontal`. The
ordered -111RLF has the same pads, but its drawing puts the two rows of shell
legs 4.95 mm apart rather than 4.90; the 1.0 mm legs sit in 1.3 mm holes, so the
difference is within their play. Its face overhangs the rear edge by 1 mm, as
the drawing intends for a panel cut-out.

Still open:

- The SNES sockets use `console:SNES_Controller_Socket_RightAngle`.
  - Its pin row comes from [raphnet-tech's drawing](https://www.raphnet-tech.com/products/snes_controller_connector/snes_connector_drawing.png) of their upright socket: seven pins in one row at 0, 4, 8, 12, 18.5, 22.5 and 26.5 mm, 1.25 mm holes, pin 1 (+5 V) at the square pad.
  - Seen from the front, pins 1–4 sit at the flat end on the left.
  - The 15 mm from the pin row to the socket face matches the bought sockets (measured from photos against the pin spacing, to about ±0.5 mm), so the flange face lands on the board edge.
  - The library also keeps the upright socket as `console:SNES_Controller_Socket_Vertical`.
- Check the TF-01A footprint and its card-detect polarity (firmware reads either) against a real socket before ordering.
- Order Pico 2 W boards with the RP2350 A4 stepping. On A2, erratum E9 defeats the USB host's 15 kΩ pull-downs.
- Part choices (regulators, ESD arrays, fuses, connectors) are proposals to check for price and availability.
- The child sheets are saved in the KiCad 9 file format; KiCad 10 upgrades them the first time they are saved.
