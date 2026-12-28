#pragma once
#include <stdint.h>

// The 65C02 console: the kernal, BASIC and the carts in flash on core 0; see console.c.

void console_init(void);                    // core 0, after bus_init and before core 1 starts
void console_run(void);                     // core 0, once the video runs: the launcher; never returns
void console_frame(uint32_t frame);         // core 1: before each frame
void console_line(int y, uint32_t *out);    // core 1: draws line y
