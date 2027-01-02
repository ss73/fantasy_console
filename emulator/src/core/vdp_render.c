/* VDP line compositor: draws one line from the VDP's state (two tile/bitmap
 * layers, 128 sprites, the palette) as 640 RGB565 pixels: a 320-wide line with
 * each pixel twice, or a hi-res line (layer 1 alone, 640 wide). It needs only the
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

/* ---- four pixels at a time: one byte per pixel in a 32-bit word, leftmost
 * pixel in the lowest address. Little-endian hosts only (all current ones). */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "vdp_render.c assumes a little-endian host"
#endif

static inline uint32_t ld32(const uint8_t *p) { uint32_t w; memcpy(&w, p, 4); return w; }
static inline void st32(uint8_t *p, uint32_t w) { memcpy(p, &w, 4); }

/* 0xFF in each byte of x that is nonzero, 0x00 in each that is zero */
static inline uint32_t nzmask(uint32_t x)
{
#if defined(__ARM_FEATURE_SIMD32) && __ARM_FEATURE_SIMD32
    uint32_t r;                             /* GE per byte from x - 1, then select */
    __asm__("usub8 %0, %1, %2\n\tsel %0, %3, %4"
            : "=&r"(r) : "r"(x), "r"(0x01010101u), "r"(0xFFFFFFFFu), "r"(0u) : "cc");
    return r;
#else
    uint32_t h = (x | ((x & 0x7F7F7F7Fu) + 0x7F7F7F7Fu)) & 0x80808080u;
    return (h - (h >> 7)) | h;
#endif
}

/* bytes of a where m is 0xFF, of b where m is 0x00 */
static inline uint32_t blend(uint32_t m, uint32_t a, uint32_t b) { return (a & m) | (b & ~m); }

/* A 4 bpp byte as two pixel bytes, in order (exp4) or mirrored (exp4f) */
static uint16_t exp4[256], exp4f[256];
/* Four 1 bpp pixels (a nibble, first pixel in its high bit) as a mask of four bytes, in order
 * (mask1) or mirrored (mask1f) */
static const uint32_t mask1[16] = {
    0x00000000u, 0xFF000000u, 0x00FF0000u, 0xFFFF0000u,
    0x0000FF00u, 0xFF00FF00u, 0x00FFFF00u, 0xFFFFFF00u,
    0x000000FFu, 0xFF0000FFu, 0x00FF00FFu, 0xFFFF00FFu,
    0x0000FFFFu, 0xFF00FFFFu, 0x00FFFFFFu, 0xFFFFFFFFu
};
static const uint32_t mask1f[16] = {
    0x00000000u, 0x000000FFu, 0x0000FF00u, 0x0000FFFFu,
    0x00FF0000u, 0x00FF00FFu, 0x00FFFF00u, 0x00FFFFFFu,
    0xFF000000u, 0xFF0000FFu, 0xFF00FF00u, 0xFF00FFFFu,
    0xFFFF0000u, 0xFFFF00FFu, 0xFFFFFF00u, 0xFFFFFFFFu
};
/* A 2 bpp nibble as two pixel bytes, in order (exp2) or mirrored (exp2f) */
static const uint16_t exp2[16] = { 0x0000, 0x0100, 0x0200, 0x0300, 0x0001, 0x0101, 0x0201, 0x0301, 0x0002, 0x0102, 0x0202, 0x0302, 0x0003, 0x0103, 0x0203, 0x0303 };
static const uint16_t exp2f[16] = { 0x0000, 0x0001, 0x0002, 0x0003, 0x0100, 0x0101, 0x0102, 0x0103, 0x0200, 0x0201, 0x0202, 0x0203, 0x0300, 0x0301, 0x0302, 0x0303 };

