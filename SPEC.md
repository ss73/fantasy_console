# Pico Retro Console — Technical Specification

Draft, November 2026

**Contents**

1. [Overview](#overview)
2. [Hardware platform](#hardware-platform)
3. [System architecture](#system-architecture)
4. [CPU and memory map](#cpu-and-memory-map)
5. [BASIC](#basic)
6. [Video (VDP)](#video-vdp)
7. [Blitter](#blitter)
8. [Audio (APU)](#audio-apu)
9. [Math and matrix coprocessor (MXU)](#math-and-matrix-coprocessor-mxu)
10. [Input](#input)
11. [I/O controller](#io-controller)
12. [Networking](#networking)
13. [System menu and firmware updates](#system-menu-and-firmware-updates)
14. [Storage and cartridge format](#storage-and-cartridge-format)
15. [Lua personality and RAM budget](#lua-personality-and-ram-budget)
16. [Pin map and bill of materials](#pin-map-and-bill-of-materials)
17. [Toolchain and roadmap](#toolchain-and-roadmap)
18. [Emulator v0 decisions](#emulator-v0-decisions)
19. [Open decisions](#open-decisions)
20. [Sources](#sources)
21. [Appendix: Register map](#appendix-register-map)

## Overview

The console is a fantasy 8-bit computer on a Raspberry Pi Pico 2: an emulated 65C02 at 8 MHz with banked memory drives a set of memory-mapped virtual chips — a video processor with layers, sprites and a blitter, a 6-voice sound chip, and a math/matrix coprocessor — while a second board, a Pico 2 W I/O controller, handles SNES pads, USB and Bluetooth input, and Wi-Fi. A cart can instead select a Lua personality that drives exactly the same chips.

The model is the Commodore 64 and Commander X16 school of design: you program registers, not an API. Everything is a proposed default; open choices are listed at the end, and the RP2350, Pico 2 W and library facts that were checked are listed under Sources.

**Design goals**

- **Close to the metal.** Programs talk to hardware through a 256-byte I/O page; there is no hidden OS between the code and the chips.
- **Better than a VIC-II, still 8-bit in spirit.** 320×240, 256 colours, two scrolling layers, 128 sprites, a blitter, raster interrupts.
- **One machine, two personalities.** A 65C02 for assembly, C (cc65, llvm-mos) and Microsoft BASIC at power-on; Lua for fast prototyping. Same chips, same register map.
- **Deterministic.** The CPU, blitter and coprocessor run on a fixed cycle cost model, so a program behaves identically on every unit and in the desktop emulator.
- **Cheap and buildable.** Off-the-shelf modules, HDMI out with sound, USB power, no audio chip.

**Non-goals for v1**

- Cycle-exact emulation of any real machine, or running existing C64 or X16 software.
- An on-device code editor.

## Hardware platform

The target is the Pico 2 (RP2350), not the original Pico (RP2040): its HSTX peripheral drives DVI almost for free, and its 520 KB of SRAM fits a double-buffered 320×240 screen plus a usable Lua heap.

| Property | Pico (RP2040) | Pico 2 (RP2350) — chosen |
| --- | --- | --- |
| CPU | 2× Cortex-M0+, 133 MHz | 2× Cortex-M33 (or Hazard3 RISC-V), 150 MHz |
| Floating point | Software only | Single-precision FPU per core |
| SRAM | 264 KB | 520 KB |
| On-board flash | 2 MB | 4 MB |
| PIO | 2 blocks, 8 state machines | 3 blocks, 12 state machines |
| DVI output | PIO + heavy CPU (PicoDVI) | HSTX peripheral, hardware TMDS encode |

**Clocking.** The 65C02 interpreter needs roughly 18 host cycles per emulated cycle to hold 8 MHz. Stock 150 MHz may be enough; the plan assumes a 252 MHz overclock (a multiple of the 25.2 MHz DVI pixel clock, widely used in Pico DVI projects) and will be confirmed by benchmark at milestone 2.

**Optional PSRAM.** Boards such as the Pimoroni Pico Plus 2 add 8 MB PSRAM on the QSPI bus. v1 does not depend on it; if present, it can hold larger carts, sample banks, or a bigger Lua heap.

**Power.** The console has its own USB-C power socket; the Pico 2's micro-USB port is used only for development, so reflashing or swapping a debug cable never restarts the console.

- **Input.** A USB-C socket with 5.1 kΩ pull-downs on CC1 and CC2, which makes any USB-C charger supply 5 V without a negotiation chip, followed by a polyfuse, a TVS diode, three 22 µF ceramic bulk capacitors for the radio's transmit current spikes (the TVS also clamps the overshoot a ceramic-only input can ring up to when a charger is plugged in), and an optional power switch and LED.
- **Distribution.** The 5 V rail feeds each Pico's VSYS through its own Schottky diode, the USB-A socket through its 500 mA polyfuse, and the SNES pads.
- **Budget.** Worst case about 1 A in short peaks: Wi-Fi transmit bursts on the I/O controller plus up to 500 mA for a device on the USB-A port. The charger must offer at least 1.5 A; 3 A is recommended and is what most phone chargers advertise.
- **Why not a Pico's own port.** Its micro-USB connector and on-board diode are sized for that Pico alone, not for the whole console and a USB device as well.
- **Cables during development.** Either Pico's micro-USB can stay connected with USB-C power on: each Pico has a diode from its VBUS to VSYS and the console's supply reaches VSYS through another, so the supplies stay apart, as the Pico datasheet recommends for powering through VSYS.
- **Later option.** Reading the CC voltage on an ADC pin would let the console warn about a charger offering only 500 mA. GPIO 28, an ADC pin, is left free for it; not in v1.

## System architecture

The firmware is a set of virtual chips (VDP, blitter, APU, MXU, input, timers) behind one register map, plus a swappable CPU personality that drives them; the cart header picks the personality at load time.

![System architecture: a cart picks the CPU personality on core 0, which drives the chips on both cores through the bus decoder](architecture.svg)

Swapping the highlighted box is the only difference between a 6502 cart and a Lua cart; every chip, register and cost model stays the same.

**Personalities**

| Personality | Program form | Reaches the chips by | Timing model |
| --- | --- | --- | --- |
| 65C02 (primary) | Machine code in ROM and RAM banks | Loads and stores to the I/O page at $9F00–$9FFF | Fixed 8 MHz, cycle-counted; interrupts from VDP, blitter, timers |
| Lua 5.4 | Lua source or bytecode | `poke`/`peek` on the same addresses, plus a helper library | Frame callbacks at 60 Hz |

The personality layer is a small C interface (`reset`, `run_cycles`, `irq`, `bus_read`, `bus_write`), so further personalities — a Z80 or 6809, for example — can be added later without touching the chips.

**Core split.** Core 0 runs the personality, the bus decoder and the MXU (its results must be ready at a deterministic cycle). Core 1 runs everything tied to the display clock: VDP scanline compositing, the blitter, and the APU mixer.

**Determinism.** Chips advance in CPU-cycle time, not wall-clock time. A blit or matrix batch completes after its modelled cycle cost, whatever the real host speed, so the same program produces the same frames on hardware and in the emulator.

**Raster timing.** Raster time is CPU time too. `SCANLINE`, the LINE and VSYNC IRQs and the display list all refer to the CPU's position in the frame (254 cycles per DVI line, 508 per logical line), not to the line HDMI is sending. The screen shows each line exactly as the VDP state stood at the CPU cycle that line starts, so mid-frame changes from a LINE handler or the display list (palette splits, scroll splits, reusing sprite entries further down, as C64 multiplexers do) land on the same line on hardware as in the emulator.
- **Why it needs a rule.** Core 1 draws up to 30 lines ahead of the line being sent, to absorb busy lines and blits, so the line on the TV and the line being drawn differ. A raster IRQ taken from either of those instead of from CPU time would put mid-frame changes up to 30 lines late, differently from one frame to the next.
- **How (to be settled with the CPU bring-up).** Core 0 runs the CPU slightly ahead of core 1 and passes its writes to VDP state (registers, VRAM ports, the sprite table) to core 1 tagged with their CPU cycle; core 1 applies each one before drawing the first line that starts after it, as it already does for blits. CPU reads of VRAM must see the CPU's own pending writes. The CPU may run at most the ring depth ahead of the line being drawn, and core 1 waits for the CPU to pass a line's start before drawing it. A CPU that falls behind real time makes lines miss their slot, as a compositor overrun does, but never changes what a line should show.
- The picture reaches the TV up to 30 lines (about 1.9 ms) after its raster time, which nobody can see.

## CPU and memory map

The CPU is a WDC 65C02 (including `BBR`/`BBS`/`RMB`/`SMB`, `STP`, `WAI`) at a fixed 8 MHz — 133,350 cycles per 60 Hz frame (525 DVI lines × 254 cycles) — with a 64 KB address space laid out like the Commander X16: fixed RAM, an 8 KB RAM bank window, a 16 KB ROM bank window, and one I/O page.

| Address | Size | Contents |
| --- | --- | --- |
| `$0000` | 1 B | RAM bank select (window at `$A000`) |
| `$0001` | 1 B | ROM bank select (window at `$C000`) |
| `$0002`–`$00FF` | 254 B | Zero page |
| `$0100`–`$01FF` | 256 B | Stack |
| `$0200`–`$03FF` | 512 B | Kernal variables and RAM vectors (IRQ, BRK, NMI) |
| `$0400`–`$9EFF` | 38.75 KB | Fixed program RAM |
| `$9F00`–`$9FFF` | 256 B | I/O page (chip registers) |
| `$A000`–`$BFFF` | 8 KB | Banked RAM window: 16 banks = 128 KB (256 banks = 2 MB with PSRAM) |
| `$C000`–`$FFFF` | 16 KB | Banked ROM window; vectors at `$FFFA`–`$FFFF` |

**ROM banks.** Bank 0 is the kernal: reset, IRQ dispatch through a RAM vector at `$0300`, a jump table at `$FF00` (text out, file load/save, pad read, music driver tick). Bank 1 is a machine-code monitor. Bank 2 is BASIC (see BASIC). Banks 3–130 are cart ROM, stored in the flash cart slot and served to the CPU through a RAM bank cache.

**Code placement.** Nothing on a hot path runs or fetches from flash. Flash is read through a small XIP cache (16 kB, two-way set-associative, 1-cycle hit, per the RP2350 datasheet), and any miss stalls for a flash read. While flash is being written, nothing can execute from it at all.

| Code or data | Where it runs from | Why |
| --- | --- | --- |
| Core 1 (VDP, blitter, APU mixer, DMA and IRQ handlers) | SRAM, always | Video and audio must not stall, including during flash writes |
| Active personality's inner loop (65C02 interpreter or Lua VM core) plus bus decode and MXU | SRAM, loaded at cart start as an overlay | Holds the \~18 host cycles per emulated cycle budget |
| Boot, launcher, FatFs, LittleFS, rest of Lua | Flash (XIP) | Cold paths; saves SRAM |
| Kernal ROM (bank 0) | SRAM, always resident | IRQ handlers and vectors are hit constantly |
| BASIC (bank 2) and cart ROM banks 3–130 | 4-slot SRAM bank cache, filled from flash | Predictable fetch speed without loading the whole cart |
| Monitor ROM (bank 1) | Flash (XIP) | Not speed-critical |

Hot functions are placed with the SDK's `__not_in_flash_func()`; the whole image is not copied to RAM, because the SRAM is needed for VRAM and RAM banks.

**ROM bank cache.** Four 16 KB SRAM slots hold the most recently used cart banks; writing `$0001` to select a cached bank costs nothing extra. A miss replaces the least recently used slot with a DMA copy of 16 KB from flash, roughly 0.5 ms (about 3% of a frame, to be measured). Emulated cycle counts are unaffected, so game logic stays deterministic; only real-time headroom is spent. Carts should keep their frequently switched banks to four or fewer; an optional refinement executes a missed bank directly from flash while the copy completes in the background.

**I/O page**

| Range | Chip |
| --- | --- |
| `$9F00`–`$9F0F` | System: IRQ status/enable, 2 timers, frame and cycle counters, RNG, debug out |
| `$9F10`–`$9F17` | Input: two pad slots |
| `$9F18`–`$9F1F` | Storage mailbox (kernal file calls) |
| `$9F20`–`$9F3F` | VDP: VRAM ports, layers, scroll, raster IRQ, display list |
| `$9F40`–`$9F5F` | Blitter |
| `$9F60`–`$9F7F` | APU |
| `$9F80`–`$9F9F` | MXU math/matrix coprocessor |
| `$9FA0`–`$9FAF` | Keyboard and mouse |
| `$9FB0`–`$9FBF` | Modem (Wi-Fi serial) |
| `$9FC0`–`$9FFF` | Reserved for expansion |

Register-level detail: [Register map](#appendix-register-map)

**Interrupts.** One IRQ line, eight sources (VSYNC, raster line, sprite collision, blit done, timer, I/O, APU FIFO, MXU done), each enabled and acknowledged in the system block. The two timers share one source; `TIMER_CTRL` says which fired. The I/O source covers key events, mouse button changes and modem data. The system menu is run by the firmware outside the CPU, so NMI is reserved.

## BASIC

BASIC, chosen in the launcher, is Microsoft BASIC for 6502, version 1.1, released by Microsoft under the MIT license in 2025 ([microsoft/BASIC-M6502](https://github.com/microsoft/BASIC-M6502)). It is extended with console commands, and its floating point runs on the MXU.

**Boot rule**

| Situation at power-on | What starts |
| --- | --- |
| A cart is marked to autoboot | The cart |
| Otherwise | The launcher, with BASIC its first entry, whether or not a keyboard is connected |

The console doesn't start BASIC by itself when it finds a keyboard: the launcher works with a keyboard or a pad alike, and BASIC is one Enter away. The system menu's Start-up page can make BASIC start instead. From BASIC, `CARTS` opens the launcher and `CART"name"` starts a cart directly.

**Port.** The original source is converted to ca65 syntax and lives in ROM bank 2. BASIC and the kernal share the one 16 KB ROM window, so BASIC calls kernal routines through small trampolines in fixed RAM that switch banks and back, as on the Commander X16; the few dozen extra cycles per call do not matter for BASIC. The I/O hooks are character output to the VDP text layer, keyboard input from the key FIFO, and `LOAD`/`SAVE` through the storage mailbox. Programs live in fixed RAM (`$0400`–`$9EFF`), so the start-up banner reports about 38,000 bytes free.

**Floating point on the MXU.** All floating-point maths goes through the MXU in float32:

- Variables and arrays store 4-byte IEEE float32 values (little-endian, as the MXU takes them) instead of Microsoft's 5-byte format.
- `+ - * /`, `SQR`, `SIN`, `COS`, `LOG` and `EXP` are MXU operations; `TAN` is `SIN` over `COS` and `ATN` is `ATAN2` with 1. `^` with a whole power from −32,768 to 32,767 multiplies, so `2^3` is exactly 8 and a negative number can be raised to it; any other power is `EXP(LOG(x) * y)`, which needs x > 0. Microsoft's series for these functions are gone from the ROM.
- `RND` is a 32-bit xorshift, which needs no MXU: `RND(x)` gives the next number for x > 0, the last one again for 0, and starts the sequence again from x for x < 0.
- Microsoft's accumulators keep their format, so integers, strings, comparisons and the console commands work as before; but every value in them is a float32 value, as each result comes from the MXU and a number read from text is rounded to float32. Number-to-text and text-to-number conversion stay Microsoft's, with its longer mantissa.
- Integer variables (`A%`) stay 16-bit and need no MXU.
- **Consequence:** about 7 significant digits instead of about 9. `PRINT 1/3` shows `.3333333`, `PRINT 123456789` shows `1.234568E+08`, and type-in listings from the C64 era can print slightly different results in the last digits. Numbers under 2<sup>−126</sup> (about 1.2E−38) become 0; the largest stays about 1.7E+38.

**Console commands**

| Command | Does |
| --- | --- |
| `VPOKE addr, v` / `VPEEK(addr)` | Write / read VRAM (17-bit address) through a data port |
| `BANK n` | Select the RAM bank at `$A000` |
| `SPRITE n, x, y, tile [, flags]` | Set a sprite's position, graphics and attributes |
| `SOUND voice, freq, vol, wave [, adsr]` | Program an APU voice and gate it |
| `JOY(n)` | Buttons of pad slot n, in the auto-read layout (bit 0 = B) |
| `LINE x1, y1, x2, y2, c` / `BOX x1, y1, x2, y2, c [, fill]` | Draw with the blitter on the bitmap layer |
| `BLIT src, dst, w, h` | Blitter copy within VRAM |
| `CARTS` / `CART"name"` | Open the launcher / start a cart |
| `MON` | Enter the machine-code monitor (ROM bank 1); `X` returns to BASIC |
| `WIDTH n` | Text screen of 40 or 80 columns; clears it. At 80 the bitmap layer isn't shown (see Hi-res) |
| File commands | See Program files below |

The new keywords are appended to BASIC's keyword table and dispatched by its statement parser; apart from the floating-point package, the original code stays intact.

**Program files.** BASIC and machine-code programs share one format, as on the C64: a `.prg` file is a 2-byte little-endian load address followed by the data. BASIC programs are saved with load address `$0401`, the start of the BASIC program area. Files live in `/basic` on the SD card.

| Command | Does |
| --- | --- |
| `LOAD"name"` | Loads a BASIC program at BASIC start whatever the header says, and relinks its lines (like C64 `LOAD"name",8`) |
| `LOAD"name",8,1` | Loads machine code at the address in the header (like C64 `LOAD"name",8,1`); an address in `$A000`–`$BFFF` lands in the selected RAM bank. The device number is accepted and ignored, since there is only one drive. |
| `RUN"name"` | Loads a BASIC program and runs it |
| `SAVE"name"` | Saves the BASIC program as a `.prg` |
| `BSAVE"name", start, end` | Saves a memory range as a `.prg` with `start` as its load address |
| `VLOAD"name", addr` | Loads a raw file (no header) into VRAM: tiles, sprites, palettes |
| `DIR` | Lists `/basic` |
| `SYS addr` | Starts machine code (standard MS BASIC) |

- **Machine code that runs with `RUN`.** Assembled programs can start with a one-line BASIC stub (`10 SYS 1037`), so `LOAD` then `RUN` works as for BASIC; the supplied cc65 linker config produces this automatically.
- **Plain-text BASIC.** `LOAD` also accepts `.bas` text files and tokenizes them while loading, and `SAVE"name.bas"` writes plain text, so programs can be edited on a PC and sent over with `cartpush` or `sdput`, which put a `.bas` or `.prg` file in `/basic` (the console takes uploads named `/basic/NAME.bas` or `/basic/NAME.prg`). `basic/terminal.bas` is an example: a terminal for the modem, commented to be read by someone new to BASIC and to modems (`RUN"TERMINAL"`).
- **Compatibility.** C64 `.prg` files do not run here: the hardware differs, BASIC starts at `$0401` rather than `$0801`, and the kernal is different. Old type-in listings work best typed in or loaded as `.bas` text.

## Video (VDP)

The VDP owns 128 KB of VRAM that the CPU reaches only through auto-incrementing data ports or the blitter; each scanline it composites two background layers and up to 128 sprites through a 256-colour palette and sends the result out as 640×480 DVI.

| Parameter | Value |
| --- | --- |
| Output | DVI (HDMI-compatible), 640×480 @ 60 Hz; logical 320×240, each pixel 2×2; a hi-res line 640 wide, each pixel 1×2 |
| VRAM | 128 KB, separate from CPU memory |
| CPU access | 2 address/data ports, 17-bit address, auto-increment step 0, ±1, ±2 … ±320 |
| Palette | 256 entries × RGB565, at VRAM `$1FA00`; rewritable per scanline |
| Layers | 2, each tile or bitmap mode, independent scroll X/Y, enable bit |
| Tile mode | 1, 2, 4 or 8 bpp; 8×8 or 16×16 tiles; maps 32–256 cells per side; 16-bit cells (tile 0–1023, flip H/V, 4-bit palette offset) |
| Bitmap mode | 320×240 at 4 bpp (37.5 KB) or 8 bpp (75 KB), palette offset; hi-res 640×240 at 1, 2 or 4 bpp (19, 37.5 or 75 KB) |
| Sprites | 128, attribute table at VRAM `$1FC00` (8 B each); 8–64 px per side; 4 or 8 bpp; flip; palette offset; depth: behind, between or in front of layers |
| Sprite limits | A budget of 128 slots per scanline; a sprite 8, 16, 32 or 64 pixels wide takes 4, 5, 7 or 12 slots (its fixed cost plus its width, as measured on the Pico 2). So a line holds 32 small sprites, 10 of the widest (640 pixels, two screen widths), or a mix such as one 64-pixel sprite and 29 small ones. All 128 can be on screen at once on different lines. Past the budget the lowest-numbered sprites are drawn and the rest dropped on that line. A hi-res line has 64 slots. `DC_CTRL` bits 5–7 can limit the table to its first 16–112 entries, which saves the compositor scanning the rest |
| Collision | 4-bit collision mask per sprite; overlap sets a flag and can raise an IRQ |
| Raster | Readable scanline counter; line-compare IRQ; VSYNC IRQ |
| Text | The console's own 8×8 arcade-style font in kernal ROM, copied to VRAM at boot for a text layer |

**Display list.** A list in VRAM of (scanline, register, value) entries that the VDP applies at the start of each matching line — a copper-style coprocessor. It gives split screens, palette gradients and per-line scroll with no CPU time.

**Hi-res (80 columns).** Bit 7 of `$9F39` (the high byte of `L1_SCROLL_X`) makes layer 1 hi-res: it is drawn 640 pixels wide, at any depth and tile size, with its scroll X in its own pixels, and layer 0 isn't shown (its enable bit and registers are kept). Sprites, their coordinates and the border stay 320 wide, each pixel doubled; sprites behind layer 0 and between the layers both show behind layer 1. A hi-res line takes the compositor twice as long per pixel of the layer, so its sprite budget is 64 slots: 16 small sprites or 5 of the widest, the rest dropped as on any line. Hardware of the time gave something up for hi-res too (the Amiga's hi-res had fewer colour planes); here it is layer 0 and half the sprites. With layer 1 off the bit does nothing. The display list can set it per line, for graphics above and 80-column text below. The kernal's 80-column text is this mode with the 8×8 font: 80×30 characters.

**VRAM layout at boot.** `$00000`–`$1EFFF` (124 KB) free for bitmaps, tile maps, tiles and sprite graphics; `$1F000`–`$1F9FF` display list and font, `$1FA00`–`$1FBFF` palette, `$1FC00`–`$1FFFF` sprite attributes.

**Double buffering.** Two 4 bpp bitmaps fit in VRAM; an 8 bpp bitmap is single-buffered and redrawn by the blitter during vblank, or double-buffered if spare SRAM is given to VRAM (see Open decisions).

## Blitter

The blitter is a VRAM rectangle and primitive engine with six operations; the CPU sets up to 14 registers, writes GO, and keeps running while the blit completes after a fixed, documented number of CPU cycles.

| Op | What it does | Cost model (CPU cycles at 8 MHz) |
| --- | --- | --- |
| `COPY` | VRAM → VRAM rectangle, any source/destination stride, flip X/Y | 8 + 1 per 2 bytes |
| `FILL` | Rectangle filled with one colour | 8 + 1 per 4 bytes |
| `KEY` | Copy skipping a transparent colour (software sprites, masked tiles) | 8 + 1 per pixel |
| `DMA` | CPU RAM or a RAM bank → VRAM rectangle | 8 + 1 per byte |
| `LINE` | Bresenham line, one colour, clipped | 16 + 1 per point, clipped points included |
| `TRI` | Flat-filled triangle, one colour, clipped (pairs with the MXU for 3D) | 32 + 1 per row + 1 per pixel |

A full-screen 8 bpp clear is 76,800 bytes = 19,208 cycles, about 14% of a frame.

`LINE` and `TRI` pay for work that draws nothing, since core 1 does it anyway: a line costs one cycle for every point from end to end, on screen or not, and a triangle one cycle for each row of its bounding box after clipping, even rows a thin triangle leaves empty. A 100-pixel line is 117 cycles wherever it lies; a full-screen triangle pays 240 for its rows on top of its pixels. Without this, a stream of cheap off-screen lines or slivers would cost core 1 far more time than the CPU is charged.

- **Formats.** 4 bpp or 8 bpp, matching the target layer; colour key and fill colour are palette indices.
- **Pixel mode.** With `FORMAT` bit 3 set, `COPY`, `FILL`, `KEY` and `DMA` take pixel coordinates instead of byte addresses: `SRC` and `DST` are the origins of the source and target bitmaps (strides as usual), `X0`/`Y0` is the signed destination position, `X1`/`Y1` the source offset and `X2`/`Y2` the target's size for clipping. At 4 bpp the blitter shifts nibbles itself, so a blit can start at any pixel, sit partly off any edge and be cut from anywhere in a sheet. Cost: 1 extra cycle per row when source and destination start on different nibbles; clipped pixels cost nothing. Byte addressing (bit 3 clear) stays the default.
- **Bobs.** A bob is a pixel-mode `KEY` blit: `COPY` the background under it to spare VRAM, `KEY` the bob on top, and `COPY` the background back before the next frame's draw. The colour in `KEY` is transparent, so a 4 bpp bob has 15 visible colours; there is no separate mask.
- **Clipping.** `LINE` and `TRI` clip to the rectangle in `WIDTH`/`HEIGHT`. In pixel mode, `COPY`, `FILL`, `KEY` and `DMA` clip to the target bitmap's size in `X2`/`Y2`, including negative positions; byte-mode blits are not clipped.
- **Queue.** One command can be queued while another runs; `BUSY` clears when both are done, optionally raising the blit-done IRQ.
- **Contention.** Touching a VDP data port while the blitter is busy stalls the CPU until the blit finishes, so VRAM is never seen half-written.
- **Implementation.** Core 1 executes the blit between scanlines; the result is committed at its modelled completion cycle, so timing is identical on hardware and in the emulator.

## Audio (APU)

The APU is a SID-flavoured register-programmed synth: 4 oscillator voices and 2 PCM FIFO voices, mixed on core 1 at 22,050 Hz and sent out over HDMI and as PWM to a line-out jack, with no audio chip. The CPU plays a note by writing frequency, waveform and envelope registers and setting a gate bit.

| Parameter | Value |
| --- | --- |
| Output | HDMI audio through the DVI socket, and PWM to a 3.5 mm line out; mixed 16-bit at 22,050 Hz, mono on both channels (pan register reserved for stereo); a first-order high-pass at about 14 Hz takes out DC, as the C64's output capacitor does |
| Voice access | `VOICE_SEL` picks voice 0–5; the registers after it then address that voice |
| Oscillator voices | 4: pulse (width in 256ths), triangle, sawtooth, noise; frequency = value × 22,050 / 65,536 Hz (0.34 Hz steps). Pulse and sawtooth edges are band-limited (PolyBLEP), so their harmonics above 11 kHz don't fold back as aliasing |
| Envelope | Attack, decay, sustain, release, 16 steps each; gate bit starts attack/release. The SID's envelope generator: an 8-bit level stepped by a 15-bit rate counter on a 1 MHz clock, attack linear (2 ms–8 s), decay and release slowing as the level falls (every 2nd step below 94, 4th below 55, 8th below 27, 16th below 15, 30th below 7; 6 ms–24 s nominal), sustain level = nibble × 17. A rate lowered below the counter's position waits for it to wrap (up to 33 ms), as on the SID |
| Modulation | Hard sync and ring modulation from the previous voice |
| Filter | One resonant state-variable filter, as on the SID: low-, band- and high-pass in any combination, cutoff 30 Hz–12 kHz in 2,048 steps, 16 resonance steps; any voice, PCM included, routed through it |
| PCM voices | 2, 8-bit signed, 2 KB FIFO each, rate register, half-empty IRQ, loop mode |
| Master | Master volume, per-voice volume 0–63 |

**Audio output.** The same mixed buffer feeds both outputs; neither needs a chip beyond the Pico 2 itself.

- **HDMI.** With audio on, the video output becomes HDMI rather than plain DVI: HDMI carries sound in data-island packets sent during blanking. Core 1 sends an AVI InfoFrame (video format 1, 640×480p60) and an Audio InfoFrame each frame, Audio Clock Regeneration packets regularly, and Audio Sample packets in the horizontal blanking of each line. The stream is 2-channel 16-bit LPCM at 44,100 Hz, each 22,050 Hz sample sent twice, since HDMI allows only 32, 44.1 and 48 kHz. At the 25.2 MHz pixel clock the clock regeneration values are exact: N = 6,272 and CTS = 28,000 (128 × 44,100 = 25,200,000 × 6,272 / 28,000). That is 1.4 samples per line on average, and an Audio Sample packet holds up to 4, so one data island in each line's 160 pixels of horizontal blanking carries them.
- **HSTX and data islands.** HSTX's encoder handles only the picture's TMDS coding. Data islands are TERC4-coded with their BCH error-correction codes and passed through HSTX's command expander as raw 10-bit symbols, between the encoded video. Guard bands, preambles and the InfoFrames are fixed and precomputed at start-up; per line only the Audio Sample packet and its ECC are built, 16 lines ahead by an interrupt on core 0 (about 1,300 of a line's 8,000 cycles), from samples the APU mixer on core 1 keeps a few milliseconds ahead in a ring buffer.
- **DVI monitors.** Some DVI-only displays reject data islands. The system menu's Display and audio page turns HDMI audio off, which sends plain DVI; the line out keeps working either way.
- **PWM line out.** GPIO 26 and 27 are the two outputs of PWM slice 5, the left and right channels, so one 32-bit DMA write per sample updates both. The PWM counter wraps at 1,023 (10 bits), a 246 kHz carrier at the 252 MHz system clock. Core 1 upsamples the mix 4× to 88,200 Hz and noise-shapes it (second order) from 16 to 10 bits, which keeps roughly 12–13 bits in the audio band; a DMA timer at 252 MHz × 7 / 20,000 = 88,200 Hz paces the writes. Each channel goes through a two-stage RC low-pass filter (about 15 kHz, roughly 48 dB down at the carrier) and a DC-blocking capacitor to a 3.5 mm stereo jack.
- **Line level.** Full scale is about 1 V rms, a little above consumer line level, from about 2.4 kΩ: right for an amplifier, powered speakers or a TV's audio input. Headphones play quietly; v1 has no headphone amplifier.
- **Supply noise.** The PWM pins swing between ground and the Pico 2's 3.3 V rail, which comes from a switching regulator, so its ripple reaches the audio. The firmware drives GPIO 23 high, which puts the Pico 2's regulator into PWM mode with much less ripple, and the filter's ground returns to the board's ground plane apart from the microSD and DVI paths.
- **Emulator.** The desktop emulator plays the same mix through SDL; neither output path changes what programs hear.

**Music.** No tracker in hardware. The kernal ships a music driver (called once per VSYNC IRQ) that plays a compact pattern format by writing APU registers; programs can replace it with their own.

## Math and matrix coprocessor (MXU)

The MXU gives the 65C02 what it lacks — multiply, divide, square root, trig, floating point and 4×4 matrix transforms — as a register-mapped coprocessor. Combined with the blitter's `LINE` and `TRI` ops, it makes flat-shaded and wireframe 3D practical on an 8-bit CPU.

**Number formats** (selected per operation by `FMT`): 16/32-bit integer, signed 16.16 fixed point (the default, easiest from assembly), and IEEE 754 float32. Angles are 65,536 units per turn in the integer and 16.16 formats, and radians in float32 (which BASIC uses).

**Registers.** Three 32-bit operands `A`, `B` and `C` (`C` is used by the matrix builders), a 32-bit result `R`, an op register, a status register (busy, divide-by-zero, overflow, domain error), and a matrix and vertex block. Reading `R` before the op's cost has elapsed stalls the CPU, so code never reads a stale result. The opcode table is in the [register map](#mxu-opcodes).

| Operation | Cost (CPU cycles) |
| --- | --- |
| `MUL` integer 16×16 → 32 | 4 |
| `MUL` 16.16 fixed | 6 |
| `DIV`, `MOD` (integer or fixed) | 20 |
| `SQRT`, `RSQRT` | 20 |
| `SIN`, `COS` | 8 |
| `ATAN2` | 24 |
| `LOG`, `EXP` (natural log and e^x; used by BASIC) | 32 |
| Float `ADD`, `SUB`, `MUL` | 8 |
| Float `DIV` | 24 |
| Conversions (int ↔ fixed ↔ float) | 4 |
| Matrix build (identity, translate, scale, rotate X/Y/Z) | 16 |
| Matrix × matrix (4×4) | 96 |
| Vertex transform, per vertex | 48 |

**Matrix unit.** Eight 4×4 matrix slots inside the MXU, loaded through an auto-incrementing port or built by op. `MMUL` multiplies slot a × slot b into slot c, so a model-view-projection chain is three ops.

**Vertex batches.** Point `VSRC` at an array of vertices in CPU RAM or a RAM bank (x, y, z as 16.16, 12 bytes each, or packed 8.8, 6 bytes each), set `VCOUNT`, pick a matrix slot and go. The MXU writes screen X, Y and depth as 16-bit integers to `VDST`, with optional perspective divide and viewport mapping. 1,000 vertices cost 48,000 cycles, about 36% of a frame, and the CPU can keep working while the batch runs.

```
; R = A × B in 16.16 fixed point (ca65)
        lda #FMT_FIX16
        sta MXU_FMT
        ldx #3
@copy:  lda val_a,x
        sta MXU_A,x
        lda val_b,x
        sta MXU_B,x
        dex
        bpl @copy
        lda #OP_MUL
        sta MXU_OP
        lda MXU_R+2       ; integer part, low byte
```

## Input

Programs read two pad slots the NES way: strobe a latch register, then read a serial register once per button, one bit per read. An SNES-style auto-read mode, off at reset, can instead latch both slots into 16-bit registers at every vblank. Behind the slots, the I/O controller gathers input from the SNES ports, USB and Bluetooth.

- **Manual read (default).** Write 1 then 0 to bit 0 of `JOY_CTRL` to latch both slots. Each read of `JOY1_SERIAL` or `JOY2_SERIAL` returns the next button in bit 0 and shifts.
- **Bit order:** B, Y, Select, Start, Up, Down, Left, Right, A, X, L, R, then four 0s, then 1s for every further read — the sequence a real SNES pad shifts out.
- **Polarity:** 1 = pressed (NES-style), on both the serial and auto-read registers.
- **Auto-read (optional).** Setting bit 7 of `JOY_CTRL` latches both slots at the start of each vblank into `JOY1_AUTO` and `JOY2_AUTO`, in the same bit order.
- **No edge detection in hardware.** Working out which buttons went down this frame is the program's job; the kernal's pad routine does it for programs that want it.
- **Virtual shift register.** The I/O controller sends each slot's buttons to the Pico 2 whenever they change and at least every millisecond. A latch write copies the latest state into a virtual shift register, so the program sees exactly the strobe-and-clock behaviour of real hardware, with deterministic timing and identical behaviour in the desktop emulator. The 6502 never touches pad hardware.
- **System menu shortcut:** Start + Select held for 1 s on any pad opens the firmware system menu, however the program reads the pads.

A full manual read of one pad costs about 200 cycles, about 0.15% of a frame:

```
; Result matches JOY1_AUTO: bit 0 = B ... bit 11 = R, bits 12-15 = 0
        lda #1
        sta JOY_CTRL      ; latch both pads
        stz JOY_CTRL
        ldx #16
@bit:   lda JOY1_SERIAL   ; bit 0 = next button, 1 = pressed
        lsr               ; into carry
        ror pad1_hi       ; carry in at bit 15, shift right
        ror pad1_lo       ; first button read ends at bit 0
        dex
        bne @bit
```

**Pad slots.** Programs always see two slots, whatever is connected.

- A pad takes the first free slot when it connects or first presses a button; SNES port 1 and port 2 default to slots 1 and 2. The I/O controller detects a pad in an SNES port by clocking a 17th bit: genuine pads tie their shift register's serial input low, so that bit reads low, while an empty port reads high through the DATA pull-up (to be confirmed with clone pads).
- The system menu's Controllers page swaps or reassigns slots.
- A pad that disconnects frees its slot and reads as all buttons released, so games never see a stuck button.
- Every pad is mapped onto the SNES layout: analog sticks act as the D-pad, triggers act as L and R when a pad lacks shoulder buttons.

**Controller support**

| Tier | Controllers | Promise |
| --- | --- | --- |
| Guaranteed | SNES pads in the two SNES ports | Always work; the reference for timing and layout |
| Supported | USB and Bluetooth pads on the tested list (e.g. Xbox controllers wired and wireless, DualShock 4, DualSense, Switch Pro, 8BitDo, plus common USB pads as they are tested) | Correct mapping, tested on hardware, bugs fixed |
| Best effort | Any other USB or Bluetooth pad that presents as a standard HID gamepad, and the rest of Bluepad32's list (Wii remotes, Joy-Con, Stadia, Steam and others) | Generic mapping; remap in the Controllers page (press each SNES button when asked; saved per controller) |

Bluetooth pads go through Bluepad32, which supports both classic Bluetooth and BLE pads on the Pico 2 W. Wired Xbox controllers use their own small driver, since they are not HID devices.

**Keyboard and mouse.** For using the console as a TV computer, a keyboard and mouse connect by USB or Bluetooth and appear as registers at `$9FA0`–`$9FAF`, identical whichever way they connect.

- **USB:** one USB-A port on the I/O controller. One device needs no hub: a keyboard, a keyboard with a built-in trackpad, or a wireless set with a single dongle. Separate wired devices, or a USB pad plus a keyboard, need an external hub.
- **Bluetooth:** classic and BLE keyboards and mice, paired from the system menu; pairings are stored on the I/O controller and reconnect automatically.
- **Keyboard events.** A 16-entry FIFO of events, each a USB HID key code plus a released bit; reading an event pops it, overflow sets a flag, the LEDs are writable. The kernal's key routine turns key codes into characters using a layout chosen in the system menu.
- **Mouse.** Signed 16-bit X and Y movement summed since the last latch, buttons and wheel; writing the latch bit snapshots and resets the totals. The firmware also tracks a clamped screen position and can make sprite 127 follow it as a hardware pointer.
- **Interrupts.** The I/O IRQ fires on any key event or mouse button change.

## I/O controller

A second board, a Raspberry Pi Pico 2 W, owns every connector a person plugs into — two SNES ports, one USB-A host port, Bluetooth and Wi-Fi — and talks to the Pico 2 over one 3.3 V UART link, so nothing plugged in ever touches the Pico 2 directly.

**Board.** Raspberry Pi Pico 2 W: the same RP2350 as the main board (520 KB SRAM, 4 MB flash) plus an Infineon CYW43439 radio for 2.4 GHz Wi-Fi and Bluetooth 5.2, classic and LE. Both processors share one SDK, toolchain and debugger. Use a board with the RP2350 A4 stepping or later: on A2, erratum RP2350-E9 lets a floating input sit at about 2.2 V unless it is pulled low through 8.2 kΩ or less, which defeats the USB host's 15 kΩ pull-downs. During development the I/O controller is flashed over its own micro-USB port (BOOTSEL) or SWD.

| Pico 2 W pin | Function | Peripheral |
| --- | --- | --- |
| GPIO 0, 1 | UART TX / RX (debug console) | UART0 |
| GPIO 4 | Link TX → Pico 2 GPIO 5 | UART1 TX |
| GPIO 5 | Link RX ← Pico 2 GPIO 4 | UART1 RX |
| GPIO 6 | "Data waiting" interrupt to Pico 2 GPIO 6 | GPIO |
| GPIO 10 | SNES CLOCK (shared) | PIO |
| GPIO 11 | SNES LATCH (shared) | PIO |
| GPIO 12 | SNES DATA, port 1 | PIO |
| GPIO 13 | SNES DATA, port 2 | PIO |
| GPIO 16, 17 | USB D+, D− to the USB-A socket, through 22 Ω series resistors | PIO (Pico-PIO-USB) |
| RUN | Reset, driven by Pico 2 GPIO 2 (open-drain), 10 kΩ pull-up to its 3.3 V | — |

GPIO 23–25 and 29 are taken by the wireless chip on the board. GPIO 2, 3, 7–9, 14, 15, 18–22 and 26–28 stay free.

**USB host.** The Pico 2 W's own USB pins reach only its micro-USB socket and test pads, so the USB-A port uses [Pico-PIO-USB](https://github.com/sekigon-gonnoc/Pico-PIO-USB), a USB host implemented in PIO, under TinyUSB. It handles low-speed and full-speed devices and hubs, which covers keyboards, mice, pads and wireless dongles; high-speed devices fall back to full speed or don't work. It needs one PIO block (3 state machines), a 1 ms timer, about 15 KB, and D− on the GPIO after D+. Its bit timing is derived from the system clock, so the milestone 3 spike fixes the clock along with the rest of the USB plan.

**USB on the I/O controller now.** Core 1 runs the host, on PIO 1 (PIO 0 reads the SNES ports), D+ on GPIO 16 and D− on GPIO 17; the system clock is 120 MHz, since PIO-USB needs a multiple of 12 MHz. Core 0 reads the SNES ports, gives pads their slots and talks on the link.

- **Keyboards** are read in boot protocol; each report becomes `LINK_KEY` press and release events, modifiers as HID usages 224–231. In the launcher the arrows, Return and Escape choose a cart; elsewhere the events go to the keyboard FIFO.
- **Mice** are read in boot protocol too; each report becomes a `LINK_MOUSE` packet (X and Y movement as signed 16 bits, buttons, wheel), which the console adds to the mouse registers.
- **Pads** are HID interfaces with a Joystick or Gamepad collection. The I/O controller parses the report descriptor for buttons 1–16, the X and Y axes and a hat switch; the axes (beyond a quarter of their range from the centre) and the hat act as the D-pad. Buttons map by position: bottom, right, left, top face buttons to SNES B, A, Y, X, then L, R, L2 as L, R2 as R, Select, Start; the USB SNES lookalikes (0079:0011), PlayStation-style clones (2563:0523), the DualShock 3 and its clones (054c:0268: the D-pad is four buttons there) and the newer Sony pads have their own tables. Wired Xbox pads are not HID and wait for their driver.
- **Slots:** SNES port 1 and 2 take slot 1 and 2 when free; any other pad takes the first free slot when it connects; a pad that goes frees its slot.
- **Tested:** a wireless keyboard-and-trackpad set with one dongle (full speed), as a keyboard and a mouse; a PlayStation-style USB pad (2563:0523, full speed); a USB SNES lookalike (0079:0011, low speed); and a DualShock 3 clone on its cable (054c:0268, full speed, sending reports without the enable command a genuine one needs), on an RP2350 A2 Pico 2 W with 5.3 kΩ pull-downs on D+ and D−. Hubs are still to be tested.
- **Pico-PIO-USB 0.7.3,** not the older commit the SDK's TinyUSB names: with that one a low-speed pad takes its address and then never answers, since it sent low-speed devices SOF packets instead of keep-alives. 0.7 also works around RP2350-E9, so an unplugged device is noticed on A2 chips. The build applies one patch to a copy of it (`iocontroller/patches/`): a device counts as gone after 8 frames of SE0, not two readings a microsecond apart, which Wi-Fi bursts beside the wires met about once a second on the breadboard, each time losing the keys typed while the device was set up again. The I/O controller sends its USB host's log lines over the link too (the console prints them as `io: ...`), and its HELLO carries its RP2350 stepping and a count of USB devices gone, in the console's status output.
- **Report descriptors are taken loosely:** the first field of each button and the hat counts, but the last of each axis, since the SNES lookalikes call five bytes X, X, X, X, Y and the fourth is the X that moves. `USB_DEBUG_PADS` in `usbhost.c` prints a pad's descriptor and reports in hex, for mapping a new one.
- Its USB serial port prints each device as it is found and, every 2 s, what is connected and the D+ and D− levels (PIO-USB inverts both inputs, so the firmware turns them back). Core 1 never prints itself: writing to the USB serial port from inside the host's callbacks locked both USB stacks up, so its lines go to core 0.

**Bluetooth on the I/O controller now.** [Bluepad32](https://github.com/ricardoquesada/bluepad32) 5.0.0-beta1 on the SDK's BTstack and the CYW43 radio. BTstack's run loop owns core 0 and calls the rest of core 0's work (SNES ports, slots, the link) every millisecond, so no Bluetooth callback runs in an interrupt; core 1 keeps the USB host, which starts first since both claim DMA channels.

- **Pads** reach Bluepad32 as its gamepad record (D-pad, face buttons by position, shoulders, triggers, Select, Start, sticks from −512 to 511) and map like USB pads: bottom, right, left, top to B, A, Y, X; shoulders and triggers to L and R; the left stick past half way as the D-pad. Up to two Bluetooth pads take slots after the SNES ports and USB pads; each gets its player light.
- **Keyboards and mice** become key and mouse events on the link exactly as USB ones do (`LINK_KEY`, `LINK_MOUSE`), up to four between them; a keyboard that goes lets go of its keys. A pad's touchpad offered as a mouse is left alone. Untested: written for Bluepad32's keyboard and mouse records with no Bluetooth keyboard or mouse at hand.
- **Pairing:** new pads are taken only while pairing is on (the Controllers page, 60 s), the only time the radio looks for devices (see Networking, Coexistence): a pad in pairing mode then (a PS4 pad: Share and PS held) connects within seconds, and BTstack keeps its key in flash (core 1 is paused for flash writes; until it agreed to be, they were refused). Paired classic pads connect to the console by themselves; paired BLE pads are found again only while pairing is on. A paired pad connects whenever it is switched on (tested: a PS4 pad by its PS button). Forgetting disconnects every Bluetooth pad and deletes the keys. A DualShock 3 can't pair over the air: plugged into the USB-A port, it is told the console's Bluetooth address (feature report 0xF5, written and read back), and from then on it connects when its PS button is pressed.
- **Tested:** an original PS4 pad, paired over the air, every control mapped. A DualShock 3 clone took the address over USB (read back correctly) but its battery was flat, so its Bluetooth connection is untested.
- **Power:** a pad charging from the USB-A port draws enough that, with the port fed from a computer's USB through the Pico's VBUS, the computer dropped the I/O controller's USB connection, and a second DualShock 3 clone failed to set up. The USB-A port wants its own 5 V supply (SPEC.md, Power), not the Pico's VBUS.
- Every 2 s its serial port also prints the radio's address, how many Bluetooth pads are connected and what holds each slot.

**Electrical.** The I/O controller and everything on its logic side run at 3.3 V, while the SNES pads always run at their original 5 V, so every pad, original or clone, sees the levels it was designed for. All four pad lines (CLOCK, LATCH and the two DATA lines) cross between 3.3 V and 5 V through a translator. A divider alone would not be enough: it can bring DATA down, but cannot raise CLOCK and LATCH, and a 3.3 V high is below the 3.5 V minimum that CD4000-series shift registers (such as the CD4021) require at 5 V.

The translator is a BSS138 bidirectional level shifter on all four lines, in both the prototype (one 4-channel module) and the PCB (discrete BSS138s). Its rising edges come from pull-up resistors rather than active drive, so the design uses stiffer 4.7 kΩ pull-ups and clocks the pads at about 20 kHz (a full 17-bit read still takes under 1 ms). That keeps edges clean even with 2–3 m pad cables. The PCB adds 100–330 Ω series resistors at the pad connectors.

The USB-A socket gets 5 V through a 500 mA polyfuse, 22 Ω series resistors on D+ and D− and the host's 15 kΩ pull-downs; the PCB version adds ESD protection diodes on all connectors.

**Firmware.** Pico SDK, C, split across the two cores:

- **Core 1:** the USB host (TinyUSB with Pico-PIO-USB), which needs the most predictable timing, for HID keyboards, mice and gamepads.
- **Core 0:** the CYW43439 driver with BTstack and [Bluepad32](https://github.com/ricardoquesada/bluepad32) for Bluetooth pads, keyboards and mice; lwIP for the Wi-Fi station and modem; the link; the controller mapping table.
- **PIO:** one state machine clocks both SNES ports every millisecond and shifts in both DATA lines at once, so pad reads cost no CPU time.

**USB risks for the milestone 3 spike.** PIO-USB is used in shipping products, but less widely than a hardware host: it must be tested with a hub, a low-speed keyboard and mouse behind it, a single-dongle wireless set and a USB pad, all at once and alongside Wi-Fi and Bluetooth traffic. Fitting all three stacks in 520 KB of RAM is the other thing the spike confirms.

**Link protocol.** UART at 3 Mbaud (about 300 KB/s), framed packets with type, length and CRC: a sync byte `$A5`, the type, the payload length (0–255), the payload, then a CRC-8 (polynomial `$07`, initial value 0) over type, length and payload. A receiver that loses its place looks for the next sync byte, and the CRC drops whatever it picked up meanwhile. Both firmwares share the definitions in [`common/link.h`](common/link.h).

| Packet | Direction | Contents |
| --- | --- | --- |
| `PADS` (`$01`) | I/O → Pico 2 | Both slots, 16 bits each, then a byte of which slots have a pad; on change (pads are read every 1 ms) and at least every 8 ms |
| `KEY` (`$02`) | I/O → Pico 2 | HID key code + released flag |
| `MOUSE` (`$03`) | I/O → Pico 2 | Movement, buttons, wheel |
| `NET` (`$06`) | Both | The modem's connection: its bytes, each way only as many as the other side has granted (`NET_MORE`, `NET_ROOM`) |
| `TERM` (`$05`) | Both | The console's terminal over the network: keys towards the console only as granted, its output back |
| `FILE` (`$04`) | Both | Cart push, in chunks: a cart push session's bytes as over USB serial, towards the console only as granted |
| `FW` (`$07`) | Pico 2 → I/O | A firmware image for the I/O controller from the console's card, only as granted (`FW_MORE`) |
| `CTRL` (`$10`) | Both | A subtype, then its data: keyboard LEDs, menu requests, pairing and Wi-Fi setup; `HELLO` (`$01`: protocol and firmware version, then the firmware's build time), the I/O controller's heartbeat, every 500 ms; `DEVICES` (`$02`, I/O → Pico 2, on change and every second: seconds of pairing left, then per device its source number, kind, slot and name, at most 10); `SLOT` (`$03`: source, slot), `PAIR` (`$04`: seconds, 0 stops) and `FORGET` (`$05`), Pico 2 → I/O, from the Controllers page; `WIFI` (`$06`, I/O → Pico 2, on change and every second: state, signal, IP address, network name), `WIFI_SCAN` (`$07`), `WIFI_NETS` (`$08`, the scan's networks, strongest first, at most 7), `WIFI_JOIN` (`$09`: name and password, kept only on the I/O controller) and `WIFI_FORGET` (`$0A`), from the Wi-Fi page; `FILE_OPEN` (`$0B`, I/O → Pico 2: a cart push client connected, with its session number), `FILE_CLOSE` (`$0C`, both ways), `FILE_MORE` (`$0D`, Pico 2 → I/O: bytes it can take, 16 bits) `REMOTE` (`$0E`, Pico 2 → I/O: remote access on or off); `TERM_OPEN` (`$0F`, with the session number) and `TERM_CLOSE` (`$10`), I/O → Pico 2: a terminal client came or went; `TERM_MORE` (`$11`, Pico 2 → I/O: keys it can take, 16 bits); `TIME` (`$12`, I/O → Pico 2, every second and on change: UTC in milliseconds since 1970, 0 until the network has given it, the time zone in quarter hours east of UTC, the summer time rule, minutes since the last answer) and `ZONE` (`$13`, Pico 2 → I/O: time zone and summer time rule, from the Clock page); `NET_OPEN` (`$14`, Pico 2 → I/O: connection number, port, host name or address), `NET_STATE` (`$15`, I/O → Pico 2 on change: connection number, idle, connecting, connected, or closed), `NET_CLOSE` (`$16`, Pico 2 → I/O: hang up), `NET_MORE` (`$17`, Pico 2 → I/O: bytes it can take, 16 bits) and `NET_ROOM` (`$18`, I/O → Pico 2: bytes it can take, 16 bits; its whole 1 KB buffer once connected), for the modem; `PUSH_STATE` (`$19`, I/O → Pico 2 every 500 ms: the cart push and terminal clients' session numbers, 0 for none), so a lost `FILE_OPEN` or `TERM_OPEN` can't leave the Pico 2 on a session that has ended; `FW_BEGIN` (`$1A`, Pico 2 → I/O: an image's size and CRC-32), `FW_MORE` (`$1B`, I/O → Pico 2: bytes it can take, 16 bits) and `FW_ANSWER` (`$1C`, I/O → Pico 2: taken, done or refused with a reason), for installing the I/O controller's firmware from the card; `FILE_UPTO` (`$1E`), `TERM_UPTO` (`$1F`) and `NET_UPTO` (`$20`), Pico 2 → I/O, and `ROOM_UPTO` (`$21`), I/O → Pico 2: the session or connection number, then the running total (16 bits, wrapping, from 0 at its start) the other side may send up to, and `SENT` (`$22`, both ways, every 200 ms while a stream is open: the stream, its session or connection number, the sender's running total). The `MORE` and `ROOM` grants are increments, so one lost packet (a CRC error, or the Pico 2's DMA ring wrapping while a cart loads, which takes 800 ms) left the two sides disagreeing for good about what was still on its way, and a modem connection or push session stalled; a total mends a lost grant with the next one (the Pico 2 repeats a grant still waited for every 200 ms), and as the UART keeps packets in order, what a `SENT` counts that never came was lost and is no longer waited for (the status line counts lost stream bytes). From I/O firmware 12; the increments still go beside the totals for older firmware, and a side that has had a total for the session ignores them |

On the Pico 2, a 1 KB DMA ring buffer receives the link (about 0.6 s of the I/O controller's usual traffic, enough to cover the console reading the card) and core 0 drains it between CPU bursts, so link traffic never touches core 1's real-time work. If no packet arrives for 100 ms, both slots read as released, so a pulled cable never leaves a button stuck.

**Latency.** SNES pads under 2 ms to the registers; USB devices add their 1–10 ms polling interval, Bluetooth devices about 7.5–15 ms.

## Networking

Wi-Fi lives entirely on the I/O controller. Carts see it as a serial port with a Hayes-style AT modem, like today's Wi-Fi modem cartridges for the C64; the firmware and launcher use it for cart downloads, pushing carts from a PC, time sync and updates.

**Modem for carts** (`$9FB0`–`$9FBF`)

- A cart writes bytes to `MDM_DATA` and reads received bytes from it, checking `MDM_STATUS` for data available, room to send and carrier.
- In command mode the I/O controller interprets AT commands: `AT`, `ATI` (info), `ATDT host:port` (open a TCP connection), `ATH` (hang up), and `+++` with a pause to return to command mode.
- v1 supports outgoing TCP connections only; no listening sockets.
- 512-byte receive and transmit buffers sit in the Pico 2's chip state; the I/O IRQ can fire when data arrives.
- A cart must set the network flag in its `HEAD` chunk; the launcher shows it. The flag is the cart's own word, not a protection: there is no per-cart switch, as carts are mostly the owner's own. Wi-Fi credentials stay on the I/O controller and are never visible to carts.

**The modem now.** The modem itself runs on the console, as in the emulator: `emulator/src/core/modem.c` (the registers, AT commands, `+++`, the 512-byte buffers) calls the host's `net_*` hooks once a frame, and on the console those go over the link (`link_net_*` in `firmware/src/link.c`) to the I/O controller, which looks the name up with lwIP's DNS, opens the TCP connection and relays its bytes (`iocontroller/src/dial.c`). Without a connected network, `ATDT` answers NO CARRIER at once. The console grants at most 128 bytes at a time as its frame's link poll empties the DMA ring, so a frame's data always fits the 256-byte ring beside the pads and status messages: 128 bytes a frame, 7.7 KB/s, about a 56k modem; what the cart hasn't read yet waits in a 256-byte buffer, after which the grants stop and TCP holds the far end back. The I/O controller takes what the cart sends into a 1 KB buffer, granted back to the console as TCP takes it, with Nagle off so typed characters go at once. Leaving the cart hangs up. A cart's network flag is read from its `HEAD`; BASIC may use the modem. `basic/terminal.bas` is a terminal in BASIC, written to teach: it dials with `ATE0` and `ATDT`, shows what arrives a few hundred characters a second, answers telnet's option requests (yes to the server's echo and suppress-go-ahead, no to everything else) and skips ANSI codes, and Tab opens its menu (echo on or off, hang up), since Esc stops a BASIC program; tested in the emulator against `tests/echo_server.py` and telehack.com. Tested with the Modem Terminal cart against a server on the LAN: `AT`, `ATI`, dialling by address, a 20 KB download at 7.7 KB/s with every byte counted through, the far end hanging up (NO CARRIER), a name that doesn't resolve (NO CARRIER), `+++` and `ATO`, `ATH`. While text scrolls fast (several lines a frame, as in a download to the terminal), the video falls behind (late lines); BASIC printing the same text shows it too, with audio underruns, so it belongs to scrolling, not to the modem.

**Firmware uses**

- **Cart push.** A small host tool sends a built cart from the PC to the console over Wi-Fi; it lands in `/carts` and can start immediately. This is the main development loop.

**Cart push now.** `tools/cartpush [--host HOST] [--to FOLDER] [--run] FILE...`, `--ls [FOLDER]` and `--rm NAME...` do over Wi-Fi what `tools/sdput` does over USB serial, with the same bytes: the I/O controller listens on TCP port 6502 and passes them to the console in `FILE` packets, and its answers back; the console runs one set of commands for both (Ctrl-U upload, Ctrl-R remove, Ctrl-L list, and Ctrl-G "NAME", new, to start a cart, also `--run` on sdput). The console is found as `retro-console.local` (mDNS). Its link buffer is 256 bytes, so it grants what it can take (`FILE_MORE`): up to 480 bytes ahead while a 4 KB block is read, never more than the block still needs, so nothing is still coming while the card is written; cartpush sends the whole file at once and TCP holds back what the console hasn't asked for. A 123 KB cart takes 2.6 s (1.7 s over USB, mostly the card). **The terminal and the I/O log over Wi-Fi.** `tools/console` is the console's USB serial terminal without the cable: TCP port 6503 on the I/O controller, carried in `TERM` packets. On the console it is an stdio driver beside USB's, so whatever it prints also goes to a connected client and the client's keys arrive as USB serial's do (Ctrl-O, Ctrl-T, BASIC typing and the rest), granted 64 at a time (`TERM_MORE`); nothing is sent while no client is connected. `tools/console --io` reads the I/O controller's own serial output, port 6504 (a 4 KB ring, sent from its loop). What is printed before Wi-Fi is up, or by a console that has crashed, still needs USB. Firmware goes over Wi-Fi too (`tools/fwpush`, see System menu and firmware updates).

**Off by default:** a client can write, start and remove carts and type into the console, so the I/O controller listens on the three ports only while REMOTE ACCESS is on in the Wi-Fi page (kept in flash with the network); off, connections are refused, connected clients are dropped, and the tools say where to turn it on. There is no password: on, anyone on the network can use them.
- **Downloads.** The launcher can fetch carts from a configured catalogue URL.
- **Time.** The I/O controller syncs the clock over NTP for save timestamps.

**Time now.** Once Wi-Fi has an address, the I/O controller asks `pool.ntp.org` (lwIP's SNTP client, polled with the rest of lwIP) and again every hour, and keeps UTC on its microsecond timer in between. It sends the time to the console every second (`TIME`), with the time zone and summer time chosen in the Clock page, which it keeps in flash with the network. The console keeps its clock running from the last message, also while the I/O controller restarts. The local time is computed on the console: a fixed offset in quarter hours (UTC-12:00 to UTC+14:00) and summer time off, the EU's rule (last Sunday in March to last Sunday in October, 01:00 UTC) or the US's (second Sunday in March to first Sunday in November, 02:00 local), checked against macOS's zone rules for 2000-2100. Files written to the card take that date (FatFs `get_fattime`); with no time from the network they get 2026-01-01, as before. The card listing (`sdput --ls`, `cartpush --ls`) shows each file's date. Tested: the time matches the computer's to the second, a pushed cart is dated with the local time, and the zone survives updates and restarts. Carts can't read the clock yet.
- **Updates.** New firmware for both Picos (see System menu and firmware updates).

**On the I/O controller now.** lwIP polled from core 0's loop (`pico_cyw43_arch_lwip_poll`, also swapped in for Bluepad32's own `pico_cyw43_arch_none`), so network callbacks run beside Bluetooth's and never in an interrupt. The network chosen in the system menu's Wi-Fi page is kept in the flash sector below BTstack's and joined at start-up; a dropped or missing network is tried again every 10 s. A refused password is left to the radio at first, since it reports a wrong password whenever a handshake fails (as while a router restarts) and goes on trying by itself; only a refusal that lasts a minute is answered by joining again from scratch, and for a password that hasn't worked since start-up that minute doubles after each try, up to 5 minutes. A join that stalls (still not on the network after 30 s) starts again from scratch too: after a dropped network the radio took well over 2 minutes to get back by itself, where a fresh join takes seconds. Waiting for an address is left to DHCP, which asks again by itself (the router has taken 30 s to answer). The status output lists the join's last state changes with their times. Power saving is off (the console runs from mains): replies take a few milliseconds instead of hundreds. Its name on the network is `retro-console`. Tested: a WPA2 network on 2.4 GHz, joined, kept over a restart, pinged from a computer.

**Coexistence.** Wi-Fi and Bluetooth share the CYW43439's 2.4 GHz radio. Looking for Bluetooth devices all the time left Wi-Fi too little airtime to find networks (a scan saw one of three, joining failed as not found), so the I/O controller looks only while Bluetooth pairing is on, and not during a Wi-Fi scan. During a large transfer, Bluetooth input can lag or stutter; SNES pads and USB devices are unaffected. Carts are unaffected too, because network data arrives through registers like any other input.

## System menu and firmware updates

The system menu belongs to the Pico 2 firmware, not to the running cart: opening it freezes the CPU personality and its chips, draws over the screen, and resumes the cart exactly where it stopped. A crashed or misbehaving cart can therefore never block it.

**Opening it.** A physical system button on the case, wired to the Pico 2 (GPIO 7) so it works even while the I/O controller is unresponsive or being updated; or Start + Select held for 1 s on any pad.

| System button press | Action |
| --- | --- |
| Short | Open or close the system menu |
| Hold 3 s | Quit the cart and return to the launcher |
| Hold 10 s | Hard reset of the whole console, both Picos (the Pico 2 drives the I/O controller's RUN pin) |

**On the console now.** The firmware's menu has Resume, Reset (the program from its start), Quit to launcher, Volume (16 steps, the output's, kept until power-off) Controllers (how many pads have a slot; A or right opens its page), Wi-Fi, Clock and System, with the program's title, the card and the firmware's build time and partition below. Up and down choose, left and right change a setting, A or Enter picks, B or Escape resumes; the button, Start + Select, F12 on a USB keyboard (the one key programs never get) or Ctrl-O over USB serial (beside Ctrl-X to the launcher, Ctrl-T for the screen as text, following the text layer's scroll, and Ctrl-D for the status line, which also shows the 65C02's PC and the modem's state and byte counts) close it again. It opens in the launcher too, with Reset and Quit to launcher dimmed and skipped; there Start no longer starts a cart (A or Enter does), being half of Start + Select. The program is frozen at a frame start: the 65C02 and its chips stop and machine time passes with nothing in it, a Lua cart's frames stop, and a C64 tune's play calls resume where they left off; the sound is muted meanwhile. Core 1 draws the menu over each finished line, a box at a quarter of the brightness of what it covers, so the program's VRAM and registers are never touched. W, A, S and D move in it over USB serial.

**The Controllers page now.** It lists what the I/O controller has connected (its `DEVICES` message): each pad with its slot (1, 2 or -), name (the model for known pads, "SNES PAD", or the USB ID) and where it is (SNES port 1 or 2, USB, BT), then keyboards and mice (USB or BT), which have no slot. On a pad, left puts it in slot 1 and right in slot 2, the pad there taking its old slot (or none), and A swaps; pairing takes new Bluetooth pads, keyboards and mice for 60 s, counted down, A again stopping it; forgetting the Bluetooth devices asks for A twice. Button remapping is still to come.

**The Wi-Fi page now.** The state (no network chosen, joining, connected, wrong password, not found), the IP address and signal when connected, the networks a scan found (opened with the page, or SCAN AGAIN) with signal bars and `*` for a password, REMOTE ACCESS (cart push, the terminal and the I/O log; off or on: A, left or right) and FORGET THE NETWORK (A twice). A network with a password opens the password page: typed on a USB or Bluetooth keyboard (US layout, as the kernal reads it) or over USB serial, or picked from an on-screen keyboard with the pad (D-pad moves, A types, B deletes, DONE joins). The menu shows lower case from the console's font, so names and passwords appear as they are. The main menu's Wi-Fi line shows the network or the state.

**The System page now.** It shows the build time of the firmware running on each board (and the console's partition, and the I/O controller's version), then the images in `/firmware` on the card, each with the board it is for and its build time, marked NEWER, OLDER or SAME against the one running. A on an image, then A again, installs it: the console's own is read from the card twice (its CRC-32 first, then into the partition not running, checked against it) and the console restarts into it; the I/O controller's is sent over the link (`FW` packets, granted 768 bytes at a time and never past the flash sector it is filling, which it writes before granting more, as it takes nothing from the UART meanwhile), and it restarts into it. Either is then tried and kept as for an update over Wi-Fi. The menu's progress line goes on while core 0 writes flash, since core 1 draws it. Reading the card needs the 4 KB of VRAM the launcher leaves free, which a frozen program owns, so images are listed and installed only when the menu is opened in the launcher; in a program the page shows the versions only. Installing the I/O controller's this way needs its firmware version 11 or later. Measured: the I/O controller's 750 KB in 12 s from the card, kept 4 s after its restart; the console's 419 KB in a few seconds.

**The Clock page now.** The main menu's CLOCK line shows the time and date (or NOT SET); its page shows the weekday, date and time with seconds, and whether summer time is on, then TIME ZONE (left and right, a quarter of an hour a step) and SUMMER TIME (off, EU, US), and how long ago the network last gave the time. Changes are sent to the I/O controller as they are made and kept there 2 s after the last one. The other pages below are still to come.

**Pages.** Controllers (slot assignment, Bluetooth pairing, button remapping) · Wi-Fi (scan, choose a network, enter the password by pad or keyboard) · Start-up (launcher or BASIC) · Display and audio · Storage · System (versions, firmware updates).

**Firmware updates.** Both Picos install updates the same way, with the RP2350 boot ROM's A/B partitions and "try before you buy" (datasheet sections 5.1.7 and 5.1.17): the new image is written to the inactive partition and the board reboots into it under a watchdog. The image must confirm itself within 16.7 s, or the boot ROM falls back to the previous one, so an interrupted or bad update reverts on its own. On the Pico 2 this needs the two 512 KB firmware partitions in the flash layout.

An image can come from Wi-Fi or from the microSD card (`/firmware`), for either board; the link carries it to whichever board does not have the source (`FW` packets towards the I/O controller; at 3 Mbaud about 4 s per MB, though the I/O controller's flash writes make it about 16 s per MB):

| Firmware | From Wi-Fi | From the microSD card |
| --- | --- | --- |
| Pico 2 (main board) | The I/O controller downloads it and passes it over the link | The Pico 2 reads and installs it |
| Pico 2 W (I/O controller) | The I/O controller downloads and installs it | The Pico 2 reads it and passes it over the link |

The System page lists what is available for each board from both sources and installs the chosen updates one after the other. The SD route needs no Wi-Fi setup. Updating the I/O controller this way needs its current firmware to be running. During development each board is flashed through its own micro-USB port (BOOTSEL) or SWD.

**Firmware updates now.** Over Wi-Fi from a computer, for both boards, and from the card through the System page (above); downloading from the network is still to come. Each image carries its build time after its marker (`RETRO-FIRMWARE:console 2026-12-30 21:05`, `fw_ident`, written by each build: `common/fw_stamp.cmake`), which the System page reads from images on the card and the I/O controller sends in `HELLO`; neither board's image holds the other's marker. `tools/cartpush` and `tools/sdput` copy a `.bin` (the builds' `console.bin`, `iocontroller.bin`) to `/firmware` on the card, and `--rm /firmware/NAME.bin` removes one. Each board is partitioned once over USB with `tools/partition console` or `tools/partition io` (`firmware/partitions.json`, `iocontroller/partitions.json`): BOOTSEL by opening its USB serial port at 1200 baud, the partition table's UF2, then the firmware's UF2; flash outside the partitions is kept (the cart slot, the Wi-Fi network, the Bluetooth pairings). Both builds are TBYB images (`PICO_CRT0_IMAGE_TYPE_TBYB=1`) and carry a marker naming their board (`RETRO-FIRMWARE:console`, `RETRO-FIRMWARE:iocontroller`), so neither takes the other's image. `tools/fwpush console` and `tools/fwpush io` (or `./flash.sh --wifi` in either folder) need REMOTE ACCESS on. The console takes Ctrl-F, the size and CRC-32, then 4 KB blocks as for an upload, over the cart push port, in the launcher (`fwpush --usb console` sends the same over USB serial); the I/O controller listens on port 6505 for "RCFW", the size and the CRC-32, then the image. The board asks the boot ROM which partition a new image goes to (the one not running), writes it a sector at a time as it arrives, checks the CRC and the marker in flash, answers, and restarts into it with a flash update boot. 2 s after starting, an image being tried keeps itself (`explicit_buy`, which clears its TBYB flag and erases the first sector of the other partition), with the console's interrupts held off flash; an image that never does is dropped by the boot ROM after 16.7 s, and the old one starts again (tested with an image that never keeps itself). An update is refused while the last one is still being tried. Shared code: `common/fwupdate.c`. Measured: the console's 407 KB in 9 s over Wi-Fi (6 s over USB), back 8 s later; the I/O controller's 739 KB in 9 s, back on the network 8 s later. The console's first start after an update shows some 1200 underruns and 190 late lines, once, from the buy holding core 0 while the boot ROM rewrites flash; a normal start shows none. A dropped UF2 on a partitioned board (`flash.sh`) goes to the partition not running and is kept the same way. Both boards were checked to start from the kept image after a full power-off. Once, the I/O controller hung some time after keeping a new image (no USB serial, no network; the watchdog was already off), and needed a power-off; five updates in a row afterwards came back, so the cause is still unknown. It happened once more on Dec 30, 2026, about 20 s after an update. Since then the I/O controller runs a watchdog of its own (8 s), turned on once start-up is over (a new image has kept itself by then, which stops the boot ROM's) and fed by core 0's loop only while core 1, the USB host, also still goes round, so a hang on either core restarts it; its log's firmware line then says "restarted by the watchdog". Tested with a build whose core 1 stops 30 s after starting: restarted about 10 s later. Nothing in the loop waits long (a flash sector write, some 60 ms, is the longest). The menu's firmware line and the I/O controller's status line name the running partition.

**Flashing partitioned boards over USB.** Each Pico's micro-USB cable also feeds its VSYS, as does the console's USB-C supply, so unplugging one cable doesn't restart a board: a board left in BOOTSEL stays there until every supply is off. Once, the RP2350 drive came up with no medium after the 1200-baud reset, right after an image had been dropped by the boot ROM; it didn't happen again. The UF2s carry the RP2350-E10 workaround block (`--abs-block`), which erases flash's last sector, so the I/O controller's partitions end below BTstack's bank and the Wi-Fi store.

**If an update ever leaves a board unbootable.** Both Picos are socketed: take the board out and flash it over its own micro-USB port with BOOTSEL. The console adds no recovery hardware for this. The I/O controller sends a heartbeat on the link every 500 ms; if the Pico 2 hears none for 5 s after boot, it says so on screen.

## Storage and cartridge format

A cart is one `.cart` file holding two kinds of content: ROM banks (up to 2 MB) that the CPU reaches instantly through the SRAM bank cache, and named assets of any size that the program loads on demand into RAM, a RAM bank or VRAM. Lua code and the boot-time chunks are copied to RAM and VRAM when the cart starts.

**Flash layout (4 MB)**

| Region | Size | Contents |
| --- | --- | --- |
| Partition table | 8 KB | The boot ROM's A/B partition table (tools/partition) |
| Firmware A | 504 KB | Runtime, chips, both personalities, kernal and monitor ROM banks |
| Firmware B | 512 KB | Second firmware partition for safe updates (see System menu and firmware updates) |
| Cart slot | 2 MB | The running SD cart's file, copied from the card (a 4 KB header, then the file); rewritten only when a different cart loads |
| Built-in carts | 512 KB | LittleFS volume with demo carts and the launcher's assets |
| Save data | 512 KB | Per-cart saves, wear-levelled by LittleFS |

**microSD.** SPI mode at 25 MHz, FAT32 via FatFs. CRCs are on: the card checks every command and written block, the console every block read; a failed read or write is tried again up to three times, the clock halving after each failure (down to 3 MHz, until the next power-up), and the status output counts the errors. Carts in `/carts`, saves in `/saves`, BASIC and machine-code programs (`.prg`, `.bas`) in `/basic`, firmware images for the System page in `/firmware`. Carts read only their own assets and their own save file through the storage mailbox; BASIC, and programs started from it, can read and write `/basic`. There is no other file system access.

- **Carts run from the card.** The launcher lists the `.cart` files in `/carts` by title (the card is mounted, and the folders made if missing, each time it opens). Starting one copies the file into flash's cart slot, where the CPU reads its ROM banks and the runtime its chunks and assets as for a cart built into the firmware; the slot's header records the file's name, size and date, and a cart already there is not copied again. The copy is only a cache: a cart is started only once its file is found on the card, and while it runs the console asks the card for its status once a second (CMD13) and returns to the launcher when it has been taken out, as a cartridge would. Copying runs at about 100 KB/s (a 157 KB cart in under 2 s, with a progress line); flash is erased and written a 4 KB sector at a time with only the video's interrupts (which run from SRAM) left on, so the picture and sound go on. A cart larger than the slot is refused for now; reading `ADAT` from the card instead is the next step.
- **Folders.** Carts can be sorted into folders of `/carts`, one level deep (`/carts/sid/Commando.sid`; a folder's name up to 31 characters). The launcher lists the folders, by name with a slash, after BASIC and before the carts; Enter, A or Start opens one, which lists `..` and the carts in it, and Escape, B or `..` goes back out with the folder selected. Returning from a cart started in a folder shows that folder again. A cart's name for `CART"name"`, uploads and the flash slot is its path inside `/carts` (`sid/Commando.sid`); its save is still `/saves/NAME.sav`, by file name alone.
- **C64 tunes as carts.** A PSID file (`.sid`) in `/carts` is listed by the title in its header and plays as a cart of its own personality: the tune's 6502 code runs on a second copy of the CPU core against a 64 KB C64 (held in the machine's RAM and banks, the 65C02 stopped), and its SID writes become APU writes at their moment on the C64's clock (SID voices 1–3 on APU voices 0–2, voice 3 shadowed on voice 3 for sync and ring modulation, frequencies rescaled, the same envelopes, the filter mapped). The screen shows each voice's note, waveform, envelope and pulse width and the filter's settings; Left and Right change the song, A or Start restarts it. RSID tunes, which need a whole C64, show why they can't play. The emulator plays `.sid` files the same way (`emulator/src/emu/sidcart.c`, shared with the firmware).
- **BASIC's files.** `LOAD`, `SAVE`, `BSAVE`, `VLOAD` and `DIR` use `/basic` on the card through the storage mailbox's `FOPEN`, `FCREATE` and `DIROPEN`. Names are matched without regard to case; reading tries the name, then `.prg`, then `.bas`; a name saved without an extension gets `.prg`, and is written under a temporary name and replaces the old file only when closed. `DIR` lists the files by name with their sizes. The card is used from inside the instruction that asks, so the machine (and core 1 with it) waits for it: a `LOAD` or `DIR` costs a few late lines, a `SAVE` a visible hitch of about 0.3 s while FAT writes the file, its table entries and the rename.
- **Carts in the firmware.** The firmware can still hold carts of its own (`CONSOLE_CARTS`, none by default); the launcher lists them before the card's.
- **Copying carts to the card over USB.** In the launcher, Ctrl-U on the USB serial port starts an upload to `/carts`: `NAME\nSIZE\n`, answered `OK` or `ERR reason`, then the bytes in 4 KB blocks, each answered `.` once written, and `DONE` at the end. The file is written under a temporary name and replaces the old one only when whole; since the console has no clock without the network, an upload also drops the slot's copy of a cart of that name. `tools/sdput FILE...` does this from the computer (about 100 KB/s); `tools/sdput --to FOLDER FILE...` puts the files in `/carts/FOLDER`, made if it isn't there (the name sent is `FOLDER/NAME`).
- **Listing and removing over USB.** Also in the launcher: Ctrl-L `FOLDER\n` (empty for `/carts` itself) answers a `FILE NAME SIZE` or `DIR NAME` line for each entry, then `DONE`; Ctrl-R `NAME\n` removes that cart (with the Mac's `._` file beside it, and the slot's copy of it) or an empty folder, answered `DONE` or `ERR reason`. `tools/sdput --ls [FOLDER]` and `tools/sdput --rm NAME...` use them.

**Cart file.** A header plus tagged chunks; a loader skips chunks it does not know.

| Chunk | Personality | Max size | Contents |
| --- | --- | --- | --- |
| `HEAD` | Both | 128 B | Magic `RCRT`, version, personality (`6502` or `LUA`), title, author, cart ID, flags (e.g. uses network) |
| `ROM` | 6502 | 2 MB | ROM banks 3–130, 16 KB each; entry point in bank 3 |
| `RAM` | 6502 | 166 KB | Initial contents for fixed RAM and RAM banks, as (address, length, data) records |
| `CODE` | Lua | 64 KB | Lua source or bytecode |
| `VRAM` | Both | 124 KB | Initial VRAM image: tiles, maps, sprites, palette |
| `MUS` | Both | 16 KB | Songs and SFX loaded at start, in the kernal music driver's format |
| `PCM` | Both | 64 KB | Samples loaded at start for the PCM voices |
| `LABL` | Both | 12 KB | 128×96 cover image shown in the launcher |
| `ADIR` | Both | 32 KB | Asset directory: up to 1,024 entries of 32 B (15-character name, type, offset, length) |
| `ADAT` | Both | Limited by FAT32 (4 GB) | Asset data, each entry aligned to a 512 B SD sector |

**Assets.** Levels, extra tile sets, music, samples or code overlays go in `ADAT` and are loaded by name at runtime. A 6502 program writes the name to memory, points `ST_ADDR` at it and issues `OPEN`, then `READ` into RAM, a RAM bank, or VRAM with `LOAD_VRAM`. Lua uses `asset.load(name, target)`. Asset types are hints for tools only; the runtime treats every asset as bytes. An entry whose offset and length reach outside `ADAT` (a damaged cart) is not found, on the console and in the emulator.

- **Speed (estimate, to measure at milestone 8).** SD over SPI should sustain roughly 1–2 MB/s: an 8 KB RAM bank in a few milliseconds, a full 124 KB VRAM set in under 0.1 s. Fine between levels or rooms, not for per-frame streaming.
- **Blocking.** A load runs on core 0 and pauses the CPU personality; core 1 keeps video and audio running, so a loading screen or music can play.
- **Where carts can live.** On the microSD card, run through flash's cart slot (above). A built-in volume in flash for carts that work without a card is still planned.
- **PSRAM builds.** With 2 MB of RAM banks, a cart can preload assets at start and copy them to VRAM at memory speed.

**Saves.** Up to 8 KB per cart, written through the storage mailbox (6502: OPEN `SAVE`, then READ, SEEK and WRITE; CLOSE stores it) or `save(s)` and `saved()` (Lua). Saves go to microSD when a card is present, as `/saves/NAME.sav` for `/carts/NAME.cart` (or a cart in the firmware of that name); the new file is written whole before it replaces the old one, so a save cut short by a pulled card or lost power leaves the previous save. A 65C02 cart's save is written at the next frame start after CLOSE, with the cart paused for the few milliseconds the card takes; a Lua cart's `save()` writes at once and returns whether it worked. Without one they go to flash; flash is not executable during the write, so the running cart pauses for it while core 1, running from SRAM, keeps video and audio going.

## Lua personality and RAM budget

In Lua mode the 6502's RAM is handed to the Lua heap and the game drives the same chips: `peek`/`poke` on I/O page addresses behave exactly as 6502 loads and stores, and a thin helper library wraps common register sequences.

- **Raw access.** `peek`, `poke`, `peek16`, `poke16` on `$9F00`–`$9FFF`; `vpeek`, `vpoke` and `vcopy` for VRAM through the data ports.
- **Helpers.** `spr`, `layer`, `scroll`, `pal`, `cls`, `rect`, `line`, `tri`, `blit`, `sfx`, `music`, `sample`, `mat`, `transform` — each is a few register writes, so a Lua prototype can be ported to assembly one routine at a time.
- **Frame model.** `init()`, then `update()` and `draw()` once per VSYNC. Drawing helpers queue blitter jobs and return at once; `vpoke`, `vcopy`, `vload` and `text` first wait for the jobs before them, `vpeek` doesn't, and `wait()` waits for them all. Every job finishes before the frame is shown.
- **Interrupts.** `raster(line, fn)` runs `fn(line)` as the picture reaches a line (0–239); `raster()` stops it. One callback is registered at a time: it can move itself on by registering again (a later line, or 0 for the next frame), so one function can run every few lines. In it, `pal`, `spr` and `vpoke` above `$1FA00` change what is shown straight away, from that line on, rather than the next frame's copy. It runs between Lua instructions of `update()`/`draw()`, not between machine instructions. An error in it ends the cart like any other.
- **Heap.** 192 KB. The collector starts a cycle once the heap has grown by a quarter since the last (Lua's default waits for it to double), so a cart with a large live heap stays below the limit instead of running into it and collecting in an emergency, which on the console can fail when the heap is fragmented. String hashes use a fixed seed, so a cart allocates the same way on every run.
- **Building Lua carts.** The cart's code is source by default. A stable cart can carry a `-- bytecode: yes` line: the build then compiles it with `luac -s`, so the console doesn't compile it and its functions take less heap, at the cost of line numbers in error messages; take the line out and rebuild to get them back. Art a cart draws with code can be drawn at build time instead: the code between `-- ART BEGIN` and `-- ART END` lines runs once in the emulator, the VRAM range on the `-- art: ADDR LEN` line becomes the asset `art`, and the cart is built without that code, its `init()` loading the asset with `vload`. Both together take Lamplighter from 147 KB live at the start of `init()` to 93 KB, and its peak from the 192 KB limit to 143 KB.

```lua
function update()
  if btn(LEFT) then x = x - 1 end
  poke16(0x9F30, x)            -- layer 0 scroll X, same register as on the 6502
end

function draw()
  blit.fill(0, 200, 320, 40, 3) -- blitter FILL into the bitmap layer
  spr(0, 12, x, 120)            -- sprite 0 uses tile 12
end
```

**SRAM budget (520 KB)**

| Use | 6502 mode | Lua mode |
| --- | --- | --- |
| CPU address space | 64 KB | — |
| RAM banks (16 × 8 KB) | 128 KB | — |
| Lua heap | — | 192 KB |
| VRAM | 128 KB | 128 KB |
| Kernal ROM bank, resident | 16 KB | — |
| Cart ROM bank cache (4 × 16 KB) | 64 KB | — |
| Hot code in SRAM: core 1 chips + personality overlay | 32 KB | 32 KB |
| VDP line buffers, MXU matrices, chip state | 8 KB | 8 KB |
| APU state, PCM FIFOs, mix buffers | 8 KB | 8 KB |
| Firmware data, stacks, FatFs | 64 KB | 64 KB |
| Unallocated reserve | 8 KB | 88 KB |

**Decided:** the 6502-mode layout is final — 4 ROM cache slots, 128 KB VRAM, 16 RAM banks — and the remaining 8 KB stays unallocated as headroom. Lua mode keeps 88 KB spare, a candidate for a larger Lua heap.

## Pin map and bill of materials

The Pico 2 keeps only the high-speed and internal peripherals (DVI with HDMI audio, PWM audio, microSD) plus a narrow link to the I/O controller, leaving GPIO 3, 21, 22 and 28 free. DVI must use GPIO 12–19 because those are the only pins HSTX can drive. The I/O controller's own pins are listed in the I/O controller section.

| GPIO | Function | Peripheral |
| --- | --- | --- |
| 0, 1 | UART TX / RX (debug console) | UART0 |
| 2 | I/O controller RUN (reset), open-drain; released (no pulls) at boot, as the pad resets with its pull-down on | GPIO |
| 3 | Free (expansion) | — |
| 4 | Link TX → I/O controller GPIO 5 | UART1 TX |
| 5 | Link RX ← I/O controller GPIO 4 | UART1 RX |
| 6 | "Data waiting" interrupt from I/O controller GPIO 6 | GPIO |
| 7 | System button to ground, internal pull-up | GPIO |
| 8 | microSD MISO | SPI1 RX |
| 9 | microSD CS | SPI1 CSn |
| 10 | microSD SCK | SPI1 SCK |
| 11 | microSD MOSI | SPI1 TX |
| 12–19 | DVI: 4 TMDS differential pairs (3 data + clock) | HSTX |
| 20 | microSD card detect (PCB; free on the breadboard) | GPIO |
| 21, 22 | Free (expansion) | — |
| 25 | Status LED (on-board) | GPIO |
| 23 | On-board regulator mode, driven high (PWM mode, lower ripple) | GPIO |
| 26 | Audio out, left (to the RC filter) | PWM5 A |
| 27 | Audio out, right (to the RC filter) | PWM5 B |
| 28 | Free (ADC; reserved for reading the USB-C CC voltage) | — |

Flashing and debugging use no GPIOs: BOOTSEL is on the flash chip-select line, and SWD has dedicated pins. Every Pico 2 pin in use carries 3.3 V signals only; all 5 V connectors are on the I/O controller side. Power enters through the dedicated USB-C socket; the Pico 2's micro-USB port is for development only.

**Debug console.** The firmware's debug console runs on UART0 (GPIO 0/1, the debug UART header) and, at the same time, as a USB serial port (CDC, TinyUSB) on the Pico 2's micro-USB, so a single USB cable to a computer is enough to debug the main board without the I/O controller:

- **Output.** Logs, crash reports and the on-device monitor go to both.
- **Input.** Characters typed into the terminal drive the monitor, or are fed into the keyboard event queue as if they came from the I/O controller, so programs, BASIC and the system menu see real keypresses. Escape sequences stand in for pad buttons, so the system menu can be used with no pad attached.
- **Flashing.** Opening the USB serial port at 1200 baud reboots the Pico 2 into BOOTSEL, so `picotool` can flash it without the button.
- The USB device stack is interrupt-driven and runs on core 0, so core 1's video and CPU work is unaffected; the VSYS diodes let the cable stay connected with USB-C power on.

The I/O controller offers the same console for its own firmware on its UART0 header and its micro-USB port.

Exact TMDS pair-to-pin order follows whichever DVI breakout is used and is set in firmware. On the Pico DVI Sock used for the prototype, checked on a TV with the pico-examples HSTX demo: TMDS lane D0 (blue) on GPIO 12/13, clock on 14/15, D2 (red) on 16/17 and D1 (green) on 18/19, each pair with + on the lower pin. (CircuitPython's `picodvi` names the red and blue pins the other way round, so its colour bars only come out right with red given GPIO 12/13.) Other breakouts, or other versions of the Sock, may differ, so the firmware keeps the order as a setting.

[`schematic.svg`](schematic.svg) shows every connection of the breadboard prototype: power input, both boards, the peripherals and the connectors.

**Bill of materials (breadboard prototype)**

| Qty | Part | Notes |
| --- | --- | --- |
| 1 | Raspberry Pi Pico 2 (or Pico Plus 2 for PSRAM) | Main board |
| 1 | DVI/HDMI breakout for Pico (e.g. Pico DVI Sock) | Wired to GPIO 12–19 |
| 1 | Audio line out: per channel 220 Ω + 47 nF, then 2.2 kΩ + 4.7 nF (two-stage RC low-pass), 10 µF DC-blocking capacitor and 10 kΩ to ground; a 3.5 mm stereo jack | From GPIO 26 (left) and 27 (right); HDMI audio needs no parts |
| 1 | microSD SPI breakout, 3.3 V |  |
| 1 | Raspberry Pi Pico 2 W (RP2350 A4 or later) | I/O controller: pads, USB host, Bluetooth, Wi-Fi |
| 2 | SNES-style controller + socket | Powered at 5 V |
| 1 | 4-channel BSS138 level shifter module | CLOCK, LATCH and both DATA lines between the I/O controller (3.3 V) and the pads (5 V); discrete BSS138s with 4.7 kΩ pull-ups on the PCB |
| 1 | USB-A socket + 500 mA polyfuse, 2 × 22 Ω, 2 × 15 kΩ | Keyboard, mouse, USB pads or a hub, on PIO-USB: series resistors on D+/D−, pull-downs to ground |
| 1 | Momentary push button | System button, to Pico 2 GPIO 7 |
| 2 | Schottky diode | On each Pico's VSYS input |
| 1 | Debugprobe (or a second Pico running it) | SWD flashing and debugging |
| 1 | USB-C power socket with 5.1 kΩ CC pull-downs, polyfuse, TVS diode, 3 × 22 µF ceramic capacitors (optional switch and LED) | Any USB-C charger offering at least 1.5 A (3 A recommended); powers both boards, the pads and the USB-A port |
| — | Breadboard, jumper wires |  |

### PCB version

**Not yet verified.** The PCB design in [`hardware/`](hardware/) has not been tested on hardware and may need updating once breadboard testing is complete.

The PCB replaces the breakout modules with discrete parts on one board. The Pico 2 and the Pico 2 W stay plug-in boards: the Pico 2 W carries the radio's certification and a tuned antenna, a bare RP2350 would add its own flash, crystal and power design for no saving at hobby volumes, and both boards are fitted after the carrier is assembled.

| Block | Breadboard | PCB |
| --- | --- | --- |
| Pico 2 | Board on headers | The same module, plugged into two 1×20 sockets, so it is fitted after the board is assembled. A Pico 2 that already has a [Pico DVI Sock](https://github.com/Wren6991/Pico-DVI-Sock) also fits, in 1×15 sockets (pins 1–15 and 26–40): its Sock then sits over the board's HDMI socket and carries the video instead |
| I/O controller | Pico 2 W on headers | The same Pico 2 W, plugged into two 1×20 sockets beside the Pico 2, its antenna at the board edge over a copper keep-out; its own Schottky diode into VSYS, its 3V3 pin feeds the low side of the level shifters |
| Level shifter | 4-channel BSS138 module | Four BSS138s, 4.7 kΩ pull-ups on both sides, 100–330 Ω series resistors at the pad sockets |
| Audio | RC filters and jack on the breadboard | The same two-stage RC filters, DC-blocking capacitors and 10 kΩ bleeds, placed between the main Pico's socket rows by GPIO 26/27 so the PWM carrier stays on short traces, and the SMD 3.5 mm stereo jack on the front edge |
| microSD | SPI breakout | Generic push-push socket with card detect (TF-01A type, LCSC C91145) on the Pico 2's 3.3 V, pull-ups on the data lines (including the unused DAT1 and DAT2), decoupling; card detect to GPIO 20 |
| Video | Pico DVI Sock | The Sock's circuit on the board: an HDMI Type A socket on the rear edge (Amphenol 10029449-111RLF) and 270 Ω in series with each of the eight TMDS lines, in the Sock's pin order, so the firmware is the same; the pairs short, on the top layer over unbroken ground; HDMI pin 18 gets +5 V through a 500 mA PTC fuse |
| Protection | Polyfuses and one TVS diode | Also ESD diode arrays on USB-A and both SNES ports, and a TVS on the USB-C input |

**Power.** There is no audio chip and so no separate audio supply: the PWM line out takes its level from the Pico 2's own 3.3 V rail, whose ripple the firmware keeps low through GPIO 23 (see Audio output). The microSD card runs from the Pico 2's 3.3 V, well inside its 300 mA. The Schottky diode on VSYS can become a P-channel MOSFET ideal diode, as the Pico 2 datasheet suggests, to drop less voltage.

## Toolchain and roadmap

Firmware is C on the Pico SDK 2.x; the chips and personalities are portable C so the same code builds a desktop emulator (SDL2) with a debugger, and cart code is built with existing 6502 tools.

- **Cart development (6502).** cc65 suite (`ca65` assembler, `cc65` C compiler, `ld65`) with supplied linker configs for carts and for .prg programs with a BASIC stub, plus include files naming every register; llvm-mos as a second C target once a platform definition exists.
- **Cart development (Lua).** Any editor; the emulator hot-reloads Lua on save.
- **Emulator and debugger.** Breakpoints and single-step, memory and RAM-bank viewer, VRAM/tile/sprite/palette viewer, live chip register views, per-frame cycle profiler (CPU, blitter, MXU).
- **On-device monitor.** ROM bank 1: inspect and edit memory, disassemble, jump — over the debug console (UART or USB serial, see Pin map) or on screen.
- **Cart packer and push.** `cartpack` builds a `.cart` from assembled ROM banks or Lua, plus PNG graphics and music files; `cartpush` sends it to the console over Wi-Fi.
- **I/O controller firmware.** Pico SDK on the Pico 2 W, with TinyUSB, Pico-PIO-USB, BTstack, Bluepad32 and lwIP; flashed over its own micro-USB port or SWD during development, and over Wi-Fi afterwards.

**Milestones**

1. **Video bring-up.** DVI test pattern, then a one-layer VDP scanline compositor; then HDMI data islands with a test tone, checked on several TVs and a DVI monitor.
2. **65C02 core.** Pass Klaus Dormann's 6502/65C02 functional tests; benchmark to fix the clock (150 vs 252 MHz host, 8 vs 4 MHz guest), comparing the interpreter in SRAM against flash and measuring the cost of a ROM bank cache miss.
3. **USB host spike (in parallel).** Pico 2 W with PIO-USB, a hub, a keyboard, a mouse, a single-dongle wireless set and one USB pad, including a low-speed keyboard and mouse behind the hub, with Wi-Fi and Bluetooth running at the same time. It fixes the system clock and confirms the RAM budget. This retires the biggest I/O risk early.
4. **VDP complete.** Two layers, sprites, palette, raster IRQ, display list.
5. **I/O controller v0 and kernal v0.** Link protocol, SNES pads, reset, IRQ dispatch, text out; first assembly demo.
6. **Blitter** with its cycle cost model.
7. **APU** and the kernal music driver, out through HDMI and the PWM line out.
8. **MXU.** Scalar ops, then matrices and vertex batches; spinning flat-shaded cube demo.
9. **Storage.** Cart loader, flash cart slot, assets, launcher, saves; then the BASIC port (I/O hooks, MXU floating point, console commands) and the boot rule.
10. **System menu.** Button, freeze and resume, controller slots.
11. **USB keyboard, mouse and pads** through the I/O controller. Keyboards, mice and pads work; hubs are untested.
12. **Wi-Fi.** Modem registers, `cartpush`, NTP, firmware updates over Wi-Fi for both Picos. Done: joining a network, the Wi-Fi page, `cartpush`, the terminal and I/O log over Wi-Fi (`tools/console`), firmware updates over Wi-Fi (`tools/fwpush`), the clock from NTP, and the modem for carts.
13. **Bluetooth.** Pairing page; Bluetooth keyboards, mice and pads through Bluepad32. Pads and the Controllers page (slots, pairing, forgetting) work, a PS4 pad tested; keyboards and mice are written but untested.
14. **Desktop emulator and debugger,** cc65 config, `cartpack`. Emulator v0 exists in `emulator/` with the debugger, kernal and music driver, monitor, BASIC, launcher, system menu, modem and the Lua personality (see below).
15. **Lua personality** on the same chips.
16. **Hardware v2.** Custom PCB and enclosure (see PCB version).

## Emulator v0 decisions

The desktop emulator in `emulator/` implements the register map. Where this spec left a detail open, the emulator settles it as below. Each point is a proposal for the spec and can still change.

**Timing**

- A frame is 525 DVI lines × 254 CPU cycles = 133,350 cycles (8.001 MHz effective). A logical scanline spans two DVI lines, vblank starts at DVI line 480, and `SCANLINE` counts 0–262.
- The VDP renders each scanline at its start, after applying that line's display-list entries and raising its LINE IRQ, so changes made in a LINE handler show from the next line.

**Memory, interrupts and boot**

- CPU reads of `$FFFA`–`$FFFF` always come from ROM bank 0. The kernal's vectors point at RAM stubs at `$0310` (IRQ and BRK, through `IRQ_VEC` at `$0300`) and `$0313` (NMI, through `$0304`), so interrupts work whichever ROM bank is mapped.
- Code in a cart bank calls the kernal through `KCALL` at `$0340`, with the target in `$033E`: it maps bank 0, calls the routine and restores the cart bank. Routines that read through a pointer need their data in RAM.
- The firmware hands over by setting `BOOT_MODE` at `$0204` (1 = cart, entry `$C000` of bank 3; 2 = program at `BOOT_ADDR`, `$0205`) before releasing reset. A `.prg` whose first BASIC line is `SYS n` starts at n.

**VDP**

- Tile map cell: bits 0–9 tile, 10 flip H, 11 flip V, 12–15 palette offset (× 16). In 1 bpp the nibble is the foreground colour 0–15 itself, which the text layer uses.
- The leftmost pixel is in the most significant bits (high nibble first at 4 bpp). Colour 0 of a tile, bitmap or sprite is transparent, and the backdrop is the `BORDER` colour.
- Step index table: 0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 320, 640, 40, 80, 160, 512.
- Display-list entry: 4 bytes, uint16 line, I/O register (low byte of `$9Fxx`), value; sorted by line and ended by line `$FFFF`. Any I/O register can be written, so data-port writes change palette entries per line.
- Bitmap layers ignore scroll. Where sprites overlap, the lower index wins; overlapping sprites whose collision masks share a bit raise SPRCOL at vblank.
- Boot VRAM: text map `$1E000` (64 × 32 cells), font `$1F000`, display list `$1F800`. The 80-column text map is `$1D000`–`$1EFFF` (128 × 32 cells).
- The emulator's frame is 640×240 RGB565, as the Pico's line buffers hold it (a 320-wide line has each pixel twice); `--png` screenshots are 640×480, as sent over DVI, and the launcher and system menu are drawn at 320×240 and doubled.

**Blitter**

- GO snapshots the registers and computes the cost; the pixels land at the completion cycle. GO with the queue full stalls the CPU until the running blit ends.
- With `SRC` bit 23 set, `COPY` and `KEY` also read CPU memory; `DMA` always does. Reads continue across RAM banks.

**MXU**

- Results are bit-identical on every host: fixed-point trig uses a 1,025-entry quarter-wave table, `ATAN2` uses CORDIC, and float functions are series built only from IEEE basic operations, compiled with `-ffp-contract=off`.
- Integer formats: `SIN`/`COS` return 2.14 (±16,384), `SQRT` the integer root, `RSQRT` a 16.16 value; `LOG`/`EXP` set the domain error. `CMP` returns −1, 0 or 1 as int32. int16 `ADD`/`SUB`/`NEG`/`ABS` wrap to 16 bits and flag overflow.
- Matrix slots hold 16.16 values unless `FMT` is float32. `MPERSP` assumes a 4:3 aspect. A vertex batch writes int16 x, y, z (6 bytes per vertex); viewport mapping sends x to 0–320, y to 240–0 and depth to ±32,767.
- Costs missing from the cost table: `NEG`, `ABS`, `CMP`, `FLOOR` and integer `ADD`/`SUB` 2 cycles; `MTRANSPOSE` and `MPERSP` 16; `MINVERT` 96.

**APU**

- Attack times for nibbles 0–15: 2, 8, 16, 24, 38, 56, 68, 80, 100, 250, 500 and 800 ms, then 1, 3, 5 and 8 s. Decay and release take three times as long.
- The filter is a state-variable filter in zero-delay-feedback form, in 8.24 fixed point from generated coefficient tables (`tools/apu_tables.py`), so it is bit-identical everywhere. Resonance n gives Q = 0.707 × 2^(2n/15), from 0.71 (−3 dB at the cutoff) to 2.83 (+9 dB). Cutoffs above 10.5 kHz act as 10.5 kHz, below the 11,025 Hz Nyquist limit. With no mode bit set, voices routed to the filter are silent, as on the SID.
- The noise generator is clocked 16 times per oscillator cycle. Sync and ring modulation use voice n − 1 (voice 0 uses voice 3).
- The PCM half-empty IRQ fires when a FIFO drops below 1,024 samples.

**Storage mailbox**

- `OPEN` returns the file size in `ST_LEN` and `ST_BANK` (bits 16–23); `SEEK` takes its position from the same registers. `READ` continues into the next RAM bank past `$BFFF`.
- Error codes: 1 not found, 2 bad handle, 3 read-only, 4 no space, 5 no free handle.
- BASIC's file commands (7–10) take a name of up to 31 characters at `ST_ADDR`. Names match without regard to case; FOPEN tries the name as given, then with `.prg`, then with `.bas`, and FCREATE adds `.prg` when the name has no extension. The DIROPEN listing has one `NAME  SIZE` line per file, ending in CR. START looks in `/basic` and the folder above it, then switches programs at the end of the frame.
- The emulator charges 2,000 cycles plus 5 per byte (about 1.5 MB/s) as CPU stall.

**BASIC (emulator v0)**

- **Source.** Michael Steil's ca65 reconstruction of Microsoft BASIC for 6502 ([mist64/msbasic](https://github.com/mist64/msbasic), BSD 2-clause) at the 2C level (the base of its W65C816SXB build), with the console's target in `emulator/rom/basic`. Changes to the shared sources are guarded by `.ifdef PICO`, or `CONFIG_FP32` for the float32 numbers.
- **Floating point.** On the MXU as described above (`pico_float.s`). A variable's value is 4 bytes, a string's descriptor 3 and an integer 2; `FOR` frames and the expression stack keep Microsoft's 5-byte format. An MXU error becomes BASIC's: divide by zero `?DIVISION BY ZERO`, overflow (or a result of 2<sup>127</sup> or more) `?OVERFLOW`, a domain error (`LOG` of 0 or less, `SQR` of a negative) `?ILLEGAL QUANTITY`. `FMT` is set before every operation, so a program's own MXU use can't upset BASIC's; nothing else uses the MXU. Measured against the 5-byte package on the emulator, loops of `+`, `-` and `*` run at the same speed (an empty `FOR` loop 2% slower), `/` 17% faster, `STR$` 14% faster, `SIN` and `SQR` 6.7 times, `^` 5.2 times, `LOG` and `EXP` 4.5 times as fast.
- **Memory.** Program text from `$0401` (`$0400` holds 0) to `$9DFF`: 39,423 bytes free. `$9E00`–`$9EFF` is BASIC's file buffer. BASIC's zero page runs from `$02` to `$E8` (the input buffer is `$15`–`$64`), plus `$F0`/`$F1`; BASIC's variables in kernal RAM are at `$0238`–`$026F`.
- **Boot.** The kernal copies two trampolines to `$0220` (they switch the ROM window, so they run from RAM), checks for the signature `MSB` at `$C003` of bank 2, and jumps to `$C000` there. With bank 2 empty it shows its banner as before.
- **Tokens.** Statements keep Commodore's token numbers where both have the keyword (`DATA` `$83`, `PRINT` `$99`, `SYS` `$9E`, `NEW` `$A2`), so the usual `10 SYS 1037` stub tokenizes as on a C64. Slots Commodore used for file I/O hold console statements. The console's own statements follow `NEW` (`LINE` `$A3` to `WIDTH` `$AA`); adding one moves the tokens after it (`TO`, `THEN`, the operators, the functions) up by one, so a `.prg` saved before `WIDTH` was added lists wrongly, while `.bas` text is unaffected. The keyword table is longer than 256 bytes, so the tokenizer and `LIST` walk it with a zero-page pointer.
- **Keyboard.** Letters outside quotes become capitals as they are typed. Esc is the BREAK key. `GET` does not wait; keys typed while a program runs wait in an 8-key queue. The line editor takes up to 79 characters (a whole 80-column line, less the column the cursor waits in before Return; longer lines, typed or loaded from `.bas` text, are cut there) and has a blinking cursor, drawn through a new kernal entry at `$FF30` (draw character A at the cursor without moving it).
- **Printing.** Comma zones are 14 columns wide (Microsoft's, not Commodore's 10); a comma with no zone left on the line starts a new one, and BASIC's column count wraps where the kernal wraps the line, so `TAB` and `POS` stay right on a wrapped line. `WIDTH 80` sets the width BASIC counts with and switches the kernal to 80 columns; `WIDTH 40` switches back.
- **Graphics.** At start BASIC turns layer 0 into a 4 bpp 320×240 bitmap at VRAM `$00000`, cleared to colour 0 (transparent) under the text layer. At 80 columns the bitmap isn't shown, but `LINE`, `BOX` and `BLIT` still draw on it, and it shows again after `WIDTH 40`. `LINE` and `BOX` draw on it with colours 0–15; `BOX` with a nonzero fill argument fills, clipped to the screen. `BLIT` copies within VRAM in that bitmap's layout (4 bpp, 160 bytes per row; width in pixels, height in rows).
- **Arguments.** `SPRITE n, x, y, graphics [, flags]`: graphics is the VRAM address ÷ 32 (+32,768 for 8 bpp), flags is attribute byte 6 + 256 × byte 7 (default 12 + 256 × 5: in front, 16×16). `SOUND voice, freq, vol, wave [, adsr]`: adsr is `ATK_DEC` × 256 + `SUS_REL`; volume 0 releases the voice, otherwise the envelope restarts. `JOY(n)` takes slot 1 or 2.
- **Files.** `/basic` is a folder on the desktop: `basic/` next to the loaded program, or in the current folder, or `--basic-dir`. `LOAD` decides between `.prg` and text from a `.bas` name or the first byte (a digit, space or line end means text). Text loads replace the program and are read through the line editor, so they behave exactly as if typed. `SAVE"name.bas"` writes `LIST` output with LF line ends.
- **New errors.** `?NOT FOUND ERROR` and `?FILE ERROR` (the message table is indexed by an 8-bit register, so they are short).

**Kernal**

- Jump table: `$FF00` CHROUT, `$FF03` CLS, `$FF06` PADREAD, `$FF09` SETCOLOUR, `$FF0C` PLOT, `$FF0F` GETKEY, `$FF12` PRINT, `$FF15` MUSIC_PLAY, `$FF18` MUSIC_STOP, `$FF1B` SFX_PLAY, `$FF1E` PCM_PLAY, `$FF21` MUSIC_TICK, `$FF24` PCM_STOP, `$FF27` MONITOR, `$FF30` CURSOR (BASIC's cursor), `$FF33` TEXTMODE (A = 40 or 80: sets up layer 1 for that many columns, hi-res at 80, and clears the screen). CHROUT preserves A, X and Y.
- Kernal RAM: `$0204`–`$0219` boot, pads and text state (`$0219` the text width, 40 or 80); `$021A`–`$027F` BASIC; `$0280`–`$02B7` music driver; `$02B8`–`$02FF` monitor; `$0300`–`$03FF` vectors and RAM code (interrupt stubs, KCALL, and helpers the music driver and monitor patch, at fixed addresses).
- The default IRQ handler acknowledges every source and runs the music driver on VSYNC. If the interrupt was a `BRK`, it saves the registers and opens the monitor instead; leaving the monitor continues after the `BRK`.

**Music driver**

- A cart's `MUS` chunk (16 KB at most) is loaded into RAM banks 14–15 and its `PCM` chunk (64 KB at most) into banks 6–13, so carts that use them give up those banks.
- `MUS` data: song count, instrument count, then 9 bytes per song (speed in frames per tick and four channel offsets), 6 bytes per instrument (`WAVE`, `ATK_DEC`, `SUS_REL`, `VOLUME`, sync/ring bits, reserved), then the channel streams: `$00`–`$5F` note (C0 up) and length in ticks, `$60` rest, `$61` instrument, `$62` volume, `$63` loop point, `$64` jump to the loop point, `$65` end, `$66` play a PCM sample on voice 4.
- Channels 1–4 play on APU voices 0–3. A sound effect (channel 1 of any song) borrows voice 3 until it ends; the music channel there keeps its place silently.
- `PCM` data: sample count, then 5 bytes per sample (offset, length, `PCM_RATE` value), then signed 8-bit samples. The driver fills the 2 KB FIFO and tops it up with 1 KB whenever it is half empty.
- Tools: `mus.py` compiles a text format with MML channels; `pcm.py` packs WAV files.

**Modem**

- Hayes-style commands: `AT`, `ATI`, `ATE0`/`ATE1` (echo, on by default), `ATZ`, `ATH`, `ATO`, and `ATDT host:port` (port 23 if omitted), which replies `CONNECT` or `NO CARRIER`. `+++` written after a one-second pause, then followed by another, returns to command mode with `OK`; the remote end closing gives `NO CARRIER`.
- Network access: a cart needs flag bit 0 in `HEAD`; programs without a cart header (`.prg`, raw ROMs) are allowed. The system menu can change it for the running cart. `MDM_STATUS` bit 7 is set when the host has a network.
- Received data raises the I/O IRQ when `MDM_CTRL` bit 0 is set. The emulator moves data once per frame, so its timing is not deterministic.

**Monitor (ROM bank 1)**

- Commands: `R` registers, `M [addr [end]]` dump, `D [addr]` disassemble, `: addr bytes` write, `F start end byte` fill, `G addr` go, `K n` and `B n` pick the ROM and RAM bank shown, `X` leave, `?` help. It never uses zero page; the I/O page shows as `..` because reading registers can change them.

**Launcher, system menu and debugger (firmware screens)**

- The launcher lists the `.cart`, `.sid` and `.prg` files in a folder with title, size, a network note and the `LABL` cover, and the folders in it, one level down as on the card (A opens one, B goes back). The system menu has resume, reset, quit to launcher, controller slots (swap), fullscreen and volume, network access for the running cart, and system information. Both pause the CPU and draw over the frame.
- The desktop debugger can stop at breakpoints (by address, in whatever bank is mapped), step one instruction or one frame, and shows registers, disassembly, stack, memory in any bank, the VDP state (layers, palette, sprites, tiles), the other chips, and a per-frame profile of CPU, waiting, blitter and MXU cycles. It works on the emulator's frame loop, which can stop mid-frame and resume.

**Lua personality (emulator v0)**

- A Lua cart has personality 1 in `HEAD` and its source in the `CODE` chunk (64 KB). The 6502 is halted. `init()` runs once; `update()` then `draw()` start in the vertical blank, once the previous frame's have finished.
- Lua runs in machine time, as on the console, where it takes most of a frame: a VM instruction costs about 1.25 cycles and a chip access 8, plus any wait for the blitter, so a frame's `update()` and `draw()` go on while the next picture is drawn. A cart that draws into a buffer on show therefore puts each change together off screen (spare VRAM) and copies it in with one blit; otherwise the screen shows it half drawn.
- Layer 0 is a 4 bpp 320×240 bitmap, double buffered at VRAM `$00000` and `$09600`. In the vertical blank the finished buffer is shown and drawing goes to the other, so nothing tears. The palette and the sprite table (VRAM `$1FA00`–`$1FFFF`) are buffered the same way: `pal`, `spr`, `vpoke` and the other VRAM helpers change a copy, shown with the finished buffer.
- Helpers: `peek`/`poke`/`peek16`/`poke16` (I/O page only), `vpeek`/`vpoke`/`vcopy`, `vload(asset, addr)`, `wait()`; `save(s)` (a string of up to 8 KB, the cart's save; returns whether it was kept) and `saved()` (the save, or `nil`); `cls(c)`, `rect(x, y, w, h, c)`, `line`, `tri` (blitter jobs on the back buffer) and `text(s, x, y, c)`; `pal(i, r, g, b)`; `spr(n, tile, x, y [, flags])` with 16×16 4 bpp tiles at VRAM `$14000` + tile × 128, defined with `sprdef(tile, rows)`; `btn(b [, pad])`, `btnp(b)` with constants `A`, `B`, `X`, `Y`, `L`, `R`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `START`, `SELECT`; `sound(voice, hz, wave [, vol, atk_dec, sus_rel])`, `quiet(voice)`; `music(n)` (song n of the cart's `MUS` chunk; `music()` stops), `sfx(n)` (song n's first channel on voice 3), `sample(n [, voice])` (sample n of the `PCM` chunk on voice 4 or 5; `sample(nil [, voice])` stops); `raster(line, fn)`; `frame()`.
- Only the base, string, table, math, utf8 and coroutine libraries are available; the heap is limited to 192 KB; `math.random` starts from a fixed seed. Errors are shown on screen.
- The music driver is the kernal's, ported to C: it reads the cart's `MUS` and `PCM` chunks where they are (banks 14–15 and 6–13 in the emulator, flash on the console) and ticks in the vertical blank, as the kernal's does. Songs and samples are numbered in their files' order.
- The raster callback runs, in the emulator, at the start of the DVI line before the line, its instructions costing machine time like any other Lua code's. The console runs Lua in real time ahead of core 1: a callback runs about 24 DVI lines before its line, from a timer interrupt (a hook between Lua instructions) or while Lua waits, and its chip writes are stamped with its line's time, so core 1 applies them there. Core 1 draws a frame's first 16 lines at once as the vertical blank starts, so the callbacks for lines 0–15 run before that, after every other line's of the frame before; line 0's writes land just after the frame's palette and sprites are copied in.
- On the console a Lua frame starts in two steps: the finished buffer, palette and sprites once core 1 has drawn the last line, then `update()` and `draw()` once it has started the next frame, so their blits don't hold it up as the frame starts. In Lua mode the program may run up to 150 DVI lines ahead of core 1 (60 for the 6502).

**Cart file**

- Chunks are a 4-character tag, a uint32 length and the data, all little-endian. `HEAD` comes first: `RCRT`, version, personality (0 = 6502, 1 = Lua), uint16 flags (bit 0 network, bit 1 autoboot), title (32 bytes at offset 8), author (32 bytes at 40) and a uint32 cart ID at 72.
- `RAM` records: uint16 address, bank, uint16 length, data. `VRAM` records: uint32 address, uint32 length, data. `ADIR` entries: name (16 bytes), type, 3 reserved bytes, uint32 offset from the start of the `ADAT` data, uint32 length.
- `LABL` is the launcher's 128×96 cover, one byte per pixel in the default palette. `MUS`, `PCM` and `CODE` are described above.

## Open decisions

Each lists the current default.

- [ ] **CPU clock:** 8 MHz (X16-like) or 4 MHz (safer on stock clocks, closer to a C64)? Default: 8 MHz, confirmed by the milestone 2 benchmark.
- [ ] **VRAM access style:** ports only (VERA-like, current spec) or also an 8 KB VRAM window in CPU space? Default: ports only.
- [ ] **MXU number format default:** 16.16 fixed or float32? Default: 16.16 fixed.
- [ ] **Blitter scope:** keep `TRI` flat-fill only, or add textured or Gouraud triangles later? Default: flat only for v1.
- [ ] **Four players:** add pad slots 3 and 4 in the reserved I/O space? Default: two slots in v1.
- [ ] **Network access default:** allow carts that declare network use automatically, or ask the first time? Default: ask the first time.
- [ ] **Flash for A/B updates:** safe Pico 2 updates over Wi-Fi need two 512 KB firmware partitions, which halves the built-in cart volume to 512 KB. Default: keep A/B updates; a 16 MB flash board would remove the trade-off.
- [ ] **Form factor:** TV console (DVI) or handheld (SPI LCD)? Default: TV console.
- [ ] **Headphone amplifier:** add a small amplifier after the PWM filter so headphones play at full volume? Default: none in v1; the jack is a line out.
- [ ] **Name and licence:** console and chip names, cart extension, open-source licence.

## Sources

Checked Nov 23, 2026.

- [RP2350 datasheet](https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf): GPIO fault tolerance (tables 1673, 1674, 1680), XIP cache, UART1 on GPIO 4/5, A/B partitions and try before you buy (sections 5.1.7, 5.1.17).
- RP2350 datasheet, checked Nov 27, 2026: erratum RP2350-E9 (pad leakage on A2, overcome only by a pull-down of 8.2 kΩ or less).
- [Pico-PIO-USB readme](https://github.com/sekigon-gonnoc/Pico-PIO-USB): low- and full-speed host, hubs, one PIO block, 22 Ω series resistors.
- [Bluepad32 readme](https://github.com/ricardoquesada/bluepad32): Pico W and Pico 2 W support all listed controllers (DualSense, DualShock 4, Switch Pro, Wii, Xbox Wireless and more); the ESP32-S3 only a subset.
- KiCad 10 footprint `Module:RaspberryPi_Pico_W_SMD`: Pico 2 W antenna keep-out.
- [Adafruit: Super Nintendo USB controller](https://learn.adafruit.com/super-nintendo-usb-controller?view=all): SNES pads at 3.3 V.
- [Microsoft BASIC for 6502, v1.1](https://github.com/microsoft/BASIC-M6502): MIT-licensed source ([announcement coverage](https://www.theregister.com/2025/09/04/microsoft_open_sources_6502_basic/)).

## Appendix: Register map

Every chip register in the I/O page at `$9F00`–`$9FFF`, plus the VRAM-resident sprite table. Multi-byte values are little-endian. Draft v0: bit assignments will change as milestones land.

### System — `$9F00`–`$9F0F`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9F00` | `IRQ_STATUS` | R, write 1 to clear | bit 0 VSYNC, 1 LINE, 2 SPRCOL, 3 BLIT, 4 TIMER (either timer), 5 IO (key event, mouse button change or modem data), 6 APU, 7 MXU |
| `$9F01` | `IRQ_ENABLE` | R/W | Same bits as `IRQ_STATUS` |
| `$9F02`–`$9F03` | `TIMER0` | R/W | 16-bit reload value; counts CPU cycles ÷ 8 |
| `$9F04`–`$9F05` | `TIMER1` | R/W | As `TIMER0` |
| `$9F06` | `TIMER_CTRL` | R/W | bits 0–1 run T0/T1; bits 2–3 one-shot T0/T1; bits 4–5 T0/T1 fired (read; write 1 to clear) |
| `$9F07` | `FRAME` | R | Increments at each VSYNC |
| `$9F08`–`$9F0B` | `CYCLES` | R | 32-bit CPU cycle counter, latched when `$9F08` is read |
| `$9F0C` | `MACHINE_ID` | R | High nibble personality (0 = 6502, 1 = Lua); low nibble spec version |
| `$9F0D` | `RNG` | R | Random byte |
| `$9F0E` | `SYS_CTRL` | W | bit 0 return to launcher; bit 1 soft reset |
| `$9F0F` | `DEBUG_OUT` | W | Byte sent to UART and the emulator console |

### Input — `$9F10`–`$9F17`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9F10` | `JOY_CTRL` | R/W | bit 0 latch (write 1 then 0 to snapshot both pads); bit 7 auto-read enable (0 at reset) |
| `$9F11` | `JOY1_SERIAL` | R | Next button of pad 1 in bit 0 (1 = pressed), then shifts; order B, Y, Select, Start, Up, Down, Left, Right, A, X, L, R, four 0s, then 1s |
| `$9F12` | `JOY2_SERIAL` | R | As `JOY1_SERIAL`, for pad 2 |
| `$9F13` | — | — | Reserved |
| `$9F14`–`$9F15` | `JOY1_AUTO` | R | Auto-read snapshot of pad 1, latched at vblank: bit 0 B … bit 11 R (serial order), 1 = pressed; 0 when auto-read is off |
| `$9F16`–`$9F17` | `JOY2_AUTO` | R | As `JOY1_AUTO`, for pad 2 |

### Storage mailbox — `$9F18`–`$9F1F`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9F18` | `ST_CMD` | W | 1 OPEN (asset name from the cart's ADIR, or SAVE for the cart's save file), 2 READ, 3 WRITE (save file, or a file from FCREATE), 4 CLOSE, 5 SEEK, 6 LOAD_VRAM (read into VRAM at the VDP's ADDR0); for BASIC: 7 FOPEN (read a file in `/basic`), 8 FCREATE (create or truncate one), 9 DIROPEN (the `/basic` listing as a text file), 10 START (start the cart or program named at `ST_ADDR`) |
| `$9F19` | `ST_STATUS` | R | bit 7 busy, bit 6 error, bits 0–5 error code |
| `$9F1A`–`$9F1B` | `ST_ADDR` | R/W | CPU address of the buffer, or of the zero-terminated asset name for OPEN |
| `$9F1C`–`$9F1D` | `ST_LEN` | R/W | Byte count |
| `$9F1E` | `ST_BANK` | R/W | RAM bank used when `ST_ADDR` is in `$A000`–`$BFFF` |
| `$9F1F` | `ST_HANDLE` | R/W | File handle |

### VDP — `$9F20`–`$9F3F`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9F20`–`$9F22` | `ADDR0` | R/W | VRAM address bits 0–16 (bit 0 of `$9F22` = A16); `$9F22` bit 3 decrement, bits 4–7 step index (0, 1, 2, 4 … 256, 320) |
| `$9F23` | `DATA0` | R/W | VRAM byte at `ADDR0`, then step |
| `$9F24`–`$9F26` | `ADDR1` | R/W | As `ADDR0` |
| `$9F27` | `DATA1` | R/W | As `DATA0`, for `ADDR1` |
| `$9F28` | `DC_CTRL` | R/W | bit 0 display on, 1 layer 0, 2 layer 1, 3 sprites, 4 display list; bits 5–7 sprites in use: 0 = all 128 entries, n = the first 16 × n (the rest are ignored and cost nothing) |
| `$9F29` | `BORDER` | R/W | Border palette index |
| `$9F2A`–`$9F2B` | `LINE_CMP` | R/W | Scanline 0–239 that raises the LINE IRQ |
| `$9F2C`–`$9F2D` | `SCANLINE` | R | Current scanline; `$9F2D` bit 7 = in vblank |
| `$9F2E`–`$9F2F` | `DLIST_BASE` | R/W | Display list VRAM address ÷ 4 |
| `$9F30`–`$9F31` | `L0_SCROLL_X` | R/W | 12-bit horizontal scroll |
| `$9F32`–`$9F33` | `L0_SCROLL_Y` | R/W | 12-bit vertical scroll |
| `$9F34` | `L0_CONFIG` | R/W | bit 0 bitmap mode; bits 1–2 bpp (1/2/4/8); bit 3 16×16 tiles; bits 4–5 map width (32/64/128/256); bits 6–7 map height |
| `$9F35` | `L0_MAP_BASE` | R/W | Map VRAM address ÷ 512 |
| `$9F36` | `L0_TILE_BASE` | R/W | Tile or bitmap VRAM address ÷ 512 |
| `$9F37` | `L0_PAL_OFS` | R/W | Palette offset (bitmap mode) |
| `$9F38`–`$9F3F` | `L1_*` | R/W | Layer 1, same layout as `$9F30`–`$9F37`; `$9F39` bit 7: hi-res (layer 1 640 wide, layer 0 not shown) |

### Sprite attributes — VRAM `$1FC00` + 8 × n

| Byte | Meaning |
| --- | --- |
| 0–1 | Graphics VRAM address ÷ 32 (bits 0–11); bit 15 = 8 bpp |
| 2–3 | X, 10-bit signed |
| 4–5 | Y, 10-bit signed |
| 6 | bits 0–1 flip X/Y; bits 2–3 depth (off, behind L0, between layers, front); bits 4–7 collision mask |
| 7 | bits 0–1 width (8/16/32/64); bits 2–3 height; bits 4–7 palette offset |

### Blitter — `$9F40`–`$9F5F`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9F40`–`$9F42` | `SRC` | R/W | VRAM address, or with bit 23 set: CPU address (bits 0–15) and RAM bank (bits 16–22); in pixel mode, origin of the source bitmap |
| `$9F43`–`$9F45` | `DST` | R/W | VRAM address; in pixel mode and for `LINE`/`TRI`, origin of the target bitmap |
| `$9F46`–`$9F47` | `WIDTH` | R/W | Pixels; for `LINE`/`TRI`, clip width |
| `$9F48`–`$9F49` | `HEIGHT` | R/W | Rows; for `LINE`/`TRI`, clip height |
| `$9F4A`–`$9F4B` | `SRC_STRIDE` | R/W | Bytes per source row |
| `$9F4C`–`$9F4D` | `DST_STRIDE` | R/W | Bytes per destination row |
| `$9F4E` | `COLOUR` | R/W | Fill, line or triangle colour |
| `$9F4F` | `KEY` | R/W | Transparent colour for `KEY` |
| `$9F50` | `FORMAT` | R/W | bit 0 8 bpp (else 4 bpp); bit 1 flip X; bit 2 flip Y; bit 3 pixel mode for `COPY`, `FILL`, `KEY`, `DMA` |
| `$9F51` | `OP` | R/W | 0 COPY, 1 FILL, 2 KEY, 3 DMA, 4 LINE, 5 TRI |
| `$9F52` | `CTRL` | W | bit 0 GO; bit 1 IRQ when done |
| `$9F53` | `STATUS` | R | bit 7 busy; bit 6 queue full |
| `$9F54`–`$9F5F` | `X0 Y0 X1 Y1 X2 Y2` | R/W | Six 16-bit signed coordinates: 2 points for `LINE`, 3 for `TRI`. Pixel mode: `X0`/`Y0` destination position, `X1`/`Y1` source offset, `X2`/`Y2` target bitmap size (clip) |

### APU — `$9F60`–`$9F7F`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9F60` | `VOICE_SEL` | R/W | 0–3 oscillator voices, 4–5 PCM voices |
| `$9F61`–`$9F62` | `FREQ` | R/W | f = value × 22,050 / 65,536 Hz |
| `$9F63` | `VOLUME` | R/W | 0–63 |
| `$9F64` | `PAN` | R/W | Reserved for stereo |
| `$9F65` | `WAVE` | R/W | bits 0–1 pulse, triangle, sawtooth, noise; bits 4–7 pulse width: writing sets `PW` to (n + 1) × 8 |
| `$9F66` | `ATK_DEC` | R/W | High nibble attack, low nibble decay |
| `$9F67` | `SUS_REL` | R/W | High nibble sustain level, low nibble release |
| `$9F68` | `CTRL` | R/W | bit 0 gate; bit 1 sync; bit 2 ring modulation |
| `$9F69` | `PCM_RATE` | R/W | PCM voices: rate = value × 86.13 Hz |
| `$9F6A` | `PCM_DATA` | W | Push one sample into the selected voice's FIFO |
| `$9F6B` | `PCM_CTRL` | R/W | bit 0 reset FIFO; bit 1 loop; bit 6 half empty (R); bit 7 empty (R) |
| `$9F6C` | `MASTER_VOL` | R/W | 0–63 |
| `$9F6D` | `PW` | R/W | Pulse width of the selected voice: the wave is high for value/256 of each cycle |
| `$9F6E`–`$9F6F` | `FILT_CUT` | R/W | Filter cutoff, bits 0–10: fc = 30 + 5.85 × value Hz |
| `$9F70` | `FILT_MODE` | R/W | bit 0 low-pass, bit 1 band-pass, bit 2 high-pass (summed when several are set); bits 4–7 resonance |
| `$9F71` | `FILT_ROUTE` | R/W | bits 0–5: voices 0–5 go through the filter instead of straight to the mix |
| `$9F72`–`$9F7F` | — | — | Reserved |

### MXU — `$9F80`–`$9F9F`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9F80`–`$9F83` | `A` | R/W | Operand A, 32-bit |
| `$9F84`–`$9F87` | `B` | R/W | Operand B, 32-bit |
| `$9F88`–`$9F8B` | `R` | R | Result; reading early stalls the CPU until ready |
| `$9F8C` | `OP` | W | Starts an operation; see MXU opcodes below |
| `$9F8D` | `FMT` | R/W | 0 int16, 1 int32, 2 fixed 16.16, 3 float32 |
| `$9F8E` | `STATUS` | R | bit 7 busy; bit 2 domain error (LOG of a value ≤ 0, SQRT of a negative); bit 1 overflow; bit 0 divide by zero |
| `$9F8F` | `MSEL` | R/W | bits 0–3 matrix slot a; bits 4–7 slot b |
| `$9F90` | `MDST` | R/W | Destination slot c; also the slot `MPORT` addresses |
| `$9F91` | `MPORT` | R/W | Matrix data port, 64 bytes per slot, auto-increment |
| `$9F92`–`$9F94` | `VSRC` | R/W | Vertex source: CPU address + RAM bank |
| `$9F95`–`$9F97` | `VDST` | R/W | Output: CPU address + RAM bank |
| `$9F98`–`$9F99` | `VCOUNT` | R/W | Number of vertices |
| `$9F9A` | `VMODE` | R/W | bit 0 packed 8.8 input; bit 1 perspective divide; bit 2 viewport map; bits 4–6 matrix slot |
| `$9F9B` | `VCTRL` | W | bit 0 GO; bit 1 IRQ when done |
| `$9F9C`–`$9F9F` | C | R/W | Operand C, 32-bit; third parameter for the matrix builders |

#### MXU opcodes

Operands and result use the format in `FMT` unless noted. Angles are 65,536 units per turn in integer and 16.16 formats, radians in float32. Costs are in the [MXU section](#math-and-matrix-coprocessor-mxu).

| Opcode | Name | Operation |
| --- | --- | --- |
| `$00` | `NOP` | None |
| `$01` | `MUL` | R = A × B |
| `$02` | `DIV` | R = A ÷ B; divide by zero sets `STATUS` bit 0 |
| `$03` | `MOD` | R = A mod B |
| `$04` | `ADD` | R = A + B |
| `$05` | `SUB` | R = A − B |
| `$06` | `NEG` | R = −A |
| `$07` | `ABS` | R = \|A\| |
| `$08` | `CMP` | R = −1, 0 or 1 as A <, = or > B |
| `$09` | `SQRT` | R = √A; A < 0 sets the domain error |
| `$0A` | `RSQRT` | R = 1 ÷ √A |
| `$0B` | `SIN` | R = sin A |
| `$0C` | `COS` | R = cos A |
| `$0D` | `ATAN2` | R = atan2(A, B), with A = y and B = x |
| `$0E` | `LOG` | R = ln A (natural log); A ≤ 0 sets the domain error. float32 and 16.16 only |
| `$0F` | `EXP` | R = e^A; overflow sets `STATUS` bit 1. float32 and 16.16 only |
| `$10` | `FLOOR` | R = largest whole number ≤ A (BASIC's `INT`) |
| `$11` | `TOINT` | R = A converted from `FMT` to int32, truncated |
| `$12` | `TOFIX` | R = A converted from `FMT` to 16.16 |
| `$13` | `TOFLT` | R = A converted from `FMT` to float32 |
| `$20` | `MIDENT` | Slot `MDST` = identity |
| `$21` | `MTRANSLATE` | Slot `MDST` = translation by (A, B, C) |
| `$22` | `MSCALE` | Slot `MDST` = scale by (A, B, C) |
| `$23` | `MROTX` | Slot `MDST` = rotation by angle A about X |
| `$24` | `MROTY` | Slot `MDST` = rotation by angle A about Y |
| `$25` | `MROTZ` | Slot `MDST` = rotation by angle A about Z |
| `$26` | `MMUL` | Slot `MDST` = slot a × slot b (from `MSEL`) |
| `$27` | `MTRANSPOSE` | Slot `MDST` = transpose of slot a |
| `$28` | `MINVERT` | Slot `MDST` = inverse of slot a (affine matrices) |
| `$29` | `MPERSP` | Slot `MDST` = perspective projection: field of view A, near plane B, far plane C |

Unused opcodes in `$14`–`$1F` and `$2A`–`$FF` are reserved and act as `NOP`. Vertex batches are started by `VCTRL`, not by an opcode. BASIC derives `^` from `LOG` and `EXP`, and `TAN` from `SIN` and `COS`.

### Keyboard and mouse — `$9FA0`–`$9FAF`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9FA0` | `KBD_CODE` | R | USB HID key code of the oldest event; 0 when the FIFO is empty |
| `$9FA1` | `KBD_FLAGS` | R | bit 0 released (else pressed); reading pops the event, so read `KBD_CODE` first |
| `$9FA2` | `KBD_STATUS` | R/W | bits 0–4 events queued (0–16); bit 6 overflow (write 1 to clear); bit 7 mouse changed since last latch |
| `$9FA3` | `KBD_LEDS` | W | bit 0 Num Lock, bit 1 Caps Lock, bit 2 Scroll Lock |
| `$9FA4` | `MOUSE_CTRL` | W | bit 0 latch (snapshot, then reset the movement totals); bit 1 sprite 127 follows the pointer |
| `$9FA5` | `MOUSE_BTN` | R | bit 0 left, 1 right, 2 middle, 3–4 extra buttons; 1 = pressed |
| `$9FA6`–`$9FA7` | `MOUSE_DX` | R | Signed X movement since the previous latch |
| `$9FA8`–`$9FA9` | `MOUSE_DY` | R | Signed Y movement since the previous latch |
| `$9FAA` | `MOUSE_WHEEL` | R | Signed wheel movement since the previous latch |
| `$9FAB` | — | — | Reserved |
| `$9FAC`–`$9FAD` | `MOUSE_X` | R | Pointer X, clamped to 0–319, as of the latch |
| `$9FAE`–`$9FAF` | `MOUSE_Y` | R | Pointer Y, clamped to 0–239, as of the latch |

### Modem — `$9FB0`–`$9FBF`

| Address | Name | Access | Meaning |
| --- | --- | --- | --- |
| `$9FB0` | `MDM_DATA` | R/W | Read pops the next received byte; write queues a byte to send. In command mode, bytes written are AT commands and bytes read are modem replies |
| `$9FB1` | `MDM_STATUS` | R | bit 0 data available; bit 1 room to send; bit 2 carrier (TCP connected); bit 3 receive overflow; bit 6 network allowed for this cart; bit 7 Wi-Fi connected |
| `$9FB2` | `MDM_CTRL` | W | bit 0 IRQ on received data; bit 1 hang up; bit 2 return to command mode; bit 3 clear overflow |
| `$9FB3` | `MDM_RXCOUNT` | R | Bytes waiting, 0–255 (saturates) |
| `$9FB4`–`$9FBF` | — | — | Reserved |
