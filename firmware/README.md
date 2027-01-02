# Pico Retro Console firmware

Firmware for the main board, a Raspberry Pi Pico 2 (RP2350), as described in
[`../SPEC.md`](../SPEC.md). It's partway through milestone 1: the clocks,
HDMI output with audio, the emulator's VDP compositor, blitter and APU mixer
run on the Pico 2, drawing a demo scene and playing a start-up jingle, and a
program on core 0 can drive them through the I/O page the way the 65C02 will
(the teapot and the SID player do); the 65C02 itself and the other chips
come next.

## What it does so far

- **Clocks:** 252 MHz system clock (the flash interface at clk_sys/3 and the
  core at 1.15 V to suit), HSTX at 126 MHz. HSTX sends two bits per clock, so
  this is exactly the 252 Mbit/s of 640×480 at 60 Hz with 25.2 MHz pixels.
- **DVI** (`src/dvi.c`): HSTX's TMDS encoder fed by two chained DMA
  channels, one interrupt per scanline on core 0. The picture is 320×240
  RGB565, every pixel doubled in both directions. Core 1 renders each line
  ahead of the output into a ring of 32 line buffers (40 KB), through a
  callback (`dvi_render_loop`), up to 30 lines ahead so a heavy line or
  a blit can use time left over by lighter lines. Lines finished too late are counted
  (`dvi_late_lines`). The TMDS pair order is a setting (`dvi_pins_t`);
  `DVI_PINS_PICO_DVI_SOCK` is the Pico DVI Sock's.
- **HDMI audio** (`src/hdmi.c`): each line's sync pulse carries a data
  island with one Audio Sample packet and one more packet in turn: the AVI
  InfoFrame (VIC 1, 4:3, full-range RGB), the Audio InfoFrame (stereo LPCM),
  Audio Clock Regeneration (N = 6272, CTS = 28000) or a null packet. The line
  rate is exactly 31,500 Hz, so 44.1 kHz is exactly 7 samples every 5 lines;
  the sound source is called at 22,050 Hz and each sample sent twice. Packets
  are TERC4-coded with their BCH codes and sent as raw HSTX words around the
  TMDS-encoded pixels, with the video preamble and guard band HDMI needs. An
  interrupt on core 0, below the video one and above USB, builds each line's
  command list 16 lines ahead: about 560 of the 8,000 cycles per line. Each
  slot keeps its list, and only the audio packet's 32 words are rewritten;
  each sample, sent twice, is encoded once, the packet header's lane is
  cached, and one table lookup gives a pixel's two data lanes. Build with
  `cmake -DCONSOLE_HDMI=0` for plain DVI, for monitors that refuse HDMI.
- **APU mixer** (`src/audio.c`): `emulator/src/core/apu_synth.c`, the same
  synth the emulator uses (4 oscillator voices, 2 PCM FIFO voices and the
  resonant filter, mono at 22,050 Hz), runs on core 1 after every line,
  keeping 160 samples (7 ms) ahead in a ring that the HDMI builder drains.
  About 450–480 cycles a sample, some 630 of a line's 16,014. With no
  program on core 0 driving it, a short jingle
  written straight into the APU's registers plays once at start-up (pulse
  lead, triangle bass, noise hi-hats and a PCM kick drum), then each part on
  its own, with a caption on screen saying which.
- **VDP compositor:** `emulator/src/core/vdp_render.c`, the same file the
  desktop emulator uses, so both draw the same picture. It needs only the VDP's
  state (`vdp_compose_line_x2` writes doubled pixels straight into a DVI line
  buffer) and paints back to front onto one line of colour indices: backdrop,
  sprites behind layer 0, layer 0, sprites between the layers, layer 1,
  sprites in front, then the palette lookup.
- **Blitter** (`src/blit.c`): `emulator/src/core/blit_ops.c`, the same
  operations the emulator runs, costed by the same model. Each job carries the
  CPU cycle of its GO; core 1 runs the whole job just before drawing the first
  line that starts after it completes, so no line shows it half done and every
  line matches the emulator. Rows go through `memset`/`memcpy`, `KEY` four
  pixels at a time and triangles as exact spans per row, wherever that gives
  the same result as the pixel-by-pixel reference. When core 0 issues the
  jobs, costing a `TRI` already finds its spans, so they go to core 1 with
  the job and core 1 only fills them.
