#include "vdpdemo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "blit.h"
#include "clocks.h"
#include "dvi.h"
#include "hardware/structs/m33.h"
#include "bus.h"
#include "machine.h"                                   // emulator core: the vdp struct and compositor
#include "pico.h"

extern const uint8_t console_palette[], console_font[];

// VRAM layout, as the kernal leaves it plus this scene's own data
#define VRAM_BUF0    0x00000                           // layer 0: 4 bpp 320x240 bitmaps, double buffered
#define VRAM_BUF1    0x09600
#define VRAM_BALL    0x13000                           // sprite graphics: 16x16 4 bpp
#define VRAM_BOB     0x13100                           // blitter bob: 32x32 4 bpp, 16 bytes a row
#define VRAM_TEXTMAP 0x1E000                           // layer 1: kernal text map, 64x32 cells
#define VRAM_FONT    0x1F000
#define VRAM_DLIST   0x1F800

#define BALLS 12
#define BOBS 6

enum { OP_COPY, OP_FILL, OP_KEY, OP_DMA, OP_LINE, OP_TRI };
enum { FMT_PIXEL = 8 };

#define v console_vdp                                   // the one VDP state, in bus.c
static int back;                                       // the buffer the blitter draws into
static int16_t sin_q[256];                             // sin x 16384, 256 steps a turn
static struct { int x, y, dx, dy; } balls[BALLS];
static uint32_t line32[SCREEN_W];                     // benchmark output
static uint32_t cyc_sum, cyc_max;
static volatile vdpdemo_stats_t stats;

static inline uint32_t cycles(void) {
    return m33_hw->dwt_cyccnt;
}

static void poke16(uint32_t a, uint16_t val) {
    v.vram[a] = (uint8_t)val;
    v.vram[a + 1] = (uint8_t)(val >> 8);
}

// 4 bpp pixel p at index i of a graphic starting at a (first pixel in the high nibble)
static void put4(uint32_t a, int i, uint8_t p) {
    uint8_t *b = &v.vram[a + (i >> 1)];
    *b = (i & 1) ? (uint8_t)((*b & 0xF0) | p) : (uint8_t)((*b & 0x0F) | p << 4);
}

static void text(int col, int row, uint8_t colour, const char *s) {
    for (; *s; s++, col++)
        poke16(VRAM_TEXTMAP + (uint32_t)(row * 64 + col) * 2, (uint16_t)((uint8_t)*s | colour << 12));
}

static void sprite(int i, int x, int y, int depth) {
    uint8_t *a = &v.vram[VDP_SPRITE_ADDR + i * 8];
    uint16_t gfx = VRAM_BALL / 32;
    a[0] = (uint8_t)gfx; a[1] = (uint8_t)(gfx >> 8);                        // 4 bpp
    a[2] = (uint8_t)x; a[3] = (uint8_t)((x >> 8) & 3);
    a[4] = (uint8_t)y; a[5] = (uint8_t)((y >> 8) & 3);
    a[6] = (uint8_t)(depth << 2);
    a[7] = 1 | 1 << 2 | 0xF0;                                                // 16x16, grey ramp
}

