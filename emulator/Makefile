# Pico retro console emulator
#
#   make            build everything (emulator, headless runner, kernal, demos)
#   make test       run the CPU test suites and the demo smoke tests
#   make run DEMO=padtest
#
# Needs: a C compiler, cc65 (CC65 below), and SDL2 (third_party/SDL2.framework
# on macOS, or sdl2-config elsewhere).

CC65    ?= ../tools/cc65/bin
CA65    := $(CC65)/ca65
LD65    := $(CC65)/ld65
PYTHON  ?= python3

CFLAGS  ?= -O2 -g
CFLAGS  += -std=c99 -Wall -Wextra -Wpedantic -ffp-contract=off
BUILD   := build

CORE    := $(wildcard src/core/*.c)
EMU     := src/emu/host.c src/emu/launcher.c src/emu/net.c src/emu/ui.c src/emu/sysmenu.c \
           src/emu/disasm.c src/emu/debugger.c \
           $(BUILD)/font_data.c $(BUILD)/palette_data.c $(BUILD)/monitor_rom.c
CORE_H  := $(wildcard src/core/*.h) src/emu/host.h src/emu/launcher.h src/emu/net.h src/emu/ui.h src/emu/sysmenu.h \
           src/emu/disasm.h src/emu/disasm_tables.h src/emu/debugger.h

UNAME   := $(shell uname)
ifeq ($(UNAME),Darwin)
  SDL_CFLAGS := -F third_party -I third_party/SDL2.framework/Headers
  SDL_LIBS   := -F third_party -framework SDL2 -rpath @executable_path/../third_party
else
  SDL_CFLAGS := $(shell sdl2-config --cflags)
  SDL_LIBS   := $(shell sdl2-config --libs)
endif

DEMOS   := $(patsubst demos/%.s,%,$(wildcard demos/*.s)) $(patsubst demos/%.lua,%,$(wildcard demos/*.lua))

.PHONY: all test run clean demos
all: $(BUILD)/fcemu $(BUILD)/fcrun $(BUILD)/cputest $(BUILD)/mxutest demos

$(BUILD):
	mkdir -p $@

# ---- kernal ROM, embedded into the emulator --------------------------------
$(BUILD)/kernal.bin: rom/kernal.s rom/music.s rom/console.inc rom/bank.cfg rom/font.bin rom/palette.bin rom/notes.bin | $(BUILD)
	$(CA65) --cpu W65C02 -I rom -o $(BUILD)/kernal.o rom/kernal.s
	$(LD65) -C rom/bank.cfg -m $(BUILD)/kernal.map -o $@ $(BUILD)/kernal.o

$(BUILD)/kernal_rom.c: $(BUILD)/kernal.bin
	$(PYTHON) -c "import sys; d=open('$<','rb').read(); \
	print('const unsigned char kernal_rom[] = {'); \
	[print(','.join(str(b) for b in d[i:i+32])+',') for i in range(0,len(d),32)]; \
	print('};'); print('const unsigned int kernal_rom_len = %d;' % len(d))" > $@

# ---- monitor ROM (bank 1) ----------------------------------------------------
$(BUILD)/monitor.bin: rom/monitor.s rom/disasm.inc rom/console.inc rom/bank.cfg | $(BUILD)
	$(CA65) --cpu W65C02 -I rom -o $(BUILD)/monitor.o rom/monitor.s
	$(LD65) -C rom/bank.cfg -m $(BUILD)/monitor.map -o $@ $(BUILD)/monitor.o

$(BUILD)/monitor_rom.c: $(BUILD)/monitor.bin
	$(PYTHON) -c "d=open('$<','rb').read(); \
	print('const unsigned char monitor_rom[] = {'); \
	[print(','.join(str(b) for b in d[i:i+32])+',') for i in range(0,len(d),32)]; \
	print('};'); print('const unsigned int monitor_rom_len = %d;' % len(d))" > $@

$(BUILD)/font_data.c: rom/font.bin | $(BUILD)
	$(PYTHON) -c "d=open('$<','rb').read(); \
	print('const unsigned char font_8x8[1024] = {'); \
	[print(','.join(str(b) for b in d[i:i+32])+',') for i in range(0,len(d),32)]; \
	print('};')" > $@

$(BUILD)/palette_data.c: rom/palette.bin | $(BUILD)
	$(PYTHON) -c "d=open('$<','rb').read(); \
	print('const unsigned char palette_rgb565[512] = {'); \
	[print(','.join(str(b) for b in d[i:i+32])+',') for i in range(0,len(d),32)]; \
	print('};')" > $@

# ---- BASIC (ROM bank 2) ------------------------------------------------------
# Microsoft BASIC for 6502 (msbasic's ca65 reconstruction, rom/basic/msbasic)
# with the console's extensions in rom/basic/pico_*.s. Embedded like the
# kernal; the kernal starts it when nothing else is loaded.
BASIC_SRC := $(wildcard rom/basic/*.s rom/basic/msbasic/*.s)

$(BUILD)/basic.bin: $(BASIC_SRC) rom/basic/basic.cfg rom/console.inc | $(BUILD)
	$(CA65) -D pico -I rom/basic -I rom/basic/msbasic -I rom -o $(BUILD)/basic.o rom/basic/msbasic/msbasic.s
	$(LD65) -C rom/basic/basic.cfg -m $(BUILD)/basic.map -Ln $(BUILD)/basic.lbl -o $@ $(BUILD)/basic.o

$(BUILD)/basic_rom.c: $(BUILD)/basic.bin
	$(PYTHON) -c "d=open('$<','rb').read(); \
	print('const unsigned char basic_rom[] = {'); \
	[print(','.join(str(b) for b in d[i:i+32])+',') for i in range(0,len(d),32)]; \
	print('};'); print('const unsigned int basic_rom_len = %d;' % len(d))" > $@

# WITH_BASIC=1 embeds BASIC; without it the emulator builds and runs as
# before (the kernal shows its banner instead of starting BASIC).
WITH_BASIC ?= 1
EMU    += src/emu/basicfs.c
CORE_H += src/emu/basicfs.h
ifeq ($(WITH_BASIC),1)
  EMU    += $(BUILD)/basic_rom.c
  CFLAGS += -DWITH_BASIC
endif

# ---- Lua 5.4 (third_party/lua, fetched by scripts/fetch-deps.sh) -------------
# Built as a library with its own flags: it is third-party code.
LUA_SRC := $(filter-out third_party/lua/lua.c third_party/lua/luac.c,$(wildcard third_party/lua/*.c))
LUA_OBJ := $(patsubst third_party/lua/%.c,$(BUILD)/lua/%.o,$(LUA_SRC))

# string hashes from a fixed seed rather than the time: a cart allocates the same way on every run
LUA_SEED := '-Dluai_makeseed(L)=0'

$(BUILD)/lua:
	mkdir -p $@

$(BUILD)/lua/%.o: third_party/lua/%.c | $(BUILD)/lua
	$(CC) -O2 -std=gnu99 -w $(LUA_SEED) -c $< -o $@

$(BUILD)/liblua.a: $(LUA_OBJ)
	ar rcs $@ $^

EMU    += src/emu/luacart.c src/emu/sidcart.c src/emu/sidplay.c
CORE_H += src/emu/luacart.h src/emu/sidcart.h src/emu/sidplay.h
LUA_CFLAGS := -Ithird_party/lua

# ---- programs ---------------------------------------------------------------
$(BUILD)/fcrun: src/headless/main.c $(CORE) $(EMU) $(BUILD)/kernal_rom.c $(BUILD)/liblua.a $(CORE_H) | $(BUILD)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) -o $@ src/headless/main.c $(CORE) $(EMU) $(BUILD)/kernal_rom.c $(BUILD)/liblua.a -lm

$(BUILD)/fcemu: src/sdl/main.c $(CORE) $(EMU) $(BUILD)/kernal_rom.c $(BUILD)/liblua.a $(CORE_H) | $(BUILD)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) $(SDL_CFLAGS) -o $@ src/sdl/main.c $(CORE) $(EMU) $(BUILD)/kernal_rom.c $(BUILD)/liblua.a -lm $(SDL_LIBS)

$(BUILD)/cputest: tests/cputest.c src/core/cpu65c02.c src/core/cpu65c02.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ tests/cputest.c src/core/cpu65c02.c

$(BUILD)/mxutest: tests/mxutest.c $(CORE) $(CORE_H) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ tests/mxutest.c $(CORE) -lm

# ---- demos: each demos/NAME.s becomes a one-bank cart -----------------------
demos: $(foreach d,$(DEMOS),$(BUILD)/$(d).cart)

# A demo can bring music (demos/NAME.mus), samples (demos/NAME.samples) and a
# cover image (demos/NAME.label.png); mus.py also writes NAME.mus.inc with
# SONG_/SAMPLE_ constants for the assembler.
.SECONDEXPANSION:
$(BUILD)/%.bin: demos/%.s rom/console.inc rom/bank.cfg $$(if $$(wildcard demos/$$*.mus),$(BUILD)/$$*.mus.inc) | $(BUILD)
	$(CA65) --cpu W65C02 -I rom -I $(BUILD) -o $(BUILD)/$*.o $<
	$(LD65) -C rom/bank.cfg -o $@ $(BUILD)/$*.o

$(BUILD)/%.mus.bin $(BUILD)/%.mus.inc: demos/%.mus tools/mus.py $$(wildcard demos/$$*.samples) | $(BUILD)
	$(PYTHON) tools/mus.py $< -o $(BUILD)/$*.mus.bin --inc $(BUILD)/$*.mus.inc $(if $(wildcard demos/$*.samples),--samples demos/$*.samples)

$(BUILD)/%.pcm.bin: demos/%.samples tools/pcm.py $$(wildcard demos/$$*/*.wav) | $(BUILD)
	$(PYTHON) tools/pcm.py $< -o $@

