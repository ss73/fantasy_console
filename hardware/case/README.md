# Case brief

What a 3D-printed case for the console's PCB needs. Everything here comes from the board files in
`../console-pcb/` and the models described below. Measured values are rounded to 0.1 mm.

> **The board is not built yet.** The PCB has not been made or tested. The console runs today on a breadboard
> prototype. Connector positions could move a little before the first board is ordered, so design the
> openings as parameters that are easy to adjust.

![The board from the front](render-front.png)
![The board from the rear](render-rear.png)

## Files

| File | What it is |
| --- | --- |
| `console-board.step.zip` | The whole assembled board as one STEP file (about 12 MB unzipped): the PCB, every part, both Picos in their sockets and the HDMI socket. This is the file to design against. |
| `../console-pcb/console.kicad_pcb` | The board in KiCad 10, for anyone who wants to open it there |
| `../console-pcb/console.3dshapes/*.step` | The models made for this board: the two socketed Picos (`model_picos.py`) and the SNES sockets (`model_snes_socket.py`). `RaspberryPi_Pico_DVI_Sock_Socketed.step` is the alternative main Pico, one with a DVI Sock (see below); it isn't in the board's STEP file |
| `../console-pcb/render-*.png` | Top, angled and port-side renders |

The **Pico, Pico W and DVI Sock models are simplified**: boxes at the right sizes and heights, not detailed
models. Their outlines, holes and connector positions come from the Raspberry Pi datasheets and the
[Pico DVI Sock](https://github.com/Wren6991/Pico-DVI-Sock) board file. Small chips and buttons are placed
roughly. Raspberry Pi publishes detailed STEP files for the Pico 2 and Pico 2 W on its documentation site,
if you want more detail.

**Coordinates in this brief:** seen from above, the origin is the board's rear-left corner. x runs right
and y runs toward the front, both 0–90 mm. z is height above the board's top surface. The STEP file uses
the same corner as its origin, but with y pointing to the rear, so the front edge is at y = −90. Its z
starts at the board's underside, so add 1.6 mm to the heights here.

Regenerate everything with `scripts/build.sh case`. That needs KiCad 10.

## The board

- **Size:** 90 × 90 mm, 1.6 mm thick, with square corners.
- **Mounting:** four M3 holes (3.2 mm) at (21, 4), (36, 60), (64.8, 32) and (86.2, 86.2).
- **Underside:** no parts, but through-hole pins stick out up to 3.8 mm (the USB-A socket's legs) and
  3.0 mm (the SNES sockets and pin headers). Standoffs of 5 mm or more clear them.
- **Height:** the tallest parts are the SNES sockets, at 15.8 mm above the board's top. Allow 17 mm or more
  inside the lid (18 mm to also take a main Pico with a DVI Sock, see below). The full height list is below.

| Part | Top above the board |
| --- | --- |
| SNES sockets (left edge) | 15.8 mm |
| Pico 2 W's micro-USB | 14.7 mm |
| Header pin tips poking up through both Picos | 14.0 mm |
| The Picos' boards | 12.0 mm |
| Debug pin headers J1, J6 | 8.5 mm |
| USB-A socket | 7.7 mm |
| Electrolytic capacitors | 6.3 mm |
| HDMI socket (J4, rear) | 6.1 mm |

The Picos' height comes from the way they're mounted. Each plugs into 8.5 mm female sockets through its
own male headers, whose 2.5 mm of plastic rests on the sockets. That puts each Pico's underside at
11.0 mm. If the real build uses different sockets or headers, everything on the Picos moves up or down
by the difference.

**A main Pico with a DVI Sock** also fits, in 1×15 sockets. The Sock (1 mm) sits under the Pico's far end,
at 10.0–11.0 mm, and its own HDMI socket on top of it, at 11.0–16.9 mm, right above the board's socket.
A case that should take either needs the rear opening to cover both (see below).

## Openings

### Left edge (x = 0): the two pad ports

Two SNES controller sockets. Their faces are on the board edge, and each is 42.4 mm long and 15.8 mm tall
from the board up.

| Port | y | z |
| --- | --- | --- |
| Port 2 (J8, toward the rear) | 1.8–44.2 | 0–15.8 |
| Port 1 (J7, toward the front) | 46.3–88.7 | 0–15.8 |

Each face has one square-cornered end and one fully rounded end. Follow the outline in the STEP file and
leave room around it: an SNES plug's body is wider than the socket's slot. Port 1 can be labelled as the
first.

### Rear edge (y = 0)

| Opening | x | z | Notes |
| --- | --- | --- | --- |
| USB-C power (J3) | 28.5–37.5 | 0–3.2 | face at y = 0. Charger plugs are bulky: leave about 12 × 7 mm for the overmould |
| HDMI (J4) | 43.6–58.6 | 0–6.1 | Amphenol 10029449; its face overhangs the edge by 1 mm, to y = −1. HDMI plug overmoulds are about 21 × 11 mm |
| HDMI on a DVI Sock (only with that alternative) | 43.6–58.6 | 11.0–16.9 | face about 0.3 mm in from the edge. The height is a typical figure, not measured |

**Wi-Fi antenna.** The Pico 2 W's antenna is at its rear end, right at the board edge, around
x = 70–86, y = 0–9. Keep metal away from it: no metal parts, inserts, screws, foil or metallic paint
nearby. Plain plastic walls are fine.

### Front edge (y = 90)

| Opening | x | z | Notes |
| --- | --- | --- | --- |
| Line out, 3.5 mm jack (J5) | 19.8–28.3 | 0–5.0 | the barrel sticks out 2.5 mm past the edge, to y = 92.5 |
| microSD (J2) | 32.5–48.6 | 0–1.8 | the card goes in from the front, push-push (push to lock, push again to eject). Needs a slot and a finger recess so the card can be pushed in about 2 mm past where it stops |
| USB-A (J9), for a keyboard, pad or hub | 63.6–79.4 | 0–7.7 | face at y = 90.3 |

**System button (SW1).** A small tact switch, 5.1 × 5.1 mm and 1.5 mm tall, centred at (56.75, 85), near
the front edge. It is pressed from above, so the case needs a button that reaches down to it: a plunger
from the lid about 15 mm long, or a lever or flexure in the front wall. It opens the system menu, so it
should be easy to find and press.

### Right edge (x = 90)

Nothing. The Pico 2 W runs along this edge, from x = 68 to 89.

## Inside

- **Both Picos' micro-USB ports and BOOTSEL buttons face into the board** (the Pico 2's at y ≈ 64, the
  Pico 2 W's at y ≈ 51), so they can't be reached from outside. Firmware updates normally go over Wi-Fi.
  Recovering a Pico with BOOTSEL means opening the case, so a lid that comes off easily helps.
- **The debug headers** J1 (the main Pico's UART, at x ≈ 53–60, y ≈ 69), J6 (the I/O Pico's UART, at
  x ≈ 82–89, y ≈ 56) are for development only. They need no openings.
- **Heat:** the whole console draws a few watts at most, from USB. It needs no fan. A few vent slots over
  the Picos do no harm.
- **Power and indicator:** the board has no power switch: it runs when the charger is plugged in. It has
  no LED that can be seen from outside either.