static void exp4_init(void)
{
    if (exp4[255]) return;
    for (int b = 0; b < 256; b++) {
        exp4[b] = (uint16_t)((b >> 4) | (b & 15) << 8);
        exp4f[b] = (uint16_t)((b & 15) | (b >> 4) << 8);
    }
}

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
    if (bpp >= 2) {                         /* four pixels at a time */
        uint32_t base4 = base * 0x01010101u;
        int words = n / 4, sb = bpp == 8 ? 4 : bpp == 4 ? 2 : 1;   /* source bytes per word */
        for (int i = 0; i < words; i++, out += 4) {
            const uint8_t *q = flip ? src + (words - 1 - i) * sb : src + i * sb;
            uint32_t p;
            if (bpp == 8) { p = ld32(q); if (flip) p = __builtin_bswap32(p); }
            else if (bpp == 2) p = flip ? exp2f[q[0] & 15] | (uint32_t)exp2f[q[0] >> 4] << 16
                                        : exp2[q[0] >> 4] | (uint32_t)exp2[q[0] & 15] << 16;
            else if (flip) p = exp4f[q[1]] | (uint32_t)exp4f[q[0]] << 16;
            else p = exp4[q[0]] | (uint32_t)exp4[q[1]] << 16;
            if (!p) continue;               /* the layer's own buffer is already zero */
            st32(out, bpp == 8 ? p : (p + base4) & nzmask(p));
        }
        return;
    }
    if (bpp == 1) {                         /* eight pixels of one colour: two masked words */
        uint32_t c4 = (uint8_t)(base + 1) * 0x01010101u;
        int bytes = n / 8;
        for (int i = 0; i < bytes; i++, out += 8) {
            unsigned b = flip ? src[bytes - 1 - i] : src[i];
            if (!b) continue;
            uint32_t m0 = flip ? mask1f[b & 15] : mask1[b >> 4], m1 = flip ? mask1f[b >> 4] : mask1[b & 15];
            st32(out, blend(m0, c4, ld32(out)));
            st32(out + 4, blend(m1, c4, ld32(out + 4)));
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

/* count whole tiles of a layer from map column cx, row ty of each
 * tile: constant bpp and tile width in each caller, so each is its own loop.
 * nowrap: no tile row can cross the end of VRAM, so none needs checking. */
static inline void full_tiles(const uint8_t *vram, uint32_t map_row, int cx, int mapw, uint32_t tiles,
                              int ty, int bpp, int tw, int count, bool nowrap, uint8_t *out)
{
    const uint32_t tile_bytes = (uint32_t)(tw * tw * bpp / 8), row_bytes = (uint32_t)(tw * bpp / 8);
    const uint32_t row0 = tiles + (uint32_t)ty * row_bytes, rowf = tiles + (uint32_t)(tw - 1 - ty) * row_bytes;
    for (int k = 0; k < count; k++, out += tw, cx = (cx + 1) & (mapw - 1)) {
        uint16_t cell;                      /* map_row is even, so one aligned 16-bit load */
        memcpy(&cell, vram + ((map_row + (uint32_t)cx * 2) & VMASK), 2);
        uint32_t row = ((cell & 0x0800) ? rowf : row0) + (cell & 0x3FFu) * tile_bytes;
        uint8_t base = bpp == 8 ? 0 : (uint8_t)((cell >> 12) << 4);
        if (bpp == 1) {                     /* colour 1-15 in the top nibble; 0 draws nothing */
            if (!(cell >> 12)) continue;
            base = (uint8_t)((cell >> 12) - 1);
        }
        bool flip = cell & 0x0400;
        if (!nowrap) {
            row &= VMASK;
            if (row + row_bytes > VRAM_SIZE) {      /* the row wraps the end of VRAM */
                draw_slow(vram, row, bpp, flip ? tw - 1 : 0, flip ? -1 : 1, tw, base, out);
                continue;
            }
        }
        if (flip)
            draw_bytes(vram + row, bpp, true, tw, base, out);
        else
            draw_bytes(vram + row, bpp, false, tw, base, out);
    }
}

/* Any part of one tile's row: len pixels from column tx, at out. */
static void tile_part(const vdp_layer *l, const uint8_t *vram, unsigned cell, uint32_t tiles, int bpp,
                      int tw, int ty, int tx, int len, uint8_t *out)
{
    uint32_t tile_bytes = (uint32_t)(tw * tw * bpp / 8), row_bytes = (uint32_t)(tw * bpp / 8);
    int ry = (cell & 0x0800) ? tw - 1 - ty : ty;
    uint32_t row = tiles + (cell & 0x3FF) * tile_bytes + (uint32_t)ry * row_bytes;
    int t = tx, dt = 1;
    if (cell & 0x0400) { t = tw - 1 - tx; dt = -1; }
    uint8_t hi = (uint8_t)(cell >> 12);
    (void)l;
    if (bpp == 8) draw_run(vram, row, 8, t, dt, len, tw, 0, out);
    else if (bpp == 1) {                    /* nibble = colour 1-15; colour 0 draws nothing */
        if (hi) draw_run(vram, row, 1, t, dt, len, tw, (uint8_t)(hi - 1), out);
    }
    else draw_run(vram, row, bpp, t, dt, len, tw, (uint8_t)(hi << 4), out);
}

/* w = 320, or 640 for a hi-res layer */
static void draw_layer(const vdp *v, int n, int y, uint8_t *line, int w)
{
    const vdp_layer *l = &v->layer[n];
    int bpp = 1 << ((l->config >> 1) & 3);

    if (l->config & 1) {                    /* bitmap, w wide */
        uint32_t base = (uint32_t)l->tile_base * 512 + (uint32_t)y * ((uint32_t)w * (uint32_t)bpp / 8);
        if (bpp == 8) draw_run(v->vram, base, 8, 0, 1, w, w, 0, line);
        else if (bpp == 1) { if (l->pal_ofs) draw_run(v->vram, base, 1, 0, 1, w, w, (uint8_t)(l->pal_ofs - 1), line); }
        else draw_run(v->vram, base, bpp, 0, 1, w, w, (uint8_t)(l->pal_ofs << 4), line);
        return;
    }

    int tw = (l->config & 8) ? 16 : 8;
    int tshift = (l->config & 8) ? 4 : 3;
    int mapw = 32 << ((l->config >> 4) & 3);
    int maph = 32 << ((l->config >> 6) & 3);
    uint32_t map = (uint32_t)l->map_base * 512;
    uint32_t tiles = (uint32_t)l->tile_base * 512;
    int py = (y + l->scroll_y) & ((maph << tshift) - 1);
    int ty = py & (tw - 1);
    uint32_t map_row = map + (uint32_t)((py >> tshift) * mapw) * 2;
    int px = (l->scroll_x & 0x0FFF) & ((mapw << tshift) - 1);
    int cx = px >> tshift, tx = px & (tw - 1);
    int x = 0;
#define CELL(c) ((unsigned)(v->vram[(map_row + (uint32_t)(c) * 2) & VMASK] | \
                            v->vram[(map_row + (uint32_t)(c) * 2 + 1) & VMASK] << 8))

    if (tx) {                               /* the part of the first tile that shows */
        tile_part(l, v->vram, CELL(cx), tiles, bpp, tw, ty, tx, tw - tx, line);
        x = tw - tx;
        cx = (cx + 1) & (mapw - 1);
    }
    int count = (w - x) >> tshift;   /* whole tiles */
    bool nowrap = tiles + 1024u * (uint32_t)(tw * tw * bpp / 8) <= VRAM_SIZE;
#define FULL(b, w) (nowrap ? full_tiles(v->vram, map_row, cx, mapw, tiles, ty, b, w, count, true, line + x) \
                           : full_tiles(v->vram, map_row, cx, mapw, tiles, ty, b, w, count, false, line + x))
    if (bpp == 8 && tw == 8)       FULL(8, 8);
    else if (bpp == 8)             FULL(8, 16);
    else if (bpp == 4 && tw == 8)  FULL(4, 8);
    else if (bpp == 4)             FULL(4, 16);
    else if (bpp == 2 && tw == 8)  FULL(2, 8);
    else if (bpp == 1 && tw == 8)  FULL(1, 8);  /* (16x16 at 1 and 2 bpp: tile by tile below) */