$(BUILD)/%.cart: $(BUILD)/%.bin tools/cartpack.py demos/%.s $$(wildcard demos/$$*.label.png) \
		$$(if $$(wildcard demos/$$*.mus),$(BUILD)/$$*.mus.bin) $$(if $$(wildcard demos/$$*.samples),$(BUILD)/$$*.pcm.bin)
	$(PYTHON) tools/cartpack.py -o $@ --title "$(or $(shell sed -n 's/^; title: //p' demos/$*.s),$*)" --rom $< \
		$(if $(shell grep -l '^; network: yes' demos/$*.s),--network) \
		$(if $(wildcard demos/$*.assets),--assets-file demos/$*.assets) \
		$(if $(wildcard demos/$*.label.png),--label demos/$*.label.png) \
		$(if $(wildcard demos/$*.mus),--mus $(BUILD)/$*.mus.bin) \
		$(if $(wildcard demos/$*.samples),--pcm $(BUILD)/$*.pcm.bin)

# Lua carts: demos/NAME.lua (title from a "-- title:" line), with music and samples as above
# (songs and samples numbered in file order: music(0), sample(0)).
# - Art drawn by code at build time: the code between "-- ART BEGIN" and "-- ART END" lines runs
#   once in the emulator (the whole file, as a cart, for a frame), VRAM from the "-- art: ADDR LEN"
#   line (hex) becomes the cart asset "art", and the cart gets the file without that code.
# - "-- bytecode: yes": the cart holds the code compiled, without debug information, so the console
#   doesn't compile it and the functions take less of the Lua heap. Errors then have no line
#   numbers: take the line out and rebuild to find one.
lua_art = $(shell grep -l '^-- ART BEGIN$$' demos/$(1).lua 2>/dev/null)
lua_bytecode = $(shell grep -l '^-- bytecode: yes' demos/$(1).lua 2>/dev/null)
LUA_DEPS = demos/%.lua tools/cartpack.py $$(wildcard demos/$$*.label.png demos/$$*.assets) \
	$$(wildcard demos/$$*.levels demos/$$*.gfx demos/$$*.pal demos/$$*.title demos/$$*.titlepal)

