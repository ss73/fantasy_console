/* Drawing helpers for the firmware screens. See ui.h. */
#include "ui.h"

extern const unsigned char font_8x8[1024];        /* rom/font.bin, built in */
extern const unsigned char palette_rgb565[512];   /* rom/palette.bin */

#define REPEAT_WAIT 18          /* frames before a held direction repeats */
#define REPEAT_RATE 4

void ui_fill(ui_fb fb, int x, int y, int w, int h, uint16_t c)
{
    for (int j = y < 0 ? 0 : y; j < y + h && j < SCREEN_H; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < SCREEN_W; i++) fb[j][i] = c;
}

void ui_frame(ui_fb fb, int x, int y, int w, int h, uint16_t c)
{
    ui_fill(fb, x, y, w, 1, c);
    ui_fill(fb, x, y + h - 1, w, 1, c);
    ui_fill(fb, x, y, 1, h, c);
    ui_fill(fb, x + w - 1, y, 1, h, c);
}

void ui_text_at(ui_fb fb, int x, int y, const char *s, uint16_t c)
{
    for (; *s; s++, x += 8) {
        unsigned ch = (unsigned char)*s;
        if (ch >= 128) ch = '?';
        if (ch >= 'a' && ch <= 'z') ch -= 32;       /* the console's own look: capitals */
        const unsigned char *g = &font_8x8[ch * 8];
        for (int gy = 0; gy < 8; gy++)
            for (int gx = 0; gx < 8; gx++) {
                int px = x + gx, py = y + gy;
                if (px < 0 || py < 0 || px >= SCREEN_W || py >= SCREEN_H) continue;
                if (g[gy] & (0x80 >> gx)) fb[py][px] = c;
            }
    }
}

void ui_text(ui_fb fb, int col, int row, const char *s, uint16_t c)
{
    ui_text_at(fb, col * 8, row * 8, s, c);
}

void ui_dim(ui_fb fb)
{
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) fb[y][x] = (uint16_t)((fb[y][x] >> 2) & 0x39E7);
}

void ui_to_frame(const ui_fb in, uint16_t out[SCREEN_H][FB_W])
{
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) out[y][2 * x] = out[y][2 * x + 1] = in[y][x];
}

void ui_from_frame(const uint16_t in[SCREEN_H][FB_W], ui_fb out)
{
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            uint16_t a = in[y][2 * x], b = in[y][2 * x + 1];
            out[y][x] = (uint16_t)(((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1) + (a & b & 0x0821));
        }
}

uint16_t ui_palette(uint8_t i)
{
    return (uint16_t)(palette_rgb565[i * 2] | (palette_rgb565[i * 2 + 1] << 8));
}

uint16_t ui_pad_pressed(ui_pad *p, uint16_t pad)
{
    uint16_t pressed = (uint16_t)(pad & ~p->prev);
    p->prev = pad;
    uint16_t dir = pad & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_L | PAD_R);
    if (dir && !(pressed & dir)) {
        p->hold++;
        if (p->hold >= REPEAT_WAIT && (p->hold - REPEAT_WAIT) % REPEAT_RATE == 0) pressed |= dir;
    } else {
        p->hold = 0;
    }
    return pressed;
}

void ui_pad_reset(ui_pad *p)
{
    p->prev = 0xFFFF;
    p->hold = 0;
}
