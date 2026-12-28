#pragma once
#include <stdint.h>

// The teapot demo: a program on core 0 that reaches the chips only through their registers.

void teapot_run(void);                          // core 0, never returns
void teapot_frame(uint32_t frame);              // core 1 renderer
void teapot_line(int y, uint32_t *out);