#undef FULL
    else
        for (int k = 0; k < count; k++)
            tile_part(l, v->vram, CELL((cx + k) & (mapw - 1)), tiles, bpp, tw, ty, 0, tw, line + x + k * tw);
    x += count * tw;
    cx = (cx + count) & (mapw - 1);
    if (x < w)                       /* the start of the last tile */
        tile_part(l, v->vram, CELL(cx), tiles, bpp, tw, ty, 0, w - x, line + x);
#undef CELL
}

/* Sprites are resolved into two arrays per line: col (colour index) and dm, one byte per pixel
 * holding the depth (1-3) in bits 0-1 and the sprite's collision mask in bits 4-7; dm is 0 where
 * no sprite has drawn. */

/* One sprite row onto the resolved line: pixels c0..c1-1 of the row src
 * (forward, or mirrored for flip), each opaque pixel claiming col/dm at
 * x = sx + c unless a lower-numbered sprite already has it, in which case it
 * records a collision. Returns nonzero if it drew anything. Constant bpp and
 * flip in each caller, so every combination is its own tight loop. */
static inline int sprite_row(const uint8_t *src, int bpp, bool flip, int w, int c0, int c1, int sx,
                             uint8_t base, uint8_t dmv, uint8_t *col, uint8_t *dm, uint8_t *coll)
{
    int drew = 0;
    uint8_t hit = 0;
    for (int c = c0; c < c1; c++) {
        int t = flip ? w - 1 - c : c;
        unsigned p = bpp == 8 ? src[t] : (src[t >> 1] >> ((t & 1) ? 0 : 4)) & 15;
        if (!p) continue;
        int x = sx + c;
        if (dm[x]) {                        /* lower index already drawn here */
            hit |= dm[x];
            continue;
        }
        col[x] = (uint8_t)(base + p);
        dm[x] = dmv;
        drew = 1;
    }
    *coll |= (uint8_t)((hit >> 4) & (dmv >> 4));
    return drew;
}

