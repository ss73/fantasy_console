// Worst-case scenes for the VDP compositor, at the spec's limits: both layers at 8 bpp, scrolled to
// odd offsets so every line starts and ends on part of a tile, every pixel opaque, random flips,
// and a full per-line sprite budget at every depth. Each scene runs live on core 1 for
// STRESS_FRAMES frames (with HDMI audio on core 0, as in a game) and records its worst line.

#include "stress.h"

#include <string.h>

#include "dvi.h"
#include "hardware/structs/m33.h"
#include "bus.h"
#include "machine.h"
#include "pico.h"

extern const uint8_t console_palette[];

#define STRESS_FRAMES 120
#define VRAM_TILES  0x00000                            // 16 KB of 8 bpp tiles (or a bitmap from 0)
#define VRAM_MAP0   0x08000                            // 64x32 cells
#define VRAM_MAP1   0x09000
#define VRAM_SPR    0x14000                            // sprite graphics

#define v console_vdp                                   // the one VDP state, in bus.c
static uint32_t rng = 0x12345678;
static int scene = -1;
static uint32_t scene_frame, cyc_sum, cyc_max, late0;
static volatile stress_result_t results[STRESS_SCENES];

static const char *const names[STRESS_SCENES] = {
    "2 layers 8bpp 8x8 tiles, scrolled, flipped",
    "2 layers 8bpp 16x16 tiles, scrolled, flipped",
    "2 layers 4bpp 8x8 tiles, scrolled, flipped",
    "2 layers 8bpp bitmaps",
    "32 sprites 8 wide per line, no layers",
    "10 sprites 64 wide per line, no layers",
    "1 sprite 64 + 29 sprites 8 wide per line, no layers",
    "8bpp 8x8 layers + 32 sprites 8 wide",
    "8bpp 8x8 layers + 10 sprites 64 wide",
    "8bpp 8x8 layers + 1 sprite 64 + 29 sprites 8 wide",
    "8bpp 16x16 layers + 32 4bpp flipped sprites 8 wide",
};

static uint32_t rnd(void) {
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng;
}

static void poke16(uint32_t a, uint16_t val) {
    v.vram[a] = (uint8_t)val;
    v.vram[a + 1] = (uint8_t)(val >> 8);
}

// opaque noise: every byte nonzero, so no pixel is skipped (at 4 bpp both nibbles nonzero)
static void noise(uint32_t a, uint32_t n, int bpp) {
    for (uint32_t i = 0; i < n; i++) {
        uint8_t b = (uint8_t)rnd();
        if (bpp == 4) b = (uint8_t)(((b >> 4) ? b : b | 0x10) | ((b & 15) ? 0 : 1));
        else if (!b) b = 1;
        v.vram[a + i] = b;
    }
}

static void tile_layers(int bpp, int tw) {
    int tile_bytes = tw * tw * bpp / 8, ntiles = 0x8000 / 2 / tile_bytes;
    noise(VRAM_TILES, (uint32_t)(ntiles * tile_bytes), bpp);
    for (int m = 0; m < 2; m++)
        for (int i = 0; i < 64 * 32; i++)                                   // random tiles and flips
            poke16((m ? VRAM_MAP1 : VRAM_MAP0) + (uint32_t)i * 2,
                   (uint16_t)((rnd() % (uint32_t)ntiles) | (rnd() & 0x0C00) | (rnd() & 0xF000)));
    uint8_t cfg = (uint8_t)((bpp == 8 ? 3 : bpp == 4 ? 2 : 1) << 1 | (tw == 16 ? 8 : 0) | 1 << 4);
    for (int n = 0; n < 2; n++) {
        v.layer[n].config = cfg;                                            // 64x32 map
        v.layer[n].map_base = (uint8_t)((n ? VRAM_MAP1 : VRAM_MAP0) / 512);
        v.layer[n].tile_base = VRAM_TILES / 512;
    }
}

static void bitmap_layers(void) {
    noise(VRAM_TILES, SCREEN_W * SCREEN_H, 8);                             // both show the same bitmap
    for (int n = 0; n < 2; n++) {
        v.layer[n].config = 3 << 1 | 1;
        v.layer[n].tile_base = VRAM_TILES / 512;
    }
}

