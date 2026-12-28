/* VDP line compositor: draws one 320-pixel line from the VDP's state (two
 * tile/bitmap layers, 128 sprites, the palette) as RGB565. It needs only the
 * vdp struct, so the Pico 2 firmware uses this file on its own to draw each
 * line just ahead of the DVI output; vdp.c handles the registers, the display
 * list and the line interrupt around it.
 *
 * On the Pico 2 it shares core 1 with the blitter and the audio mixer inside
 * about 16,000 cycles a line (two DVI lines at 252 MHz), so it paints back to
 * front onto one line of colour indices: backdrop, sprites behind layer 0,
 * layer 0, sprites between the layers, layer 1, sprites in front. Layers are
 * drawn a tile row at a time, a byte at a time where they can be, skipping
 * empty bytes, and only opaque pixels are written. The palette lookup is one
 * last pass. */
#include <string.h>
#include "machine.h"

#define VMASK (VRAM_SIZE - 1)

/* Every opaque pixel value p (1 and up) becomes colour index base + p: with
 * base = 0 for 8 bpp, the palette offset for 2 and 4 bpp, and the colour
 * minus one for 1 bpp. A 1 bpp pixel of colour 0 would be index 0, which a
 * layer treats as transparent, so those runs are skipped rather than drawn. */

/* Pixel t of the row at VRAM address row, first pixel in the high bits. */
static inline uint8_t pixel(const uint8_t *vram, uint32_t row, int bpp, int t)
{
    uint32_t bit = (uint32_t)t * (uint32_t)bpp;
    uint8_t b = vram[(row + (bit >> 3)) & VMASK];
    return (uint8_t)((b >> (8 - bpp - (int)(bit & 7))) & ((1 << bpp) - 1));
}

/* Draws the opaque pixels of n pixels starting at pixel t of a row, forward
 * (dt = 1) or mirrored (dt = -1). */
static void draw_slow(const uint8_t *vram, uint32_t row, int bpp, int t, int dt, int n,
                      uint8_t base, uint8_t *out)
{
    for (int i = 0; i < n; i++, t += dt) {
        uint8_t p = pixel(vram, row, bpp, t);
        if (p) out[i] = (uint8_t)(base + p);
    }
}

/* A whole row of n pixels held in contiguous bytes src, a byte at a time,
 * for a constant bpp and direction. */
static inline void draw_bytes(const uint8_t *src, int bpp, bool flip, int n, uint8_t base, uint8_t *out)
{
    int per = 8 / bpp, bytes = n / per;
    unsigned m = (1u << bpp) - 1;
    for (int i = 0; i < bytes; i++, out += per) {
        unsigned b = flip ? src[bytes - 1 - i] : src[i];
        if (!b) continue;
        for (int k = 0; k < per; k++) {     /* a select rather than a branch per pixel */
            unsigned p = (b >> (flip ? k * bpp : 8 - bpp - k * bpp)) & m;
            out[k] = (uint8_t)(p ? base + p : out[k]);
        }
    }
}

/* n pixels from pixel t of a row of row_len pixels: the byte-wise path when
 * the run is the whole row and doesn't wrap the end of VRAM, otherwise pixel
 * by pixel. */
static inline void draw_run(const uint8_t *vram, uint32_t row, int bpp, int t, int dt, int n, int row_len,
                            uint8_t base, uint8_t *out)
{
    uint32_t start = row & VMASK, bytes = (uint32_t)(row_len * bpp / 8);
    if (n != row_len || t != (dt > 0 ? 0 : row_len - 1) || start + bytes > VRAM_SIZE) {
        draw_slow(vram, row, bpp, t, dt, n, base, out);
        return;
    }
    const uint8_t *src = vram + start;
    if (bpp == 1 && n == 8 && !*src) return;      /* an empty 8-pixel row: common in text */
    if (dt > 0) {
        switch (bpp) {                      /* constant depths, so each case is its own loop */
        case 8: draw_bytes(src, 8, false, n, base, out); break;
        case 4: draw_bytes(src, 4, false, n, base, out); break;
        case 2: draw_bytes(src, 2, false, n, base, out); break;
        default: draw_bytes(src, 1, false, n, base, out); break;
        }
    } else {
        switch (bpp) {
        case 8: draw_bytes(src, 8, true, n, base, out); break;
        case 4: draw_bytes(src, 4, true, n, base, out); break;
        case 2: draw_bytes(src, 2, true, n, base, out); break;
        default: draw_bytes(src, 1, true, n, base, out); break;
        }
    }
}