/* The same for a whole row fully on screen, four pixels at a time (w is 8 to
 * 64, so a multiple of four). */
static inline int sprite_row4(const uint8_t *src, int bpp, bool flip, int w, int sx, uint8_t base,
                              uint8_t dmv, uint8_t *col, uint8_t *dm, uint8_t *coll)
{
    uint32_t base4 = base * 0x01010101u, dm4 = dmv * 0x01010101u, hit = 0;
    int drew = 0, words = w / 4, sb = bpp == 8 ? 4 : 2;
    for (int i = 0; i < words; i++) {
        const uint8_t *q = flip ? src + (words - 1 - i) * sb : src + i * sb;
        uint32_t p;
        if (bpp == 8) { p = ld32(q); if (flip) p = __builtin_bswap32(p); }
        else if (flip) p = exp4f[q[1]] | (uint32_t)exp4f[q[0]] << 16;
        else p = exp4[q[0]] | (uint32_t)exp4[q[1]] << 16;
        if (!p) continue;
        int x = sx + i * 4;
        uint32_t o = nzmask(p), dw = ld32(dm + x);
        if (!dw) {                          /* nothing here yet: col under a 0 in dm is unused */
            st32(col + x, p + base4);
            st32(dm + x, dm4 & o);
            drew = 1;
            continue;
        }
        uint32_t taken = nzmask(dw);
        hit |= dw & o;                      /* hidden behind lower-numbered sprites */
        uint32_t m = o & ~taken;
        if (!m) continue;
        st32(col + x, blend(m, p + base4, ld32(col + x)));
        st32(dm + x, dw | (dm4 & m));
        drew = 1;
    }
    hit |= hit >> 16;
    hit |= hit >> 8;
    *coll |= (uint8_t)((hit >> 4) & (dmv >> 4) & 15);
    return drew;
}