// 64-line-tall sprites at the given bpp, `big` 64 wide and `small` 8 wide on every line of each
// band, which fills the per-line budget (12 slots for a 64-wide sprite, 4 for an 8-wide one, 128 in
// all); they overlap, run off both edges and use all three depths
static void sprites(int big, int small, int bpp, bool flip) {
    const int h = 64, n = big + small;
    noise(VRAM_SPR, 64 * 64 * bpp / 8, bpp);                               // shared by both sizes
    uint16_t gfx = (uint16_t)(VRAM_SPR / 32 | (bpp == 8 ? 0x8000 : 0));
    for (int i = 0; i < 128; i++) {
        uint8_t *a = &v.vram[VDP_SPRITE_ADDR + i * 8];
        int band = i / n, k = i % n, w = k < big ? 64 : 8;
        int x = k * (SCREEN_W + 32) / n - 16, y = 20 + band * (h + 16);
        bool on = band < 3 && y + h <= SCREEN_H;
        a[0] = (uint8_t)gfx; a[1] = (uint8_t)(gfx >> 8);
        a[2] = (uint8_t)x; a[3] = (uint8_t)((x >> 8) & 3);
        a[4] = (uint8_t)y; a[5] = (uint8_t)((y >> 8) & 3);
        a[6] = (uint8_t)(on ? (1 + k % 3) << 2 | (flip ? k & 3 : 0) | 0x10 : 0);
        a[7] = (uint8_t)((w == 64 ? 3 : 0) | 3 << 2 | (k & 15) << 4);
    }
}

static void setup(int s) {
    memset(v.vram, 0, VDP_PALETTE_ADDR);
    memset(&v.vram[VDP_SPRITE_ADDR], 0, 1024);
    v.dc_ctrl = 0x07;                                                       // on, both layers
    switch (s) {
    case 0: tile_layers(8, 8); break;
    case 1: tile_layers(8, 16); break;
    case 2: tile_layers(4, 8); break;
    case 3: bitmap_layers(); break;
    case 4: v.dc_ctrl = 0x09; sprites(0, 32, 8, false); break;
    case 5: v.dc_ctrl = 0x09; sprites(10, 0, 8, false); break;
    case 6: v.dc_ctrl = 0x09; sprites(1, 29, 8, false); break;
    case 7: v.dc_ctrl = 0x0F; tile_layers(8, 8); sprites(0, 32, 8, true); break;
    case 8: v.dc_ctrl = 0x0F; tile_layers(8, 8); sprites(10, 0, 8, true); break;
    case 9: v.dc_ctrl = 0x0F; tile_layers(8, 8); sprites(1, 29, 8, true); break;
    case 10: v.dc_ctrl = 0x0F; tile_layers(8, 16); sprites(0, 32, 4, true); break;
    }
}

void stress_init(void) {
    memset(&v, 0, sizeof v);
    memcpy(&v.vram[VDP_PALETTE_ADDR], console_palette, 512);
    v.border = 0;
}

void stress_frame(uint32_t frame) {
    if (scene < 0) {
        m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;        // core 1's own cycle counter
        m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    }
    if (scene < 0 || ++scene_frame == STRESS_FRAMES) {
        if (scene >= 0) {
            results[scene] = (stress_result_t){ names[scene], cyc_max,
                                                cyc_sum / (SCREEN_H * (STRESS_FRAMES - 2)),
                                                dvi_late_lines() - late0 };
        }
        scene = (scene + 1) % STRESS_SCENES;
        setup(scene);                                  // may overrun this vblank; not counted
        scene_frame = 0;
    }
    if (scene_frame == 2) {                            // measure from the third frame on
        cyc_sum = cyc_max = 0;
        late0 = dvi_late_lines();
    }
    for (int n = 0; n < 2; n++) {                      // odd offsets, different per layer
        v.layer[n].scroll_x = (uint16_t)((frame * (n ? 3 : 5) + 3) & 0x1FF);
        v.layer[n].scroll_y = (uint16_t)((frame * (n ? 1 : 2)) & 0xFF);
    }
}

void stress_line(int y, uint32_t *out) {
    uint32_t t0 = m33_hw->dwt_cyccnt;
    vdp_compose_line_x2(&v, y, out);
    uint32_t t = m33_hw->dwt_cyccnt - t0;
    if (scene_frame >= 2) {
        cyc_sum += t;
        if (t > cyc_max) cyc_max = t;
    }
}

// Each scene's line 60 timed alone on the calling core, before video starts (best of 10)
void stress_bench(uint32_t *out) {
    static uint32_t buf[SCREEN_W];
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    for (int s = 0; s < STRESS_SCENES; s++) {
        setup(s);
        v.layer[0].scroll_x = 3; v.layer[1].scroll_x = 5;
        uint32_t best = ~0u;
        for (int k = 0; k < 10; k++) {
            uint32_t t0 = m33_hw->dwt_cyccnt;
            vdp_compose_line_x2(&v, 60, buf);
            uint32_t t = m33_hw->dwt_cyccnt - t0;
            if (t < best) best = t;
        }
        out[s] = best;
    }
}

// Worst-case blitter jobs, each timed alone on the calling core (host cycles) next to its modelled
// cost (CPU cycles at 8 MHz)
static void blit_time(const char *name, blit_job j, void (*print)(const char *, uint32_t, uint32_t)) {
    noise(0x00000, 0x13000, 8);                        // a busy source and destination
    uint32_t model = blit_run_job(v.vram, &j, false, NULL, NULL);
    uint32_t t0 = m33_hw->dwt_cyccnt;
    blit_run_job(v.vram, &j, true, NULL, NULL);
    print(name, m33_hw->dwt_cyccnt - t0, model);
}