static void draw_layer(const vdp *v, int n, int y, uint8_t *line)
{
    const vdp_layer *l = &v->layer[n];
    int bpp = 1 << ((l->config >> 1) & 3);

    if (l->config & 1) {                    /* bitmap, 320 wide */
        uint32_t base = (uint32_t)l->tile_base * 512 + (uint32_t)y * ((uint32_t)SCREEN_W * (uint32_t)bpp / 8);
        if (bpp == 8) draw_run(v->vram, base, 8, 0, 1, SCREEN_W, SCREEN_W, 0, line);
        else if (bpp == 1) { if (l->pal_ofs) draw_run(v->vram, base, 1, 0, 1, SCREEN_W, SCREEN_W, (uint8_t)(l->pal_ofs - 1), line); }
        else draw_run(v->vram, base, bpp, 0, 1, SCREEN_W, SCREEN_W, (uint8_t)(l->pal_ofs << 4), line);
        return;
    }

    int tw = (l->config & 8) ? 16 : 8;
    int tshift = (l->config & 8) ? 4 : 3;
    int mapw = 32 << ((l->config >> 4) & 3);
    int maph = 32 << ((l->config >> 6) & 3);
    uint32_t map = (uint32_t)l->map_base * 512;
    uint32_t tiles = (uint32_t)l->tile_base * 512;
    uint32_t tile_bytes = (uint32_t)(tw * tw * bpp / 8);
    uint32_t row_bytes = (uint32_t)(tw * bpp / 8);
    int py = (y + l->scroll_y) & ((maph << tshift) - 1);
    int ty = py & (tw - 1);
    uint32_t map_row = map + (uint32_t)((py >> tshift) * mapw) * 2;
    int wrap = (mapw << tshift) - 1;
    int px = l->scroll_x & wrap;

    for (int x = 0; x < SCREEN_W; ) {
        uint32_t ca = (map_row + (uint32_t)(px >> tshift) * 2) & VMASK;
        uint16_t cell = (uint16_t)(v->vram[ca] | (v->vram[(ca + 1) & VMASK] << 8));
        int tx = px & (tw - 1);
        int len = tw - tx;                  /* the rest of this tile's row */
        if (len > SCREEN_W - x) len = SCREEN_W - x;
        int ry = (cell & 0x0800) ? tw - 1 - ty : ty;
        uint32_t row = tiles + (cell & 0x3FF) * tile_bytes + (uint32_t)ry * row_bytes;
        int t = tx, dt = 1;
        if (cell & 0x0400) { t = tw - 1 - tx; dt = -1; }
        uint8_t hi = (uint8_t)(cell >> 12);
        if (bpp == 8) draw_run(v->vram, row, 8, t, dt, len, tw, 0, line + x);
        else if (bpp == 1) {                /* nibble = colour 1-15; colour 0 draws nothing */
            if (hi) draw_run(v->vram, row, 1, t, dt, len, tw, (uint8_t)(hi - 1), line + x);
        }
        else draw_run(v->vram, row, bpp, t, dt, len, tw, (uint8_t)(hi << 4), line + x);
        x += len;
        px = (px + len) & wrap;
    }
}

/* The sprites on this line, resolved to one colour and depth per pixel (the
 * lowest-numbered sprite wins, and a hidden opaque pixel records a
 * collision). Returns a bit mask of the depths present (bit d), 0 if none;
 * col/depth are valid between *x0 and *x1 only. */