/* Per-line sprite budget: 128 slots, a sprite 8/16/32/64 pixels wide taking 4/5/7/12 (about its
 * fixed cost plus its width, measured on the Pico 2), so 32 small sprites or 10 wide ones; 64 slots
 * on a hi-res line, whose layer takes twice the time */
static const uint8_t slot_cost[4] = { 4, 5, 7, 12 };

/* The sprites on this line, resolved to one colour and depth per pixel (the
 * lowest-numbered sprite wins, and a hidden opaque pixel records a
 * collision). Returns a bit mask of the depths present (bit d), 0 if none;
 * col/dm are valid between *x0 and *x1 only. */
static int resolve_sprites(vdp *v, int y, int budget, uint8_t *col, uint8_t *dm, int *x0, int *x1)
{
    int slots = 0, depths = 0;
    int lo = SCREEN_W, hi = 0;
    bool cleared = false;
    uint8_t coll = 0;
    const uint8_t *attr = &v->vram[VDP_SPRITE_ADDR];
    int in_use = (v->dc_ctrl >> 5) ? (v->dc_ctrl >> 5) * 16 : 128;   /* DC_CTRL bits 5-7 */

    for (int i = 0; i < in_use; i++, attr += 8) {
        /* reject from bytes 4-7 alone: Y, depth (byte 6 bits 2-3) and height (byte 7 bits 2-3) */
        uint32_t a1 = ld32(attr + 4);
        if (!(a1 & 0x000C0000u)) continue;
        int sy = (int32_t)(a1 << 22) >> 22;                 /* 10-bit signed */
        if ((unsigned)(y - sy) >= (8u << ((a1 >> 26) & 3))) continue;
        unsigned a6 = (a1 >> 16) & 0xFF, a7 = a1 >> 24;
        int d = (a6 >> 2) & 3, h = 8 << ((a7 >> 2) & 3);
        int w = 8 << (a7 & 3);
        if ((slots += slot_cost[a7 & 3]) > budget) break; /* per-line budget */
        uint32_t a0 = ld32(attr);                           /* bytes 0-3: graphics and X */
        int sx = (int32_t)(a0 << 6) >> 22;                  /* bits 16-25, 10-bit signed */
        if (sx >= SCREEN_W || sx + w <= 0) continue;

        if (!cleared) {                     /* the first visible sprite on this line */
            memset(dm, 0, SCREEN_W);
            cleared = true;
        }
        int row = y - sy;
        if (a6 & 2) row = h - 1 - row;
        int bpp = (a0 & 0x8000) ? 8 : 4;
        uint32_t gfx = (a0 & 0x0FFF) * 32;
        uint32_t rowaddr = (gfx + (uint32_t)(row * w * bpp / 8)) & VMASK;
        uint8_t base = bpp == 8 ? 0 : (uint8_t)(a7 & 0xF0);
        uint8_t dmv = (uint8_t)(d | (a6 & 0xF0));
        int c0 = sx < 0 ? -sx : 0, c1 = sx + w > SCREEN_W ? SCREEN_W - sx : w;
        bool flip = a6 & 1;
        int drew;
        if (c0 == 0 && c1 == w && rowaddr + (uint32_t)(w * bpp / 8) <= VRAM_SIZE) {
            const uint8_t *src = v->vram + rowaddr;     /* fully on screen */
            if (bpp == 8)
                drew = flip ? sprite_row4(src, 8, true, w, sx, base, dmv, col, dm, &coll)
                            : sprite_row4(src, 8, false, w, sx, base, dmv, col, dm, &coll);
            else
                drew = flip ? sprite_row4(src, 4, true, w, sx, base, dmv, col, dm, &coll)
                            : sprite_row4(src, 4, false, w, sx, base, dmv, col, dm, &coll);
        } else if (rowaddr + (uint32_t)(w * bpp / 8) <= VRAM_SIZE) {
            const uint8_t *src = v->vram + rowaddr;     /* clipped at a screen edge */
            if (bpp == 8)
                drew = flip ? sprite_row(src, 8, true, w, c0, c1, sx, base, dmv, col, dm, &coll)
                            : sprite_row(src, 8, false, w, c0, c1, sx, base, dmv, col, dm, &coll);
            else
                drew = flip ? sprite_row(src, 4, true, w, c0, c1, sx, base, dmv, col, dm, &coll)
                            : sprite_row(src, 4, false, w, c0, c1, sx, base, dmv, col, dm, &coll);
        } else {                            /* the row wraps the end of VRAM */
            uint8_t pix[64];
            memset(pix, 0, (size_t)w);
            draw_slow(v->vram, rowaddr, bpp, flip ? w - 1 : 0, flip ? -1 : 1, w, base, pix);
            drew = sprite_row(pix, 8, false, w, c0, c1, sx, 0, dmv, col, dm, &coll);
        }
        if (drew) depths |= 1 << d;
        if (sx + c0 < lo) lo = sx + c0;
        if (sx + c1 > hi) hi = sx + c1;
    }
    v->collisions |= coll;
    *x0 = lo; *x1 = hi;
    return depths;
}

