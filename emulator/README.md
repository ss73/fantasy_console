# Pico Retro Console emulator

Desktop emulator for the console described in [`../SPEC.md`](../SPEC.md): a WDC 65C02
at 8 MHz with banked memory, and the VDP, blitter, APU, MXU and modem behind
the `$9F00` I/O page. ROM bank 0 holds the kernal (with a music driver), bank 1
a machine-code monitor and bank 2 Microsoft BASIC; carts can instead use the
Lua personality on the same chips. The chips in `src/core` are portable C99
with no I/O, so the same code can run in the Pico 2 firmware.

## Build and run

```sh
scripts/fetch-deps.sh      # once: cc65 into ../tools, Lua 5.4 and (macOS) SDL2 into third_party/
make                       # emulator, headless runner, ROMs, demos, tests
make test                  # CPU test suites, MXU checks, smoke tests
./build/fcemu build            # launcher: pick a cart with the arrows, X or Return
./build/fcemu build/bobs.cart  # or start one directly
./build/fcemu                  # no file: BASIC
```

`fcemu` loads `.cart` files, `.prg` programs (2-byte load address, BASIC `SYS`
stub honoured) and raw ROM images (loaded from ROM bank 3). With no file it
starts BASIC (`MON` opens the monitor). Given a folder it opens the launcher,
which lists the carts, tunes and programs there with their cover images, and
the folders in it (one level down, as on the console's card: A opens one, B
goes back). You can
also drop a file or a folder on the window. `--basic-dir DIR` sets the folder
BASIC's `LOAD`, `SAVE` and `DIR` use (default: `basic/` next to the program,
or in the current folder).

| Input | Keys |
| --- | --- |
| Pad 1 | Arrows; Z = B, X = A, A = Y, S = X, Q = L, W = R, Return = Start, Right Shift = Select |
| Game controllers | Pad slots 1 and 2 (SNES layout: bottom face button = B) |
| Keyboard | Every key also goes to the console keyboard registers |
| F1 | System button: tap for the system menu (in the launcher, tap to return to the running program), hold 3 s for the launcher (Start + Select held 1 s on a pad also opens the menu) |
| F5 | Reset |
| F8 | Capture the mouse for the console |
| F9 | Debugger window |
| F11 / F12 | Fullscreen / PNG screenshot |

## Demos

| Cart | Shows |
| --- | --- |
| Pad Test | A pad diagnostic in Lua: both slots drawn as SNES-style pads, each button lit and sunk while held, the held buttons named |
| Blitter Bobs | Pixel-mode `KEY` blits at any X, display-list sky gradient, MXU motion, a sprite, a sound |
| MXU Cube | Matrices, a perspective vertex batch, back-face culling, `TRI` and `LINE`, double buffering |
| Kernal Tune | The music driver: 4 synth channels and PCM drums from the cart's `MUS`/`PCM` chunks |
| Modem Terminal | AT commands and a TCP connection through the modem (try `ATDT host:port`) |
| Monitor Break | `BRK` into the monitor with registers shown; `K_MONITOR` |
| Stackfall | A complete falling-block game in 6502 assembly: an 8 bpp bitmap well drawn with pixel-mode blitter copies from a block sheet (only changed cells), a display-list sky that changes with the level, the kernal text layer for the panels, the music driver for an original tune and effects, decimal-mode scoring |
| Lua Starfield | The Lua personality: helpers, sprites, sound |
| Raster Bars | Lua raster callbacks: the background colour changed every 4 lines, a bar moving down; the music driver from Lua with an original loop, an effect (A) and a drum sample (B) |
| Lamplighter | A complete game in Lua: a puzzle platformer in 30 rooms, where light makes glowglass solid and melts shadowstone, with crates, plates, gates, lamps and vines to wall-jump off. Layer 1 as a 16×16 tile layer set up with `poke`, a display-list sky gradient, palette lighting, sprites in two palette banks, music and effects; the rooms are an asset (`demos/lamplighter.levels`) read from VRAM |
| Borough | A small town builder in Lua on a 40×40 isometric map, drawn with Kenney's CC0 isometric tiles: grow to 4,000 people by 1930 while fires break out and the budget stays tight. Layer 1 as an 8 bpp bitmap set up with `poke`, every tile and building a pixel-mode KEY blit from a 256-colour sheet in VRAM (made by `tools/townsheet.py`), cars blitted in depth order with only their patch redrawn, text through the VDP data port, 8 bpp sprites for the cursor, smoke and flames, a tune and effects |
| Ramparts | A tower defence game in Lua on three isometric maps from Kenney's CC0 Tower Defense pack: archer, cannon and frost towers, each raised twice, against fifteen waves of slimes, goblins, knights, bats and ogres. Towers stacked from the pack's pieces by `tools/keepsheet.py`, monsters blitted into the 8 bpp bitmap in depth order so towers hide them, sprites for the shots, explosions and range ring, a march and effects |
| Utah Teapot | The firmware's teapot demo as a cart: about 1,000 triangles turned, culled, lit and sorted in Lua each frame and filled with `tri()`, 60 frames/s on the console, a turn every 2.3 s. The mesh is cut from FreeGLUT's Bézier patches (MIT licence) when the cart is built (`tools/teapotmesh.py`) and kept in the cart as two strings |

## System menu, monitor and debugger

- **System menu** (F1): resume, reset, quit to the launcher, swap pad slots,
  fullscreen and volume, and network access for the running cart. The cart is
  frozen while the menu is open.
