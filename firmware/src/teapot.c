// The Utah teapot, spinning and flat-shaded, drawn the way a cart would draw it. The program runs
// on core 0, where the 65C02 will, and reaches the chips only through their I/O registers
// (bus.c): palette, display list and text through the VRAM data port, the layers through the VDP's
// registers, and every triangle as a blitter TRI. Its math is C standing in for the CPU's own work
// and costs no CPU cycles for now; every register access costs what it would on the 65C02, and the
// blitter's jobs take their modelled time.
//
// Each frame: show the buffer finished last frame, clear what the teapot covered when the other
// was last drawn (a pixel-mode FILL), draw the visible triangles back to front (teapot_geom.c sorts
// them), put the numbers on the text layer, then sleep until vertical blank while working out the
// next frame's triangles.

#include "teapot.h"

#include <math.h>
#include <stdio.h>

#include "pico/stdio.h"
#include <string.h>

#include "audio.h"
#include "blit.h"
#include "bus.h"
#include "dvi.h"
#include "hardware/structs/m33.h"
#include "hdmi.h"
#include "teapot_geom.h"

// I/O registers, by the low byte of $9Fxx
enum {
    ADDR0_L = 0x20, ADDR0_M, ADDR0_H, DATA0, DC_CTRL = 0x28, BORDER, DLIST_L = 0x2E, DLIST_H,
    L0_CONFIG = 0x34, L0_MAP, L0_TILE, L0_PAL, L1_CONFIG = 0x3C, L1_MAP, L1_TILE, L1_PAL,
    B_DST = 0x43, B_WIDTH = 0x46, B_HEIGHT = 0x48, B_DSTRIDE = 0x4C, B_COLOUR = 0x4E, B_FORMAT = 0x50,
    B_OP, B_GO, B_XY = 0x54,
};
enum { OP_FILL = 1, OP_TRI = 5 };
enum { FMT_PIXEL = 8 };

// VRAM: two 4 bpp bitmaps, the text map, and the kernal's font and display list
#define BUF0     0x00000
#define BUF1     0x09600
#define TEXTMAP  0x1E000
#define FONT     0x1F000
#define DLIST    0x1F800
#define PAL_POT  2                                     // palette group 2: the teapot's 15 shades
#define PAL_SKY  48                                    // 16 backdrop shades, one per band

static geom_tri tris[GEOM_TRIS];