- **The I/O page** (`src/bus.c`): the spec's raster timing rule between a
  program on core 0 (C for now, standing in for the 65C02) and the chips on
  core 1. The program keeps a CPU clock, 4 cycles per access. VDP register
  and VRAM port writes reach core 1 tagged with their cycle and are applied
  before the first line that starts at or after it; the blitter's registers
  stay on core 0, where `GO` costs the job, stalls when two are in flight
  and queues it for core 1 at its completion cycle; the data port waits for
  the blitter. Core 1 waits for the program to pass each line's start, so
  every line shows the state at its CPU cycle, exactly as in the emulator.
  APU writes reach the mixer the same way: each is applied before the first
  sample at or after its cycle (sample n belongs to cycle n × 2,540 / 7, a
  frame before it is heard), and the mixer mixes a sample only once the
  program has passed it. The program publishes its clock to core 1 once per
  line it crosses, and before any wait. The register code is
  `emulator/src/core/vdp_regs.c`, shared with the emulator.
- **Teapot** (`src/teapot.c`, `cmake -DCONSOLE_TEAPOT=1`): the Utah teapot
  (FreeGLUT's patch data, MIT licence, in `src/teapot_data.h`), 32 Bézier
  patches tessellated into 1,024 triangles, turning and flat-shaded with a
  specular highlight in a 15-shade palette group. The program uses only the
  I/O page: each frame it flips the double-buffered 4 bpp bitmap, `FILL`s the
  area the teapot covered in the back buffer, and sends the 400–490 visible
  triangles back to front (a bucket sort) as blitter `TRI`s, then prints the
  counts on the text layer over a display-list gradient. About 33,000
  modelled blitter cycles a frame at 60 frames/s, costing core 1 about
  300,000 of its cycles, with no late lines. The geometry math is C on
  core 0 and costs no CPU cycles yet.
- **SID player** (`src/sidplayer.c`, `cmake -DCONSOLE_SID=1`, and
  `-DCONSOLE_SID_FILE=tune.sid` for a tune of your own): plays a PSID tune,
  the tune's own 6502 code running on the emulator's CPU core against a 64 KB
  C64 memory image (`emulator/src/emu/sidplay.c`), and shows each voice's note, waveform,
  envelope and pulse width and the filter's settings on the text layer. Every
  SID register write becomes APU writes through the I/O page at its moment on
  the C64's clock: SID voices 1–3 play on APU voices 0–2, voice 3 also
  shadowed silently on APU voice 3 so voice 1 can take sync and ring
  modulation from it; frequencies are rescaled, the envelope tables are the
  same, and the filter maps onto the APU's (a 6581's cutoff through a curve,
  an 8580's directly). Combined waveforms play as one of their parts, the
  test bit silences a voice, and samples through the volume register are not
  heard. RSID tunes, which need a whole C64, are refused. Over USB serial,
  `+`/`-` change the song, `1`–`9` pick one and `r` restarts it. The default
  tune is our own (`sid/`, see below); a play call takes about 1,400 C64
  cycles, and nothing is late or missing.
- **Demo scene** (`src/vdpdemo.c`): set up directly in VRAM as a cart would,
  with the kernal's palette and font (`src/assets.S` includes them from
  `emulator/rom`): layer 0 is a double-buffered 4 bpp bitmap the blitter
  redraws every frame (bands, a pinwheel of 12 triangles, a turning
  heptagon of lines and 6 keyed bobs), over it the kernal's text layer, and
  12 bouncing sprites, half in front of the text and half between the layers.
  Each line and blit is timed with the M33's cycle counter and the results
  shown on screen.
- **Test card** (`src/testcard.c`, `cmake -DCONSOLE_TESTCARD=1`):
  colour bars with a moving square, red, green, blue and grey ramps, a
  single-pixel checkerboard, stripes 1, 2 and 4 pixels wide and an orange
  border on the outermost pixels.