/* The line as colour indices: each layer is drawn into its own zeroed buffer
 * (an opaque pixel is never index 0), then one pass picks, four pixels at a
 * time, the topmost of: sprites in front, layer 1, sprites between, layer 0,
 * sprites behind, backdrop. Constant layer and sprite switches in each caller. */
static inline uint32_t pal_entry(const uint8_t *pal, unsigned c);

static inline void combine(uint32_t *dst2, const uint8_t *pal, const uint8_t *l0,
                           const uint8_t *l1, const uint8_t *sc, const uint8_t *dm, uint8_t border,
                           bool e0, bool e1, bool spr)
{
    const uint32_t bd4 = border * 0x01010101u, d1 = 0x01010101u, d2 = 0x02020202u, d3 = 0x03030303u;
    for (int x = 0; x < SCREEN_W; x += 4) {
        uint32_t o = bd4, dd = spr ? ld32(dm + x) & d3 : 0, s = 0;
        if (dd) {
            s = ld32(sc + x);
            o = blend(~nzmask(dd ^ d1), s, o);
        }
        if (e0) { uint32_t a = ld32(l0 + x); o = blend(nzmask(a), a, o); }
        if (dd) o = blend(~nzmask(dd ^ d2), s, o);
        if (e1) { uint32_t a = ld32(l1 + x); o = blend(nzmask(a), a, o); }
        if (dd) o = blend(~nzmask(dd ^ d3), s, o);
        dst2[x] = pal_entry(pal, o & 0xFF) * 0x10001u;        /* each pixel twice */
        dst2[x + 1] = pal_entry(pal, (o >> 8) & 0xFF) * 0x10001u;
        dst2[x + 2] = pal_entry(pal, (o >> 16) & 0xFF) * 0x10001u;
        dst2[x + 3] = pal_entry(pal, o >> 24) * 0x10001u;
    }
}

#if defined(__GNUC__)
#define ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define ALWAYS_INLINE inline
#endif

/* combine with the layer and sprite switches made constant */
static ALWAYS_INLINE void combine_any(uint32_t *dst2, const uint8_t *pal, const uint8_t *l0,
                                      const uint8_t *l1, const uint8_t *sc, const uint8_t *dm, uint8_t border,
                                      bool e0, bool e1, bool spr)
{
    switch ((spr ? 4 : 0) | (e1 ? 2 : 0) | (e0 ? 1 : 0)) {
    case 0: combine(dst2, pal, l0, l1, sc, dm, border, false, false, false); break;
    case 1: combine(dst2, pal, l0, l1, sc, dm, border, true, false, false); break;
    case 2: combine(dst2, pal, l0, l1, sc, dm, border, false, true, false); break;
    case 3: combine(dst2, pal, l0, l1, sc, dm, border, true, true, false); break;
    case 4: combine(dst2, pal, l0, l1, sc, dm, border, false, false, true); break;
    case 5: combine(dst2, pal, l0, l1, sc, dm, border, true, false, true); break;
    case 6: combine(dst2, pal, l0, l1, sc, dm, border, false, true, true); break;
    default: combine(dst2, pal, l0, l1, sc, dm, border, true, true, true); break;
    }
}