void vdpdemo_init(void) {
    memset(&v, 0, sizeof v);
    memcpy(&v.vram[VDP_PALETTE_ADDR], console_palette, 512);
    memcpy(&v.vram[VRAM_FONT], console_font, 1024);
    poke16(VRAM_DLIST, 0xFFFF);                                              // empty display list

    // layer 0: a 4 bpp bitmap in the first 16 colours, which the blitter redraws every frame
    v.layer[0].config = 0x05;                         // bitmap, 4 bpp
    v.layer[0].tile_base = VRAM_BUF0 / 512;
    v.layer[0].pal_ofs = 0;
    for (int i = 0; i < 256; i++)
        sin_q[i] = (int16_t)lrintf(16384.0f * sinf((float)i * 6.2831853f / 256.0f));
    // the bob: a green gem, lit from the top left, colour 0 around it for the key
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            int dx = x - 16, dy = y - 16, d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
            uint8_t p = d > 15 ? 0 : d > 13 ? 11 : (dx + dy < -6) ? 1 : (dx + dy < 4) ? 13 : 5;
            put4(VRAM_BOB, y * 32 + x, p);
        }
    blit_init(v.vram);

    // layer 1: the kernal's text layer (1 bpp font, 8x8, 64x32 map), spaces everywhere
    for (int i = 0; i < 64 * 32; i++)
        poke16(VRAM_TEXTMAP + (uint32_t)i * 2, ' ' | 1 << 12);
    v.layer[1].config = 0x10;
    v.layer[1].map_base = VRAM_TEXTMAP / 512;
    v.layer[1].tile_base = VRAM_FONT / 512;
    text(1, 1, 1, "PICO RETRO CONSOLE");
    text(1, 2, 7, "VDP COMPOSITOR ON THE PICO 2");
    text(1, 4, 15, "BLITTER BITMAP, TEXT, 12 SPRITES");

    // the ball: a shaded disc in the grey ramp, highlight up and to the left
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            int dx = 2 * x - 15, dy = 2 * y - 15;
            if (dx * dx + dy * dy > 225) continue;
            int hx = 2 * x - 10, hy = 2 * y - 10;
            int d = (hx * hx + hy * hy) / 40;
            put4(VRAM_BALL, y * 16 + x, (uint8_t)(d > 14 ? 1 : 15 - d));
        }
    for (int i = 0; i < BALLS; i++) {
        balls[i].x = 20 + i * 23;
        balls[i].y = 30 + (i * 37) % 180;
        balls[i].dx = (i & 1) ? 1 + i % 3 : -1 - i % 3;
        balls[i].dy = (i & 2) ? 1 + i % 2 : -1 - i % 2;
    }

    v.border = 0;
    v.dc_ctrl = 0x0F;                                 // on, layer 0, layer 1, sprites

    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;           // cycle counter (this core; core 1 sets its own)
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
}

static void go(blit_job *j, uint64_t cycle) {
    j->dst = back ? VRAM_BUF1 : VRAM_BUF0;
    j->dst_stride = 160;
    blit_go(j, cycle);
}

// One frame of the bitmap, as blitter jobs into the back buffer, all written at the start of
// vertical blank as a program would: bands, a spinning pinwheel of triangles, a polygon outline
// turning the other way, and bobs keyed over the top, some partly off the edges.
static void draw_bitmap(uint32_t frame) {
    uint64_t t = blit_vblank_cycle(frame);
    blit_job j;
    for (int b = 0; b < 15; b++) {                     // 16-row bands, drifting down
        memset(&j, 0, sizeof j);
        int y = b * 16 + (int)(frame % 32) - 16, h = 16;
        if (y < 0) { h += y; y = 0; }
        if (y + h > 240) h = 240 - y;
        if (b == 14) h = 240 - y;                      // the last band reaches the bottom
        if (h <= 0) continue;
        j.op = OP_FILL; j.format = FMT_PIXEL; j.width = 320; j.height = (uint16_t)h;
        j.colour = ((b + (int)(frame / 32)) & 1) ? 11 : 6;   // dark grey and blue
        j.xy[1] = (int16_t)y; j.xy[4] = 320; j.xy[5] = 240;
        go(&j, t);
    }
    static const uint8_t wheel[4] = { 2, 7, 8, 10 };
    int a0 = (int)(frame * 2) & 255;
    for (int i = 0; i < 12; i++) {                     // the pinwheel: 12 blades about the centre
        int a = (a0 + i * 256 / 12) & 255, b = (a + 14) & 255;
        memset(&j, 0, sizeof j);
        j.op = OP_TRI; j.width = 320; j.height = 240; j.colour = wheel[i & 3];
        j.xy[0] = 160; j.xy[1] = 120;
        j.xy[2] = (int16_t)(160 + sin_q[(a + 64) & 255] * 100 / 16384);
        j.xy[3] = (int16_t)(120 + sin_q[a] * 100 / 16384);
        j.xy[4] = (int16_t)(160 + sin_q[(b + 64) & 255] * 80 / 16384);
        j.xy[5] = (int16_t)(120 + sin_q[b] * 80 / 16384);
        go(&j, t);
    }
    int p0 = (int)(-(int)frame) & 255;
    for (int i = 0; i < 7; i++) {                      // the outline: a heptagon turning back
        int a = (p0 + i * 256 / 7) & 255, b = (p0 + (i + 1) * 256 / 7) & 255;
        memset(&j, 0, sizeof j);
        j.op = OP_LINE; j.width = 320; j.height = 240; j.colour = i & 1 ? 3 : 1;
        j.xy[0] = (int16_t)(160 + sin_q[(a + 64) & 255] * 112 / 16384);
        j.xy[1] = (int16_t)(120 + sin_q[a] * 112 / 16384);
        j.xy[2] = (int16_t)(160 + sin_q[(b + 64) & 255] * 112 / 16384);
        j.xy[3] = (int16_t)(120 + sin_q[b] * 112 / 16384);
        go(&j, t);
    }
    for (int i = 0; i < BOBS; i++) {                   // the bobs: Lissajous paths past every edge
        memset(&j, 0, sizeof j);
        j.op = OP_KEY; j.format = FMT_PIXEL; j.width = 32; j.height = 32; j.key = 0;
        j.src = VRAM_BOB; j.src_stride = 16;
        j.xy[0] = (int16_t)(144 + sin_q[(int)(frame * 3 + (uint32_t)i * 43) & 255] * 170 / 16384);
        j.xy[1] = (int16_t)(104 + sin_q[(int)(frame * 2 + (uint32_t)i * 71 + 64) & 255] * 130 / 16384);
        j.xy[4] = 320; j.xy[5] = 240;
        go(&j, t);
    }
}