- **Status:** once a second it blinks the LED and prints the measured clocks,
  frame rate, line render times, late lines, lines sent without audio, the
  HDMI builder's and the mixer's cycles and audio underruns over the Pico's
  USB serial port, with a start-up benchmark of each part of one line.
- **Everything runs from SRAM** (`copy_to_ram`), so video never waits for
  flash. With flash unused after boot, the XIP cache is pinned as 16 KB of
  SRAM on its own bus port (`pico_use_xip_cache_as_ram`), holding core 0's
  per-line HDMI builder and the I/O page write path (`__in_xip_ram`).

## Compositor timing

A logical line spans two DVI lines: 16,014 cycles at 252 MHz. The compositor
draws each layer into its own line buffer, a tile row or four pixels at a
time (the M33's byte-wise SIMD instructions find the transparent bytes),
resolves the line's sprites into a colour and a depth/collision byte per
pixel, then one pass picks the topmost of the six planes and looks up the
palette, writing the doubled pixels.

The stress test (`src/stress.c`, `cmake -DCONSOLE_STRESS=1`; results over
USB serial) runs scenes at the spec's limits live on core 1, with HDMI audio
on core 0: both layers scrolled to odd offsets, every pixel opaque, random
flips, and a full sprite budget on every line (128 slots: 4 for an 8-pixel
sprite, 12 for a 64-pixel one) at every depth.

| Scene | Worst line, cycles |
| --- | --- |
| 2 layers, 8 bpp, 8×8 tiles | 6,700 |
| 2 layers, 8 bpp, 16×16 tiles | 6,500 |
| 2 layers, 4 bpp, 8×8 tiles | 9,600 |
| 2 layers, 8 bpp bitmaps | 4,700 |
| 32 sprites 8 wide | 11,000 |
| 10 sprites 64 wide (640 pixels) | 11,800 |
| 1 sprite 64 + 29 sprites 8 wide | 11,400 |
| 8 bpp 8×8 layers + 32 sprites 8 wide | 17,000 (over) |
| 8 bpp 8×8 layers + 10 sprites 64 wide | 17,700 (over) |
| 8 bpp 8×8 layers + 1 sprite 64 + 29 sprites 8 wide | 17,300 (over) |
| 8 bpp 16×16 layers + 32 4 bpp flipped sprites | 17,100 (over) |

Sprites cost about 170 cycles each plus about 8–12 per pixel, and the slot
costs follow that, so any mix that fills the budget costs about the same.
Scanning the sprite table costs about 20 cycles per entry; `DC_CTRL` bits 5–7
limit it to the entries a game uses. Only a full sprite budget over two
scrolling 8 bpp layers goes over, and the line ring absorbs short runs
of such lines. The demo scene's busiest line is about 12,500.

Hi-res lines (layer 1 640 wide, layer 0 not shown, 64 sprite slots; see
SPEC.md), each line timed alone on core 0 at boot, which gives the same
6,700 as the live test for two 8 bpp tile layers:

| Hi-res scene | Worst line, cycles |
| --- | --- |
| 80-column text (1 bpp 8×8 tiles, every cell filled) | 8,250 |
| 640×240 bitmap, 1 / 2 / 4 bpp | 6,700 / 8,100 / 8,300 |
| 8 bpp 8×8 tiles, scrolled | 8,000 |
| 4 bpp 8×8 tiles, scrolled | 10,700 |
| 80-column text + 64 slots of 8-wide sprites | 14,000 |
| 80-column text + 64 slots of 64-wide sprites | 15,000 |

The last pass costs about 4,500 cycles on a hi-res line (640 palette lookups)
and 7,000–7,600 with sprites, whose planes are doubled to 640.

The demo's blits come to about 31,600 modelled CPU cycles a frame and cost
core 1 about 278,000 of its cycles, roughly 9 per modelled cycle, with no late
lines. Alone (the stress build prints these), core 1 takes per modelled cycle
about 2 for `COPY`, 3–5 for `FILL`, 4–8 for `KEY`, 2–5 for `TRI` and about
23 for `LINE`.

Changes to `vdp_render.c` are checked by the emulator's screenshot tests
(`make test` in `emulator/`), which must still pass.

## Toolchain

Installed under `~/pico` without admin rights:

| Path | Contents |
| --- | --- |
| `arm-gnu-toolchain/` | Arm GNU Toolchain 15.2.rel1 (`arm-none-eabi-gcc`) |
| `venv/` | CMake and Ninja, from pip |
| `pico-sdk/` | Pico SDK 2.3.1 with its submodules |
| `pico-examples/` | Raspberry Pi's examples, including the HSTX DVI demo this started from |
| `bin/picotool` | Built without USB support (no libusb), so flash by copying the `.uf2` |
| `Pico-PIO-USB/` | The I/O controller's USB host on PIO, release 0.7.3, built from a copy with `iocontroller/patches/` applied (the clone stays as released) (the commit the SDK's TinyUSB names fails with low-speed pads): `git clone https://github.com/sekigon-gonnoc/Pico-PIO-USB.git && git -C Pico-PIO-USB checkout 0.7.3` |
| `bluepad32/` | The I/O controller's Bluetooth pads, release 5.0.0-beta1 (the first written for the newer BTstack in the SDK; 4.2.0 doesn't build with it): `git clone https://github.com/ricardoquesada/bluepad32.git && git -C bluepad32 checkout 5.0.0-beta1`, no submodules needed |
| `env.sh` | Sets `PICO_SDK_PATH` and `PATH`: `. ~/pico/env.sh` |

