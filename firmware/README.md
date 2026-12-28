# Pico Retro Console firmware

Firmware for the main board, a Raspberry Pi Pico 2 (RP2350), as described in
[`../SPEC.md`](../SPEC.md). It's at the start of milestone 1: the clocks and
DVI output are in place and show a test card; the VDP compositor from the
emulator's portable core comes next.

## What it does so far

- **Clocks:** 252 MHz system clock (the flash interface at clk_sys/3 and the
  core at 1.15 V to suit), HSTX at 126 MHz. HSTX sends two bits per clock, so
  this is exactly the 252 Mbit/s of 640×480 at 60 Hz with 25.2 MHz pixels.
- **DVI** (`src/dvi.c`): HSTX's TMDS encoder fed by two chained DMA
  channels, one interrupt per scanline on core 0. The picture is 320×240
  RGB565, every pixel doubled in both directions. Core 1 renders each line
  just ahead of the output into a ring of four line buffers, through a
  callback (`dvi_render_loop`). The TMDS pair order is a setting
  (`dvi_pins_t`); `DVI_PINS_PICO_DVI_SOCK` is the Pico DVI Sock's.
- **Test card** (`src/testcard.c`): colour bars with a moving square, red,
  green, blue and grey ramps, a single-pixel checkerboard, stripes 1, 2 and
  4 pixels wide and an orange border on the outermost pixels.
- **Status:** once a second it blinks the LED and prints the measured clocks
  and frame rate over the Pico's USB serial port.

## Toolchain

Installed under `~/pico` without admin rights:

| Path | Contents |
| --- | --- |
| `arm-gnu-toolchain/` | Arm GNU Toolchain 15.2.rel1 (`arm-none-eabi-gcc`) |
| `venv/` | CMake and Ninja, from pip |
| `pico-sdk/` | Pico SDK 2.3.1 with its submodules |
| `pico-examples/` | Raspberry Pi's examples, including the HSTX DVI demo this started from |
| `bin/picotool` | Built without USB support (no libusb), so flash by copying the `.uf2` |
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
| `src/testcard.c` | The test card |
| `flash.sh` | Build and flash |