void vdpdemo_frame(uint32_t frame) {
    if (frame <= 1) {                                 // first call on core 1: its own cycle counter
        m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
        m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    }
    stats = (vdpdemo_stats_t){ cyc_max, cyc_sum / SCREEN_H, CONSOLE_SYS_HZ / 31469 * 2 };
    cyc_sum = cyc_max = 0;

    // show the buffer the blitter finished last frame (all its jobs ended long before this
    // vertical blank) and draw the next one in the other
    v.layer[0].tile_base = (uint8_t)((back ? VRAM_BUF1 : VRAM_BUF0) / 512);
    back ^= 1;
    draw_bitmap(frame);
    for (int i = 0; i < BALLS; i++) {
        balls[i].x += balls[i].dx;
        balls[i].y += balls[i].dy;
        if (balls[i].x < 0 || balls[i].x > SCREEN_W - 16) balls[i].dx = -balls[i].dx;
        if (balls[i].y < 0 || balls[i].y > SCREEN_H - 16) balls[i].dy = -balls[i].dy;
        sprite(i, balls[i].x, balls[i].y, (i & 1) ? 3 : 2);   // in front, or between the layers
    }

    char buf[40];
    snprintf(buf, sizeof buf, "LINE MAX %5lu AVG %5lu CYC  ", (unsigned long)stats.line_max,
             (unsigned long)stats.line_avg);
    text(1, 27, 1, buf);
    snprintf(buf, sizeof buf, "BUDGET %5lu CYC  FRAME %6lu ", (unsigned long)stats.budget, (unsigned long)frame);
    text(1, 28, 1, buf);
    blit_stats_t b = blit_stats();
    snprintf(buf, sizeof buf, "BLIT %5lu CPU CYC, %6lu HOST/FRAME ", (unsigned long)b.modelled,
             (unsigned long)b.host);
    text(1, 26, 1, buf);
}

void vdpdemo_line(int y, uint32_t *out) {
    uint32_t t0 = cycles();
    vdp_compose_line_x2(&v, y, out);                  // each colour in both halves: doubled pixels
    uint32_t t = cycles() - t0;
    cyc_sum += t;
    if (t > cyc_max) cyc_max = t;
}

// Times vdp_compose_line_x2 on one line with different parts switched on (core 0, before video starts)
void vdpdemo_benchmark(uint32_t *out) {
    static const uint8_t modes[6] = { 0x00, 0x01, 0x03, 0x05, 0x09, 0x0F };
    vdpdemo_frame(2);
    for (int m = 0; m < 6; m++) {
        v.dc_ctrl = modes[m];
        uint32_t best = ~0u;
        for (int k = 0; k < 20; k++) {
            uint32_t t0 = cycles();
            vdp_compose_line_x2(&v, 100, line32);
            uint32_t t = cycles() - t0;
            if (t < best) best = t;
        }
        out[m] = best;
    }
    out[6] = 0;
    v.dc_ctrl = 0x0F;
}

void vdpdemo_caption(const char *s) {
    char buf[39];
    int n = 0;
    for (; s[n] && n < 38; n++) buf[n] = s[n];
    while (n < 38) buf[n++] = ' ';                     // clear what a longer caption left
    buf[38] = 0;
    text(1, 6, 15, buf);
}

vdpdemo_stats_t vdpdemo_stats(void) {
    return stats;
}
