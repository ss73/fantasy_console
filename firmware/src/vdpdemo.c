#include "vdpdemo.h"

#include <stdio.h>
#include <string.h>

#include "clocks.h"
#include "dvi.h"
#include "hardware/structs/m33.h"
#include "machine.h"                                   // emulator core: the vdp struct and compositor
#include "pico.h"

extern const uint8_t console_palette[], console_font[];

// VRAM layout, as the kernal leaves it plus this scene's own data
#define VRAM_TILES   0x00000                           // layer 0: 16x16 4 bpp tiles, 128 bytes each
#define VRAM_MAP0    0x02000                           // layer 0: 32x32 cells
#define VRAM_BALL    0x10000                           // sprite graphics: 16x16 4 bpp
#define VRAM_TEXTMAP 0x1E000                           // layer 1: kernal text map, 64x32 cells
#define VRAM_FONT    0x1F000
#define VRAM_DLIST   0x1F800

#define BALLS 12

static vdp v;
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

    // layer 0 tile: a bevelled block, light top-left edge, dark bottom-right, shaded inside
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            uint8_t p = (x == 0 || y == 0) ? 15 : (x == 15 || y == 15) ? 1 : (uint8_t)(4 + (x + y) / 4);
            put4(VRAM_TILES, y * 16 + x, p);
        }
    // its map: diagonal bands through the darker groups of the colour cube
    for (int cy = 0; cy < 32; cy++)
        for (int cx = 0; cx < 32; cx++)
            poke16(VRAM_MAP0 + (uint32_t)(cy * 32 + cx) * 2, (uint16_t)(((cx + cy) / 3 % 6 + 1) << 12));
    v.layer[0].config = 0x0C;                         // tiles, 4 bpp, 16x16, 32x32 map
    v.layer[0].map_base = VRAM_MAP0 / 512;
    v.layer[0].tile_base = VRAM_TILES / 512;

    // layer 1: the kernal's text layer (1 bpp font, 8x8, 64x32 map), spaces everywhere
    for (int i = 0; i < 64 * 32; i++)
        poke16(VRAM_TEXTMAP + (uint32_t)i * 2, ' ' | 1 << 12);
    v.layer[1].config = 0x10;
    v.layer[1].map_base = VRAM_TEXTMAP / 512;
    v.layer[1].tile_base = VRAM_FONT / 512;
    text(1, 1, 1, "PICO RETRO CONSOLE");
    text(1, 2, 7, "VDP COMPOSITOR ON THE PICO 2");
    text(1, 4, 15, "2 LAYERS, 12 SPRITES, 320X240");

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

void vdpdemo_frame(uint32_t frame) {
    if (frame <= 1) {                                 // first call on core 1: its own cycle counter
        m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
        m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    }
    stats = (vdpdemo_stats_t){ cyc_max, cyc_sum / SCREEN_H, CONSOLE_SYS_HZ / 31469 * 2 };
    cyc_sum = cyc_max = 0;

    v.layer[0].scroll_x = (uint16_t)((frame) & 0x1FF);
    v.layer[0].scroll_y = (uint16_t)((frame / 2) & 0x1FF);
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
}

void vdpdemo_line(int y, uint32_t *out) {
    uint32_t t0 = cycles();
    vdp_compose_line_x2(&v, y, out);                  // each colour in both halves: doubled pixels
    uint32_t t = cycles() - t0;
    cyc_sum += t;
    if (t > cyc_max) cyc_max = t;
}

// Times vdp_compose_line on one line with different parts switched on (core 0, before video starts)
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