static int resolve_sprites(vdp *v, int y, uint8_t *col, uint8_t *depth, int *x0, int *x1)
{
    uint8_t mask[SCREEN_W];                 /* read only where depth[] was set this line */
    uint8_t pix[64];
    int count = 0, pixels = 0, depths = 0;
    int lo = SCREEN_W, hi = 0;

    for (int i = 0; i < 128; i++) {
        const uint8_t *a = &v->vram[VDP_SPRITE_ADDR + i * 8];
        int d = (a[6] >> 2) & 3;
        if (!d) continue;
        int w = 8 << (a[7] & 3), h = 8 << ((a[7] >> 2) & 3);
        int sy = (a[4] | (a[5] << 8)) & 0x3FF; if (sy & 0x200) sy -= 0x400;
        if (y < sy || y >= sy + h) continue;
        if (++count > 64 || (pixels += w) > 512) break;   /* per-line limits */
        int sx = (a[2] | (a[3] << 8)) & 0x3FF; if (sx & 0x200) sx -= 0x400;
        if (sx >= SCREEN_W || sx + w <= 0) continue;

        int row = y - sy;
        if (a[6] & 2) row = h - 1 - row;
        uint32_t gfx = (uint32_t)((a[0] | (a[1] << 8)) & 0x0FFF) * 32;
        int bpp = (a[1] & 0x80) ? 8 : 4;
        uint8_t cmask = (uint8_t)(a[6] >> 4);
        uint32_t rowaddr = gfx + (uint32_t)(row * w * bpp / 8);
        int t = 0, dt = 1;
        if (a[6] & 1) { t = w - 1; dt = -1; }
        memset(pix, 0, (size_t)w);
        draw_run(v->vram, rowaddr, bpp, t, dt, w, w, bpp == 8 ? 0 : (uint8_t)(a[7] & 0xF0), pix);

        int c0 = sx < 0 ? -sx : 0, c1 = sx + w > SCREEN_W ? SCREEN_W - sx : w;
        if (sx + c0 < lo) {                 /* widen the cleared span */
            memset(depth + sx + c0, 0, (size_t)((lo < SCREEN_W ? lo : sx + c1) - (sx + c0)));
            if (lo == SCREEN_W) hi = sx + c1;
            lo = sx + c0;
        }
        if (sx + c1 > hi) {
            memset(depth + hi, 0, (size_t)(sx + c1 - hi));
            hi = sx + c1;
        }
        for (int c = c0; c < c1; c++) {
            uint8_t p = pix[c];
            if (!p) continue;
            int x = sx + c;
            if (depth[x]) {                 /* lower index already drawn here */
                v->collisions |= (uint8_t)(mask[x] & cmask);
                continue;
            }
            col[x] = p;
            depth[x] = (uint8_t)d;
            mask[x] = cmask;
            depths |= 1 << d;
        }
    }
    *x0 = lo; *x1 = hi;
    return depths;
}

static void draw_sprites(uint8_t *line, const uint8_t *col, const uint8_t *depth, int x0, int x1, int d)
{
    for (int x = x0; x < x1; x++)
        if (depth[x] == d) line[x] = col[x];
}

/* The line as colour indices. */
static void compose_indices(vdp *v, int y, uint8_t *line)
{
    uint8_t sc[SCREEN_W], sd[SCREEN_W];
    int x0 = 0, x1 = 0;
    int depths = (v->dc_ctrl & 8) ? resolve_sprites(v, y, sc, sd, &x0, &x1) : 0;

    memset(line, v->border, SCREEN_W);      /* backdrop */
    if (depths & 2) draw_sprites(line, sc, sd, x0, x1, 1);
    if (v->dc_ctrl & 2) draw_layer(v, 0, y, line);
    if (depths & 4) draw_sprites(line, sc, sd, x0, x1, 2);
    if (v->dc_ctrl & 4) draw_layer(v, 1, y, line);
    if (depths & 8) draw_sprites(line, sc, sd, x0, x1, 3);
}

/* Palette entry c (RGB565, stored little-endian in VRAM). */
static inline uint32_t pal_entry(const uint8_t *pal, unsigned c)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint16_t e;
    memcpy(&e, pal + c * 2, 2);             /* one 16-bit load: the palette is 2-byte aligned */
    return e;
#else
    return (uint32_t)(pal[c * 2] | (pal[c * 2 + 1] << 8));
#endif
}

void vdp_compose_line(vdp *v, int y, uint16_t *dst)
{
    if (!(v->dc_ctrl & 1)) {
        memset(dst, 0, SCREEN_W * sizeof *dst);
        return;
    }
    uint8_t line[SCREEN_W];
    compose_indices(v, y, line);
    const uint8_t *pal = &v->vram[VDP_PALETTE_ADDR];
    for (int x = 0; x < SCREEN_W; x++)
        dst[x] = (uint16_t)pal_entry(pal, line[x]);
}

void vdp_compose_line_x2(vdp *v, int y, uint32_t *dst)
{
    if (!(v->dc_ctrl & 1)) {
        memset(dst, 0, SCREEN_W * sizeof *dst);
        return;
    }
    uint8_t line[SCREEN_W];
    compose_indices(v, y, line);
    const uint8_t *pal = &v->vram[VDP_PALETTE_ADDR];
    for (int x = 0; x < SCREEN_W; x += 4) {
        dst[x] = pal_entry(pal, line[x]) * 0x10001u;
        dst[x + 1] = pal_entry(pal, line[x + 1]) * 0x10001u;
        dst[x + 2] = pal_entry(pal, line[x + 2]) * 0x10001u;
        dst[x + 3] = pal_entry(pal, line[x + 3]) * 0x10001u;
    }
}