- **Monitor** (ROM bank 1): opened by `BRK`, by `K_MONITOR`, or by `MON` in
  BASIC. `?` lists the commands: registers, memory dump and edit, fill,
  disassemble, go, and ROM/RAM bank selection. `X` returns.
- **Debugger** (F9, a second window): pause and continue (Space), step one
  instruction (S), run to the end of the frame (N), breakpoints (type an
  address, then K), and pages for the CPU (registers, disassembly, stack,
  per-frame cycle profile), memory (any RAM or ROM bank), video (layers,
  palette, sprites, tiles) and the other chips.

## Headless runner

`fcrun` runs a fixed number of frames and can type, hold buttons (or play a
list of them with `--pads HEX*FRAMES,...`), and save the result, which is how
the smoke tests work:

```sh
./build/fcrun build/cube.cart --frames 60 --png cube.png
./build/fcrun --type "PRINT 2+2\n" --frames 120 --png basic.png
./build/fcrun build/bobs.cart --pad1 100 --wav zap.wav --dump 0010:20
./build/fcrun build/borough.cart --pads "8*2,0*10,100*1,180*40" --frames 200 --png town.png
./build/fcrun build --pick 2 --frames 40 --png picked.png      # launcher, then entry 2
./build/fcrun build/bobs.cart --menu 50 --frames 60 --png menu.png
./build/fcrun build/bobs.cart --break C0B9 --frames 40 --debugger 1 cpu.png
./build/fcrun build/term.cart --realtime --type "ATDT example.com:23\n~~" --frames 300
```

`--type` accepts `\n` for Return and `~` for a one-second pause.

## Writing a cart

**6502.** A cart is assembled for ROM bank 3 at `$C000` (entry point) with
`rom/bank.cfg`. Include `console.inc` for register names and kernal entry
points. Kernal routines are in bank 0, so call them with the `KERNAL` macro,
which goes through the `KCALL` trampoline in RAM; routines that read through a
pointer (`K_PRINT`) need their data in RAM. The kernal's default IRQ handler
acknowledges every source and runs the music driver, so a main loop can simply
`wai` on VSYNC.

```sh
../tools/cc65/bin/ca65 --cpu W65C02 -I rom -o game.o game.s
../tools/cc65/bin/ld65 -C rom/bank.cfg -o game.bin game.o
python3 tools/cartpack.py -o game.cart --title "Game" --rom game.bin \
    --label cover.png --mus game.mus.bin --pcm game.pcm.bin --asset level1=level1.bin
```

**Music.** `tools/mus.py` compiles an MML text file (instruments, songs and
sound effects; see its header) into a `MUS` chunk and writes `SONG_` and
`SAMPLE_` constants for ca65; `tools/pcm.py` packs WAV files into a `PCM`
chunk. Play them with `K_MUSIC_PLAY`, `K_SFX_PLAY` and `K_PCM_PLAY`.

**Lua.** `cartpack.py --lua main.lua` makes a Lua cart. Define `init()`,
`update()` and `draw()`; use `peek`/`poke` on the I/O page, or the helpers
`cls`, `rect`, `line`, `tri`, `text`, `pal`, `spr`, `sprdef`, `btn`, `btnp`,
`sound`, `quiet`, `music`, `sfx`, `sample`, `raster`, `vpeek`, `vpoke`, `vcopy`,
`vload`, `wait` and `frame`. See `demos/stars.lua`, `demos/bars.lua` (raster
callbacks, music, an effect and a sample) and the Lua section of `SPEC.md`. `demos/lamplighter.lua`
goes further and drives the VDP directly for a tile layer and a display list.
`tools/lampsolve.lua` proves each of its rooms can be finished, and can check
that a wrong move makes a room impossible (it needs a standalone Lua 5.4; see
its header). `demos/borough.lua` uses all 256 colours: `tools/townsheet.py`
(it needs Pillow) scales Kenney's isometric roads, buildings and city tiles
down, maps them onto one palette and writes `demos/borough.gfx`,
`demos/borough.pal` and the atlas block in the source. `tools/keepsheet.py`
does the same for `demos/ramparts.lua` from Kenney's Tower Defense pack,
stacking its towers from the pack's pieces and drawing the monsters.

In `demos/`, a `NAME.s` or `NAME.lua` file becomes `build/NAME.cart`, with
`NAME.label.png`, `NAME.mus`, `NAME.samples` and `NAME.assets` picked up when
present, and the title from a `; title:` (or `-- title:`) line.

## Layout

| Path | Contents |
| --- | --- |
| `src/core/` | CPU, memory map, I/O page, chips and modem (portable) |
| `src/emu/` | Desktop host: loading, storage, network, launcher, system menu, debugger, Lua |
| `src/sdl/`, `src/headless/` | `fcemu` and `fcrun` |
| `rom/` | Kernal and music driver, monitor, BASIC (`rom/basic`), `console.inc`, font, palette. The console's own 8×8 arcade font is drawn as ASCII art in `rom/font.txt`; `rom/gen_assets.py` rebuilds `font.bin` from it |
| `demos/` | Example carts |
| `tools/` | `cartpack.py`, `mus.py`, `pcm.py`, `lampsolve.lua`, `townsheet.py`, `keepsheet.py` |
| `tests/` | Klaus Dormann's 65C02 tests, MXU checks, smoke tests |

## Not done yet

BASIC still uses Microsoft's own 5-byte floating point rather than the MXU.
See "Emulator v0 decisions" in `SPEC.md` for details the spec left open
and how the emulator settles them.
