# Hardware

> **Not yet verified.** The PCB design has not been tested on hardware and may
> need updating once breadboard testing is complete.

| Path | Contents |
| --- | --- |
| [`../schematic.svg`](../schematic.svg) | Breadboard prototype wiring: the modules and how they connect |
| `console-pcb/` | KiCad 10 project: PCB schematic and board |

## Board placement suggestion

`console-pcb/console.kicad_pcb` is a 90 × 90 mm two-layer board, placed and
autorouted with Freerouting. `render-top.png` and `render-angle.png` are 3D
renders of it.

Every connection is routed, and the design rules check finds only
silkscreen warnings.

The autorouter did not route GND. Every SMD ground pad has its own via, and
stitching vias tie the top and bottom ground planes together.

- **Left edge:** both SNES ports (right-angle sockets, their faces on the
  board edge), port 1 toward the front.
- **Rear right corner:** the ESP32-S3-DevKitC-1 in two 1×22 sockets, its
  antenna tip on the rear edge over a copper keep-out.
- **Pico 2 with the DVI Sock:** right beside the ESP, plugged into two 1×15
  sockets (pins 1–15 and 26–40), so the UART link and the EN and boot lines
  are under 50 mm. The Sock's HDMI socket faces the rear edge, and the board
  has nothing underneath the Sock. The Pico's micro-USB (development only)
  faces into the board. SWD goes through the Sock's debug pins, and J4 offers
  fused +5 V for the Sock's optional HDMI 5 V header.
- **Rear edge, left of the Pico:** USB-C power, aligned to its footprint's
  board-edge line.
- **Front edge, left to right:** line out, the microSD socket (card in from
  the front), the system button and USB-A, which sits below the ESP's USB
  pins.
- **Under the plugged-in boards:** the DAC sits between the Pico's socket
  rows, next to its I2S pins, and the level shifters, the USB ESD array and
  the USB fuse sit under the DevKit. These are all low surface-mount parts.
  Standard 8.5 mm female headers leave plenty of room, but avoid low-profile
  sockets. The two footprints keep only their socket rows (and the Sock) as
  courtyard, so other low parts can go under them too.
- **Support parts:** next to the chips they serve.

There are four M3 mounting holes and ground planes on both layers. The design
rules use 0.25 mm signal tracks and 0.8 mm power tracks.

## The PCB schematic

Open `console-pcb/console.kicad_pro` in KiCad 10 or later. The root sheet
holds five sheets:

| Sheet | Contents |
| --- | --- |
| Main board | Pico 2 + DVI Sock (socketed), microSD socket with pull-ups and card detect, system button, debug UART header |
| Power | USB-C power input (CC pull-downs, PTC fuse, TVS, bulk capacitor, Schottky to VSYS), low-noise LDO for the DAC |
| Video and audio | Fused +5 V header for the DVI Sock; PCM5102A with its capacitors, RC output filter and line-out jack |
| IO controller | ESP32-S3-DevKitC-1 (N16R8) in two 1×22 sockets |
| Pads and USB | Four BSS138 level shifters, SNES sockets with series resistors and ESD, USB-A port with PTC fuse and ESD |

Every connection is made with net labels, so a net's name says where it goes
(for example `LINK_TX` joins Pico GP4 and ESP IO18). The electrical rules check
passes with no violations. The parts come from KiCad's standard libraries,
except the footprints in the project's own `console.pretty`: the SNES
sockets, `RaspberryPi_Pico_DVI_Sock_Socketed` (the Pico's socket pins plus the
Sock's outline) and `ESP32-S3-DevKitC-1_Socketed` (from
[Espressif's PCB drawing](https://dl.espressif.com/dl/PCB_ESP32-S3-DevKitC-1_V1_20210312CB.pdf)).
In the schematic the DevKit is a 2×22 connector: odd pins are its J1 row,
even pins its J3 row.

Still open:

- The SNES sockets use `console:SNES_Controller_Socket_RightAngle` from the
  project library `console-pcb/console.pretty`. Its pin row comes from
  [raphnet-tech's drawing](https://www.raphnet-tech.com/products/snes_controller_connector/snes_connector_drawing.png)
  of their upright socket: seven pins in one row at 0, 4, 8, 12, 18.5, 22.5
  and 26.5 mm, 1.25 mm holes, pin 1 (+5 V) at the square pad. Seen from the
  front, pins 1–4 sit at the flat end on the left. The 15 mm from the pin row
  to the socket face is an estimate. Measure a real socket and adjust it
  before ordering boards. The library also keeps the upright socket as
  `console:SNES_Controller_Socket_Vertical`.
- Part choices (regulators, ESD arrays, fuses, connectors) are proposals to
  check for price and availability.
- The child sheets are saved in the KiCad 9 file format; KiCad 10 upgrades
  them the first time they are saved.