$(BUILD)/%.code.lua: demos/%.lua | $(BUILD)
	sed '/^-- ART BEGIN$$/,/^-- ART END$$/d' $< > $@

$(BUILD)/%.art: $(LUA_DEPS) $(BUILD)/fcrun
	$(PYTHON) tools/cartpack.py -o $(BUILD)/$*.artgen.cart --title "$*" --lua $< \
		$(if $(wildcard demos/$*.assets),--assets-file demos/$*.assets)
	./$(BUILD)/fcrun --quiet $(BUILD)/$*.artgen.cart --frames 1 \
		--vram-out $(shell sed -n 's/^-- art: \([0-9A-Fa-f]*\) \([0-9A-Fa-f]*\).*/\1:\2/p' $<):$@ > /dev/null

$(BUILD)/%.luac: $(BUILD)/%.code.lua $(BUILD)/luac
	./$(BUILD)/luac -s -o $@ $<

$(BUILD)/luac: third_party/lua/luac.c $(BUILD)/liblua.a
	$(CC) -O2 -std=gnu99 -w $(LUA_SEED) -Ithird_party/lua $^ -lm -o $@

$(BUILD)/%.cart: $(LUA_DEPS) $$(if $$(call lua_art,$$*),$(BUILD)/$$*.art) \
		$$(if $$(call lua_bytecode,$$*),$(BUILD)/$$*.luac,$(BUILD)/$$*.code.lua) \
		$$(if $$(wildcard demos/$$*.mus),$(BUILD)/$$*.mus.bin) $$(if $$(wildcard demos/$$*.samples),$(BUILD)/$$*.pcm.bin) | $(BUILD)
	$(PYTHON) tools/cartpack.py -o $@ --title "$(or $(shell sed -n 's/^-- title: //p' $<),$*)" \
		--lua $(if $(call lua_bytecode,$*),$(BUILD)/$*.luac,$(BUILD)/$*.code.lua) \
		$(if $(wildcard demos/$*.assets),--assets-file demos/$*.assets) \
		$(if $(call lua_art,$*),--asset art=$(BUILD)/$*.art) \
		$(if $(wildcard demos/$*.label.png),--label demos/$*.label.png) \
		$(if $(wildcard demos/$*.mus),--mus $(BUILD)/$*.mus.bin) \
		$(if $(wildcard demos/$*.samples),--pcm $(BUILD)/$*.pcm.bin)

# ---- convenience ------------------------------------------------------------
test: $(BUILD)/cputest $(BUILD)/mxutest $(BUILD)/fcrun demos
	./$(BUILD)/cputest tests/data
	./$(BUILD)/mxutest
	BUILD=$(BUILD) ./tests/smoke.sh

run: $(BUILD)/fcemu demos
	./$(BUILD)/fcemu $(if $(DEMO),$(BUILD)/$(DEMO).cart,)

clean:
	rm -rf $(BUILD)
