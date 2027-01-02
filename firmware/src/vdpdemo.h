#pragma once
#include <stdint.h>

// A scene for the VDP compositor, set up directly in VRAM the way a cart would: a scrolling 4 bpp
// tile layer, the kernal's text layer on top and bouncing sprites, some between the layers and
// some in front. Each line is drawn by the emulator's vdp_compose_line_x2 and timed in CPU cycles.

typedef struct {
    uint32_t line_max;      // most cycles any line took, last frame
    uint32_t line_avg;      // average cycles per line, last frame
    uint32_t budget;        // cycles available per line (two DVI lines)
} vdpdemo_stats_t;

void vdpdemo_init(void);                       // call before the renderer starts
void vdpdemo_frame(uint32_t frame);            // core 1, vertical blank
void vdpdemo_line(int y, uint32_t *out);       // core 1, each line
vdpdemo_stats_t vdpdemo_stats(void);
void vdpdemo_caption(const char *s);           // core 1: a line of text under the title
void vdpdemo_benchmark(uint32_t *out);        // 7 timings, see vdpdemo.c
