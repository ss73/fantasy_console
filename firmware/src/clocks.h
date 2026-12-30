#pragma once
#include <stdint.h>

// The console's system clock: 252 MHz, so HSTX at 126 MHz (two bits per cycle) gives exactly the
// 252 Mbit/s TMDS rate of 640x480 at 60 Hz (25.2 MHz pixels), and PWM audio and the HDMI audio
// clock regeneration values (N = 6272, CTS = 28000) come out exact.
#define CONSOLE_SYS_HZ  252000000u
#define CONSOLE_HSTX_HZ (CONSOLE_SYS_HZ / 2)

// Slows the flash interface, raises the core voltage a step and switches clk_sys to 252 MHz and
// clk_hstx to 126 MHz. Call first thing in main(), before stdio.
void console_clocks_init(void);
// Sets the flash interface's divider again (after the boot ROM has used flash); runs from RAM
void console_flash_divider(void);
