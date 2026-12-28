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
bool bus_apu_next(uint64_t cycle, uint8_t *reg, uint8_t *val);