void stress_blit_bench(void (*print)(const char *, uint32_t, uint32_t)) {
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    blit_job j;
    memset(&j, 0, sizeof j);
    j.op = 1; j.format = 1; j.width = 320; j.height = 240; j.dst_stride = 320; j.colour = 7;
    blit_time("FILL 320x240 8bpp", j, print);
    j.format = 0; j.dst_stride = 160;
    blit_time("FILL 320x240 4bpp", j, print);
    j.op = 0; j.format = 1; j.src = 0x13000; j.dst = 0; j.width = 160; j.height = 120;
    j.src_stride = 160; j.dst_stride = 320;
    blit_time("COPY 160x120 8bpp", j, print);
    j.op = 2; j.key = 0;
    blit_time("KEY 160x120 8bpp", j, print);
    j.format = 1 | 2;
    blit_time("KEY 160x120 8bpp flipped", j, print);
    j.op = 2; j.format = 8; j.src = 0x13000; j.dst = 0; j.width = 64; j.height = 64;
    j.src_stride = 32; j.dst_stride = 160; j.xy[0] = 33; j.xy[1] = 20; j.xy[2] = 0; j.xy[3] = 0;
    j.xy[4] = 320; j.xy[5] = 240;
    blit_time("KEY 64x64 4bpp bob, odd x", j, print);
    memset(&j, 0, sizeof j);
    j.op = 5; j.format = 1; j.width = 320; j.height = 240; j.dst_stride = 320; j.colour = 9;
    j.xy[0] = 10; j.xy[1] = 5; j.xy[2] = 310; j.xy[3] = 120; j.xy[4] = 40; j.xy[5] = 235;
    blit_time("TRI large 8bpp", j, print);
    j.format = 0; j.dst_stride = 160;
    j.xy[0] = 160; j.xy[1] = 120; j.xy[2] = 260; j.xy[3] = 120; j.xy[4] = 237; j.xy[5] = 148;
    blit_time("TRI blade 4bpp", j, print);
    j.xy[2] = 230; j.xy[3] = 49; j.xy[4] = 210; j.xy[5] = 70;
    blit_time("TRI sliver, no pixels", j, print);
    {                                                  // 100 teapot-sized triangles: about 10 rows each
        j.xy[0] = 100; j.xy[1] = 100; j.xy[2] = 112; j.xy[3] = 104; j.xy[4] = 104; j.xy[5] = 110;
        uint32_t model = blit_run_job(v.vram, &j, false, NULL, NULL);
        uint32_t t0 = m33_hw->dwt_cyccnt;
        for (int i = 0; i < 100; i++) blit_run_job(v.vram, &j, true, NULL, NULL);
        uint32_t t1 = m33_hw->dwt_cyccnt;
        for (int i = 0; i < 100; i++) blit_run_job(v.vram, &j, false, NULL, NULL);
        uint32_t t2 = m33_hw->dwt_cyccnt;
        print("TRI small x100, drawn", t1 - t0, model * 100);
        print("TRI small x100, costed only", t2 - t1, model * 100);
        blit_job z = j;                                // where a small job's fixed cost goes
        z.xy[2] = 100; z.xy[3] = 100; z.xy[4] = 100; z.xy[5] = 100;     // zero area: returns at once
        t0 = m33_hw->dwt_cyccnt;
        for (int i = 0; i < 100; i++) blit_run_job(v.vram, &z, false, NULL, NULL);
        print("TRI zero area x100", m33_hw->dwt_cyccnt - t0, 100);
        z = j; z.xy[0] = -50; z.xy[2] = -40; z.xy[4] = -45;           // off the left edge: box empty
        t0 = m33_hw->dwt_cyccnt;
        for (int i = 0; i < 100; i++) blit_run_job(v.vram, &z, false, NULL, NULL);
        print("TRI off screen x100", m33_hw->dwt_cyccnt - t0, 100);
        z = j; z.op = 1; z.format = 0; z.width = 4; z.height = 1;      // the smallest FILL
        t0 = m33_hw->dwt_cyccnt;
        for (int i = 0; i < 100; i++) blit_run_job(v.vram, &z, true, NULL, NULL);
        print("FILL 4x1 x100", m33_hw->dwt_cyccnt - t0, 100);
    }
    j.op = 4; j.xy[0] = 0; j.xy[1] = 0; j.xy[2] = 319; j.xy[3] = 239;
    blit_time("LINE 320x240 diagonal", j, print);
}

bool stress_result(int i, stress_result_t *r) {
    *r = *(stress_result_t *)&results[i];
    return r->name != NULL;
}
