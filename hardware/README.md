# Hardware

> **Not yet verified.** The PCB design has not been tested on hardware and may
> need updating once breadboard testing is complete.

| Path | Contents |
| --- | --- |
| [`../schematic.svg`](../schematic.svg) | Breadboard prototype wiring: the modules and how they connect |
| `console-pcb/` | KiCad 10 project: PCB schematic and board |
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
- **Pico 2 with the DVI Sock:** right beside it, plugged into two 1×15
  sockets (pins 1–15 and 26–40), so the UART link and RUN line are short. The Sock's HDMI socket faces the rear edge, and the board has nothing
  underneath the Sock. Both Picos' micro-USB ports (development only) face
  into the board. The main Pico's SWD goes through the Sock's debug pins, and
  J4 offers fused +5 V for the Sock's optional HDMI 5 V header.
- **Rear edge, left of the Pico:** USB-C power, aligned to its footprint's
  board-edge line.
- **Front edge, left to right:** line out, the microSD socket (card in from
  the front), the system button and USB-A.
- **Under the plugged-in boards:** the DAC sits between the main Pico's socket
  rows, next to its I2S pins; the level shifters and the USB series resistors
  sit between the I/O Pico's rows. These are all low surface-mount parts.
  Standard 8.5 mm female headers leave plenty of room, but avoid low-profile
  sockets. The footprints keep only their socket rows, the antenna area and
  the Sock as courtyard, so other low parts can go under them too.
- **Support parts:** next to the chips they serve.

There are four M3 mounting holes and ground planes on both layers. The design
rules use 0.25 mm signal tracks and 0.8 mm power tracks.

## The PCB schematic

Open `console-pcb/console.kicad_pro` in KiCad 10 or later. The root sheet
holds five sheets:

| Sheet | Contents |
| --- | --- |
| Main board | Pico 2 + DVI Sock (socketed), microSD socket with pull-ups and card detect, system button, debug UART header |
| Power | USB-C power input (CC pull-downs, PTC fuse, TVS, bulk capacitor), a Schottky diode into each Pico's VSYS, low-noise LDO for the DAC |
| Video and audio | Fused +5 V header for the DVI Sock; PCM5102A with its capacitors, RC output filter and line-out jack |
| IO controller | Pico 2 W (socketed, RUN driven by the main Pico), 22 Ω series resistors and 15 kΩ pull-downs for the PIO-USB host, its debug UART header |
| Pads and USB | Four BSS138 level shifters, SNES sockets with series resistors and ESD, USB-A port with PTC fuse and ESD |

Every connection is made with net labels, so a net's name says where it goes
(for example `LINK_TX` joins the main Pico's GP4 and the I/O Pico's GP5). The
electrical rules check passes with no violations or warnings. The parts come
from KiCad's standard libraries, except the project's own:

- **Footprints (`console.pretty`):**
  - the SNES sockets;
  - `RaspberryPi_Pico_DVI_Sock_Socketed`: the main Pico's socket pins plus the Sock's outline;
  - `RaspberryPi_Pico_2_W_Socketed`: 40 socket pins and the antenna area, taken from KiCad's `Module:RaspberryPi_Pico_W_SMD`;
  - `microSD_PushPush_TF-01A`: a generic push-push socket with card detect (Hroparts TF-01A, LCSC C91145), with pads from the LCSC/EasyEDA footprint.
- **3D models (`console.3dshapes`):** the TF-01A socket (the LCSC/EasyEDA STEP model, gzipped) and simple models of the SJ1-3513N line-out jack (drawn from its datasheet) and the right-angle SNES sockets (modelled on the usual console port; housing depth estimated). The Picos have no model on purpose, so the renders show the parts underneath them.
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
| `model_jack_sj1_3513n.py` | A simple 3D model of the line-out jack from its datasheet (KiCad names one it doesn't ship) |
| `model_snes_socket.py` | A simple 3D model of the right-angle SNES socket |
| `vrml.py` | Shared: writes the simple models as VRML that KiCad renders |
| `refresh_models.py` | Updates the board's 3D models from the footprints, without moving or rerouting anything |
| `gen_wiring_svg.py` | `../schematic.svg`, the breadboard wiring diagram |

Still open:

- The SNES sockets use `console:SNES_Controller_Socket_RightAngle`.
  - Its pin row comes from [raphnet-tech's drawing](https://www.raphnet-tech.com/products/snes_controller_connector/snes_connector_drawing.png) of their upright socket: seven pins in one row at 0, 4, 8, 12, 18.5, 22.5 and 26.5 mm, 1.25 mm holes, pin 1 (+5 V) at the square pad.
  - Seen from the front, pins 1–4 sit at the flat end on the left.
  - The 15 mm from the pin row to the socket face is an estimate. Measure a real socket and adjust it before ordering boards.
  - The library also keeps the upright socket as `console:SNES_Controller_Socket_Vertical`.
- Check the TF-01A footprint and its card-detect polarity (firmware reads either) against a real socket before ordering.
- Order Pico 2 W boards with the RP2350 A4 stepping. On A2, erratum E9 defeats the USB host's 15 kΩ pull-downs.
- Part choices (regulators, ESD arrays, fuses, connectors) are proposals to check for price and availability.
- The child sheets are saved in the KiCad 9 file format; KiCad 10 upgrades them the first time they are saved.