/* Two 320-wide pixels (a 16-bit load) as four 640-wide ones */
static inline uint32_t dbl2(const uint8_t *p)
{
    uint16_t h;
    memcpy(&h, p, 2);
    uint32_t t = ((uint32_t)h | (uint32_t)h << 8) & 0x00FF00FFu;
    return t | t << 8;
}

/* combine for a hi-res line: layer 1, 640 wide, over the sprites (doubled) and the border; layer 0
 * isn't shown. Four 640-wide pixels at a time, each output word two different pixels (low half
 * first). Sprites behind layer 0 and between the layers both show behind layer 1. */
static ALWAYS_INLINE void combine_hi(uint32_t *dst2, const uint8_t *pal, const uint8_t *l1,
                                     const uint8_t *sc, const uint8_t *dm, uint8_t border, bool spr)
{
    const uint32_t bd4 = border * 0x01010101u, d3 = 0x03030303u;
    for (int hx = 0; hx < 2 * SCREEN_W; hx += 4) {
        int x = hx >> 1;
        uint32_t o = bd4, dd = spr ? dbl2(dm + x) & d3 : 0, s = 0;
        if (dd) {
            s = dbl2(sc + x);
            o = blend(nzmask(dd), s, o);
        }
        uint32_t a = ld32(l1 + hx);
        o = blend(nzmask(a), a, o);
        if (dd) o = blend(~nzmask(dd ^ d3), s, o);
        dst2[x] = pal_entry(pal, o & 0xFF) | pal_entry(pal, (o >> 8) & 0xFF) << 16;
        dst2[x + 1] = pal_entry(pal, (o >> 16) & 0xFF) | pal_entry(pal, o >> 24) << 16;
    }
}

/* The line as 640 RGB565 pixels, two a word. Hi-res (L1_SCROLL_X bit
 * 15): layer 1 is 640 wide and layer 0 isn't shown, so layer 1 takes both layers' buffers. */
static void compose(vdp *v, int y, uint32_t *dst2)
{
    uint32_t bl[2 * SCREEN_W / 4], bc[SCREEN_W / 4], bd[SCREEN_W / 4];
    uint8_t *sc = (uint8_t *)bc, *dm = (uint8_t *)bd;
    exp4_init();
    bool e0 = v->dc_ctrl & 2, e1 = v->dc_ctrl & 4, hires = e1 && (v->layer[1].scroll_x & 0x8000);
    int x0 = 0, x1 = 0;
    bool spr = (v->dc_ctrl & 8) && resolve_sprites(v, y, hires ? 64 : 128, sc, dm, &x0, &x1);
    const uint8_t *pal = &v->vram[VDP_PALETTE_ADDR];
    if (hires) {
        uint8_t *l1 = (uint8_t *)bl;
        memset(l1, 0, 2 * SCREEN_W);
        draw_layer(v, 1, y, l1, 2 * SCREEN_W);
        if (spr) combine_hi(dst2, pal, l1, sc, dm, v->border, true);
        else combine_hi(dst2, pal, l1, sc, dm, v->border, false);
    } else {
        uint8_t *l0 = (uint8_t *)bl, *l1 = l0 + SCREEN_W;
        if (e0) { memset(l0, 0, SCREEN_W); draw_layer(v, 0, y, l0, SCREEN_W); }
        if (e1) { memset(l1, 0, SCREEN_W); draw_layer(v, 1, y, l1, SCREEN_W); }
        combine_any(dst2, pal, l0, l1, sc, dm, v->border, e0, e1, spr);
    }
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

void vdp_compose_line_x2(vdp *v, int y, uint32_t *dst)
{
    if (!(v->dc_ctrl & 1)) {
        memset(dst, 0, SCREEN_W * sizeof *dst);
        return;
    }
    compose(v, y, dst);
}