## Build and flash

```sh
./flash.sh                 # build, reboot the Pico into BOOTSEL, copy the .uf2
```

or by hand:

```sh
. ~/pico/env.sh
cmake -S . -B build -G Ninja
ninja -C build             # build/console.uf2
```

`flash.sh` reboots a Pico running this firmware into BOOTSEL by opening its
USB serial port at 1200 baud, then copies `build/console.uf2` to the RP2350
drive. If the Pico is running something else, hold BOOTSEL while plugging it
in first. To watch the status lines:

```sh
screen /dev/cu.usbmodem* 115200      # Ctrl-A then K to quit
```

## Layout

| Path | Contents |
| --- | --- |
| `src/main.c` | Start-up, core 1 launch, status loop |
| `src/clocks.c` | Flash divider, regulator voltage, 252 MHz and HSTX clocks |
| `src/dvi.c` | HSTX and DMA set-up, the scanline interrupt and the renderer loop |
| `src/dvi_timing.h` | 640×480 timing, TMDS control symbols and HSTX commands |
| `src/hdmi.c` | HDMI packets, TERC4 and BCH encoding, and the line builder |
| `src/audio.c` | The APU mixer on core 1, its sample ring and the start-up jingle |
| `src/blit.c` | The blitter's job queue on core 1, and `TRI` spans from core 0 |
| `../emulator/src/emu/sidplay.c` | The PSID player: a C64 around the tune's code, SID writes to APU writes |
| `src/sidplayer.c` | The SID player demo's program and screen |
| `src/sid_tune.S` | The SID player's tune, built in |
| `sid/` | `make_tune.py` and `tune.s`: our test tune and its player, built into `console_test.sid` with `tools/cc65` |
| `tools/sid2wav.c` | Plays a PSID tune into a WAV file on the desktop, through the same player and synth |
| `src/bus.c` | The I/O page between a program on core 0 and the chips on core 1 |
| `src/teapot.c` | The teapot demo's program and its timing |
| `src/teapot_geom.c` | The teapot's tessellation, lighting, culling and sort |
| `src/teapot_data.h` | The Utah teapot's Bézier patches (FreeGLUT, MIT licence) |
| `src/vdpdemo.c` | The VDP demo scene and its timing |
| `src/stress.c` | Worst-case scenes for the compositor, and blitter timings |
| `src/assets.S` | The kernal's palette and font, from `emulator/rom` |
| `src/testcard.c` | The test card |
| `../emulator/src/core/vdp_render.c` | The VDP line compositor, shared with the emulator |
| `../emulator/src/core/apu_synth.c` | The APU synth, shared with the emulator |
| `../emulator/src/core/blit_ops.c` | The blitter's operations, shared with the emulator |
| `../emulator/src/core/vdp_regs.c` | The VDP's registers, data ports and display list, shared with the emulator |
| `flash.sh` | Build and flash |
