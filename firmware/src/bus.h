#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "machine.h"

// The I/O page between a program on core 0 and the chips on core 1; see bus.c.

extern vdp console_vdp;                     // the VDP's state: VRAM and registers, owned by core 1

// core 0, before core 1 starts: VRAM as the kernal leaves it (palette, font, empty display list)
void bus_init(void);

// core 0, the program's side: the I/O page at $9F00-$9FFF by its low byte, as a 65C02 reaches it.
// Each access takes 4 CPU cycles (STA/LDA absolute) plus any stall the chips impose.
void bus_write(uint8_t reg, uint8_t val);
uint8_t bus_read(uint8_t reg);
uint64_t bus_now(void);                     // the program's CPU cycle
uint32_t bus_start(void);                   // start the clock at a coming vertical blank; its frame
void bus_vsync_begin(void);                 // like WAI for the VSYNC interrupt: from here the CPU idles
uint32_t bus_vsync_end(void);               // ...until vertical blank; returns the frame it starts
uint32_t bus_frame_cycles(void);            // CPU cycles from the last vsync to now, sleep excluded
uint64_t bus_next_vblank(void);             // the CPU cycle of the next vertical blank
void bus_wait_until(uint64_t cycle);        // idle until then, as a busy loop on the CPU would
uint64_t bus_blit_cycles(void);             // modelled blitter cycles of every job so far
uint32_t bus_idle_cycles(void);             // core 0 cycles spent waiting for core 1 so far (wraps)

// core 1: before each frame and line, apply everything up to the line's start cycle
void bus_frame(uint32_t frame);
void bus_line(int y);
uint32_t bus_core1_waits(void);             // lines core 1 had to wait for the program to reach
uint64_t bus_vblank_cycle(uint32_t frame);  // the CPU cycle vertical blank starts before a frame

// core 1, the APU mixer: whether the program has passed a cycle (so every write before it is
// queued), and the next APU write at or before it, if any
bool bus_apu_ready(uint64_t cycle);
bool bus_apu_next(uint32_t sample, uint8_t *reg, uint8_t *val);

// The program's audio origin, the CPU cycle of sample 0 (core 0 sets it before its first APU write)
void bus_audio_origin(uint64_t cycle);
uint64_t bus_audio_origin_cycle(void);

// core 0, the 65C02 console (console.c): it keeps the clock itself, as the start of the instruction
// making each access, and runs the blitter's registers and timing as the emulator does
void bus_set_now(uint64_t cycle);           // the CPU is here: publish, and stay within reach of core 1
void bus_vdp_write(uint8_t reg, uint8_t val, uint32_t addr);   // addr: the VRAM byte a data port write hits
void bus_vdp_reset(void);                   // the VDP's registers to their reset state, now
void bus_vdp_read(uint8_t reg);             // the CPU read a data port: its address steps on core 1 too
void bus_quiesce(void);                     // wait until core 1 has applied every write (at a frame start)
void bus_idle_until(uint64_t cycle);        // nothing until then: core 1 may go on meanwhile, unheld
void bus_apu_write(uint8_t reg, uint8_t val);
void bus_apu_write_at(uint32_t sample, uint8_t reg, uint8_t val);   // ...the sample it reaches known
// Lua runs in real time: core 1 then stops waiting for the program's clock (video and audio alike)
// and applies writes as their times come; core 1's position is the program's idea of now
void bus_free_run(bool on);
uint64_t bus_core1_pos(void);
void bus_idle(int y);                       // core 1: work ahead while it waits for the output
void bus_blit_commit(const blit_job *j);    // a job completes now: core 1 runs it at this point
void bus_blit_drain(void);                  // wait until core 1 has run every committed job
uint8_t bus_vram_read(uint32_t addr);       // VRAM as the CPU sees it, its pending writes included
uint32_t bus_mark(void);                    // the writes queued so far (and publishes them)
bool bus_reached(uint32_t mark);            // core 1 has applied them and finished every blit
void bus_wait_core1(uint64_t cycle);        // wait until core 1 has drawn every line before cycle
bool bus_apu_idle(void);                    // the mixer has taken every APU write
