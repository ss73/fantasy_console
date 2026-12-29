#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../core/cpu65c02.h"

// A PSID player: the tune's own 6502 code runs on the emulator's CPU core against a 64 KB C64
// memory image, and its SID register writes come out as APU register writes. Plain C with no
// chip access, so the firmware and desktop tools share it.
//
// SID voices 1-3 play on APU voices 0-2. APU voice 3 shadows SID voice 3 silently, so SID voice
// 1 can take sync and ring modulation from it (the APU's voice 0 modulates from voice 3, the
// SID's voice 1 from voice 3 of its three).

// An APU register write (the low byte of $9Fxx minus $60) at a C64 cycle of the current call
typedef void (*sid_apu_fn)(void *ctx, uint32_t cycle, uint8_t reg, uint8_t val);

typedef struct {
    char name[33], author[33], released[33];
    uint16_t load, init, play;
    uint8_t songs, start_song;                         // start_song counts from 1
    uint32_t speed;                                    // bit n: song n + 1 timed by CIA, not VBI
    bool ntsc, mos8580;
} sid_info;

typedef struct {
    sid_info info;
    uint8_t mem[65536];
    cpu65c02 cpu;
    uint32_t clock;                                    // C64 CPU clock, Hz
    uint32_t period;                                   // C64 cycles between play calls
    uint32_t now;                                      // cycle within the current call
    uint64_t total;                                    // C64 cycles since the song started
    uint8_t sid[32];                                   // SID registers as last written
    uint16_t cia_latch;
    bool cia_written;
    uint32_t osc3_phase, osc3_noise;
    uint64_t osc3_at;
    // the APU as the translation last left it
    uint8_t apu_sel;
    uint8_t apu_vol[4], apu_wave[4], apu_pw[4], apu_ctrl[4];
    sid_apu_fn out;
    void *ctx;
    const uint8_t *data;                               // the tune as loaded, to restart a song
    uint32_t len;
    const char *error;
} sidplay;

// Parses a PSID file and copies the tune into memory; false (and error set) if it can't play it
bool sid_load(sidplay *s, const uint8_t *data, uint32_t len, sid_apu_fn out, void *ctx);
// Resets the C64 side and the APU, then runs the tune's init for a song (1-based)
void sid_start(sidplay *s, int song);
// Runs the tune's play routine once; call it every s->period C64 cycles
void sid_play(sidplay *s);