// Numbers into text without newlib's printf, whose stack use would overrun core 0's 2.6 KB (the
// rest of its scratch bank holds the HDMI encoder's tables)
static char *put_s(char *p, const char *s) {
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_u(char *p, uint32_t v, int width) {   // right-aligned in width characters
    char d[10];
    int n = 0;
    do {
        d[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (width-- > n)
        *p++ = ' ';
    while (n)
        *p++ = d[--n];
    return p;
}

// ---- the program's register helpers, as a 65C02 program would have them

static void w(uint8_t r, uint8_t v) {
    bus_write(r, v);
}

static void w16(uint8_t r, uint16_t v) {
    w(r, (uint8_t)v);
    w((uint8_t)(r + 1), (uint8_t)(v >> 8));
}

static void vram_at(uint32_t a) {                      // data port 0 at a, stepping by 1
    w(ADDR0_L, (uint8_t)a);
    w(ADDR0_M, (uint8_t)(a >> 8));
    w(ADDR0_H, (uint8_t)(0x10 | ((a >> 16) & 1)));
}

static void colour(int i, int r, int g, int b) {
    uint16_t c = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    vram_at(VDP_PALETTE_ADDR + (uint32_t)i * 2);
    w(DATA0, (uint8_t)c);
    w(DATA0, (uint8_t)(c >> 8));
}

static void text(int col, int row, uint8_t c, const char *s) {
    vram_at(TEXTMAP + (uint32_t)(row * 64 + col) * 2);
    for (; *s; s++) {
        w(DATA0, (uint8_t)*s);
        w(DATA0, (uint8_t)(c << 4));                   // 1 bpp text: the colour in bits 12-15
    }
}

static void setup(void) {
    for (int i = 1; i < 16; i++) {                     // terracotta, dark brown to a peach highlight
        float f = (float)(i - 1) / 14.0f;
        colour(PAL_POT * 16 + i, (int)(40 + 215 * f), (int)(14 + 190 * f * f), (int)(8 + 160 * f * f * f));
    }
    for (int k = 0; k < 16; k++)                       // night blue at the top to dusk purple
        colour(PAL_SKY + k, 6 + k * 3, 8 + k * 2, 30 + k * 4);
    vram_at(DLIST);                                    // the display list: a new backdrop every 15 lines
    for (int k = 0; k < 16; k++) {
        w(DATA0, (uint8_t)(k * 15)); w(DATA0, 0);
        w(DATA0, BORDER); w(DATA0, (uint8_t)(PAL_SKY + k));
    }
    w(DATA0, 0xFF); w(DATA0, 0xFF);
    w16(DLIST_L, DLIST / 4);

    w(L0_CONFIG, 0x05);                                // layer 0: 4 bpp bitmap
    w(L0_TILE, BUF0 / 512);
    w(L0_PAL, PAL_POT);
    w(L1_CONFIG, 0x10);                                // layer 1: 1 bpp text, 8x8, 64x32 map
    w(L1_MAP, TEXTMAP / 512);
    w(L1_TILE, FONT / 512);
    text(1, 1, 1, "UTAH TEAPOT");
    text(1, 2, 15, "BLITTER TRIANGLES, PAINTER'S ORDER");
    w16(B_DSTRIDE, 160);                               // the blitter: 4 bpp bitmaps, pixel mode
    w(B_FORMAT, FMT_PIXEL);
    w16(B_XY + 8, 320);                                // FILL clips to the 320x240 bitmap
    w16(B_XY + 10, 240);
    w(DC_CTRL, 0x17);                                  // display, both layers, display list
}

// ---- core 1: the renderer, timed

static uint32_t cyc_sum, cyc_max;
static volatile uint32_t line_max, line_avg;

void teapot_frame(uint32_t frame) {
    if (frame <= 1) {
        m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
        m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    }
    line_max = cyc_max;
    line_avg = cyc_sum / SCREEN_H;
    cyc_sum = cyc_max = 0;
    bus_frame(frame);
}

void teapot_line(int y, uint32_t *out) {
    bus_line(y);
    uint32_t t0 = m33_hw->dwt_cyccnt;
    vdp_compose_line_x2(&console_vdp, y, out);
    uint32_t t = m33_hw->dwt_cyccnt - t0;
    cyc_sum += t;
    if (t > cyc_max)
        cyc_max = t;
}

// ---- core 0: the program

void teapot_run(void) {
    geom_init();
    float yaw = 0.0f, t = 0.0f;
    int n = geom_frame(yaw, 0.35f, tris);
    bus_start();
    setup();
    bus_vsync_begin();
    uint32_t frame = bus_vsync_end(), shown = 0, second = frame;
    uint64_t blit_mark = bus_blit_cycles();
    int back = 0;
    char buf[48];
    struct { int x0, y0, x1, y1; } dirty[2] = { { 0, 0, 320, 240 }, { 0, 0, 320, 240 } };
    for (;;) {
        // show what the blitter finished last frame, and draw into the other buffer
        w(L0_TILE, (uint8_t)((back ? BUF1 : BUF0) / 512));
        back ^= 1;
        uint32_t dst = back ? BUF1 : BUF0;
        w(B_DST, (uint8_t)dst); w(B_DST + 1, (uint8_t)(dst >> 8)); w(B_DST + 2, (uint8_t)(dst >> 16));
        if (dirty[back].x1 > dirty[back].x0) {         // clear what this buffer last showed
            w16(B_XY, (uint16_t)dirty[back].x0);
            w16(B_XY + 2, (uint16_t)dirty[back].y0);
            w16(B_WIDTH, (uint16_t)(dirty[back].x1 - dirty[back].x0));
            w16(B_HEIGHT, (uint16_t)(dirty[back].y1 - dirty[back].y0));
            w(B_COLOUR, 0);
            w(B_OP, OP_FILL);
            w(B_GO, 1);
        }
        w16(B_WIDTH, 320);                             // TRI clips to WIDTH x HEIGHT
        w16(B_HEIGHT, 240);
        w(B_OP, OP_TRI);
        int bx0 = 320, by0 = 240, bx1 = 0, by1 = 0;
        for (int i = 0; i < n; i++) {
            const geom_tri *g = &tris[i];
            w(B_COLOUR, g->shade);
            for (int k = 0; k < 3; k++) {
                w16((uint8_t)(B_XY + k * 4), (uint16_t)g->x[k]);
                w16((uint8_t)(B_XY + k * 4 + 2), (uint16_t)g->y[k]);
                if (g->x[k] < bx0) bx0 = g->x[k];
                if (g->x[k] + 1 > bx1) bx1 = g->x[k] + 1;
                if (g->y[k] < by0) by0 = g->y[k];
                if (g->y[k] + 1 > by1) by1 = g->y[k] + 1;
            }
            w(B_GO, 1);
        }
        dirty[back].x0 = bx0 < 0 ? 0 : bx0;            // what to clear before drawing here again
        dirty[back].y0 = by0 < 0 ? 0 : by0;
        dirty[back].x1 = bx1 > 320 ? 320 : bx1;
        dirty[back].y1 = by1 > 240 ? 240 : by1;
        w16(B_XY + 8, 320);                            // the TRIs used these: FILL's clip again
        w16(B_XY + 10, 240);
        // the numbers, on the text layer: the data port first waits for the blitter to finish
        uint32_t blit = (uint32_t)(bus_blit_cycles() - blit_mark);
        blit_mark = bus_blit_cycles();
        char *p = put_u(buf, (uint32_t)n, 4);
        p = put_s(p, " TRIANGLES  BLIT ");
        p = put_s(put_u(p, blit, 6), " CYC  ");
        *p = 0;
        text(1, 27, 13, buf);
        p = put_s(buf, "CPU ");
        p = put_u(p, bus_frame_cycles(), 6);
        p = put_s(p, " OF ");
        p = put_s(put_u(p, CYCLES_PER_FRAME, 6), " CYC A FRAME  ");
        *p = 0;
        text(1, 28, 13, buf);
        shown++;

        bus_vsync_begin();                             // asleep until vertical blank, meanwhile:
        yaw += 0.021f;
        t += 0.013f;
        n = geom_frame(yaw, 0.32f + 0.22f * sinf(t), tris);
        if (frame - second >= 60) {                    // once a second, the status over USB
            blit_stats_t b = blit_stats();
            static char line[200];
            p = put_s(line, "teapot: ");
            p = put_s(put_u(p, shown, 0), " frames/s, ");
            p = put_s(put_u(p, (uint32_t)n, 0), " triangles, blit ");
            p = put_s(put_u(p, b.modelled, 0), " CPU cycles a frame (core 1 ");
            p = put_s(put_u(p, b.host, 0), "); line max ");
            p = put_s(put_u(p, line_max, 0), " avg ");
            p = put_s(put_u(p, line_avg, 0), "; ");
            p = put_s(put_u(p, dvi_late_lines(), 0), " late lines, ");
            p = put_s(put_u(p, bus_core1_waits(), 0), " core 1 waits; ");
            p = put_s(put_u(p, hdmi_missed_lines(), 0), " lines without audio, ");
            p = put_s(put_u(p, audio_underruns(), 0), " underruns");
            *p = 0;
            stdio_puts_raw(line);
            shown = 0;
            second = frame;
        }
        frame = bus_vsync_end();
    }
}
