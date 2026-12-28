#pragma once
#include <stdbool.h>
#include <stdint.h>

// DVI output through HSTX: 640x480 at 60 Hz, showing a 320x240 picture with every pixel doubled
// in both directions. Pixels are RGB565.
//
// Core 0 owns the HSTX and the two DMA channels (an interrupt per scanline); core 1 renders the
// picture one line ahead of the beam into a small ring of line buffers, through a callback.

#define DVI_WIDTH  320
#define DVI_HEIGHT 240

// Where the four TMDS pairs are: each value is the GPIO of the pair's + pin (12, 14, 16 or 18; the
// - pin is the next one up). The order differs between breakouts, so it is a setting.
typedef struct {
    uint8_t d0;     // lane 0, blue
    uint8_t d1;     // lane 1, green
    uint8_t d2;     // lane 2, red
    uint8_t clk;
} dvi_pins_t;

// The Pico DVI Sock (checked on a TV): D0 on 12/13, clock 14/15, D2 16/17, D1 18/19
#define DVI_PINS_PICO_DVI_SOCK ((dvi_pins_t){ .d0 = 12, .d1 = 18, .d2 = 16, .clk = 14 })

// Renders logical line y (0..239) into out: one 32-bit word per pixel, the RGB565 colour in both
// halves (HSTX sends each half as one 640-wide pixel, so the word is the doubled pixel).
typedef void (*dvi_line_fn)(int y, uint32_t *out);

// Called once per frame on core 1 during vertical blanking, before line 0 is rendered.
typedef void (*dvi_frame_fn)(uint32_t frame);

// Sets up HSTX, DMA and the interrupt on the calling core (core 0) and starts the output. With
// hdmi, each line's blanking carries the data islands from hdmi.c (call hdmi_init first);
// without, it is plain DVI, for monitors that don't take HDMI.
void dvi_start(dvi_pins_t pins, bool hdmi);

// Called on core 1 while the renderer waits for the output: next_line is the line it renders next,
// DVI_HEIGHT for the next frame's first
typedef void (*dvi_idle_fn)(int next_line);
void dvi_set_idle(dvi_idle_fn fn);

// Runs the renderer loop on the calling core (core 1); never returns.
void dvi_render_loop(dvi_frame_fn frame, dvi_line_fn line);

// Frames sent since dvi_start
uint32_t dvi_frame_count(void);

// Lines the renderer finished only after the output had started sending them (shown torn or stale)
uint32_t dvi_late_lines(void);

static inline uint32_t dvi_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    uint32_t c = (uint32_t)(r & 0xf8) << 8 | (uint32_t)(g & 0xfc) << 3 | (uint32_t)b >> 3;
    return c | c << 16;
}
