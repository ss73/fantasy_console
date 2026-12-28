#include "testcard.h"

#include "dvi.h"
#include "pico.h"

#define W DVI_WIDTH
#define H DVI_HEIGHT
#define SQ 24

static const uint8_t bars[8][3] = {
    { 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
    { 255, 0, 255 },   { 255, 0, 0 },   { 0, 0, 255 },   { 0, 0, 0 },
};

static int sq_x, sq_dx = 2;

void testcard_frame(uint32_t frame) {
    sq_x += sq_dx;
    if (sq_x <= 0 || sq_x >= W - SQ)
        sq_dx = -sq_dx;
}

void __not_in_flash_func(testcard_line)(int y, uint32_t *out) {
    const uint32_t white = dvi_rgb565(255, 255, 255), black = 0;
    if (y < 160) {                                     // colour bars, 40 pixels each
        for (int b = 0; b < 8; b++) {
            uint32_t c = dvi_rgb565(bars[b][0], bars[b][1], bars[b][2]);
            for (int x = b * 40; x < b * 40 + 40; x++)
                out[x] = c;
        }
        if (y >= 68 && y < 68 + SQ)                    // the moving square
            for (int x = sq_x; x < sq_x + SQ; x++)
                out[x] = dvi_rgb565(128, 128, 128);
    } else if (y < 200) {                              // ramps: red, green, blue, grey
        int band = (y - 160) / 10;
        for (int x = 0; x < W; x++) {
            uint8_t v = (uint8_t)(x * 255 / (W - 1));
            out[x] = dvi_rgb565(band == 0 || band == 3 ? v : 0, band == 1 || band == 3 ? v : 0,
                                band == 2 || band == 3 ? v : 0);
        }
    } else if (y < 220) {                              // single-pixel checkerboard
        for (int x = 0; x < W; x++)
            out[x] = (x ^ y) & 1 ? white : black;
    } else {                                           // vertical lines 1, 2 and 4 pixels wide
        for (int x = 0; x < W; x++) {
            int w = x < W / 3 ? 1 : x < 2 * W / 3 ? 2 : 4;
            out[x] = (x / w) & 1 ? white : black;
        }
    }
    uint32_t edge = dvi_rgb565(255, 128, 0);           // orange border: shows any cropping
    if (y == 0 || y == H - 1)
        for (int x = 0; x < W; x++)
            out[x] = edge;
    out[0] = out[W - 1] = edge;
}
