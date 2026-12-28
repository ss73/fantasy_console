#pragma once
#include <stdint.h>

// The SID player demo; see sidplayer.c.

void sidplayer_run(void);                       // core 0: the program, never returns
void sidplayer_frame(uint32_t frame);           // core 1: vertical blank
void sidplayer_line(int y, uint32_t *out);      // core 1: one line
