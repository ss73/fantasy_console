/* Blitter operations: COPY, FILL, KEY, DMA, LINE, TRI on 4 or 8 bpp bitmaps
 * in VRAM, as a function of VRAM and one job. It needs no machine, so the
 * Pico 2 firmware runs this file on its own on core 1; blitter.c keeps the
 * registers, the queue and the timing in the emulator.
 *
 * blit_run_job returns the job's modelled cost in CPU cycles and, with draw,
 * writes its pixels. Every operation has a straightforward pixel-at-a-time
 * form (the reference: it handles CPU-memory sources, rows that wrap the end
 * of VRAM and overlapping copies) and fast forms used when the result is
 * provably the same: whole rows with memset and memcpy, direct row loops,
 * and triangles filled as exact spans per row. */
#include <string.h>
#include "machine.h"

enum { OP_COPY, OP_FILL, OP_KEY, OP_DMA, OP_LINE, OP_TRI };
enum { FMT_8BPP = 1, FMT_FLIPX = 2, FMT_FLIPY = 4, FMT_PIXEL = 8 };

#define VMASK (VRAM_SIZE - 1)

/* ---- pixel access (the reference path) ------------------------------------ */
typedef struct surf {
    uint8_t *vram;
    blit_cpu_read_fn rd;
    void *ctx;
    uint32_t base;          /* VRAM address, or CPU address + bank << 16 */
    int32_t stride;
    int bpp;
    bool cpu;
} surf;

static uint32_t cpu_offset(uint32_t base, int32_t off)
{
    uint16_t a = (uint16_t)base;
    uint32_t bank = (base >> 16) & 0x7F;
    if (a >= 0xA000 && a < 0xC000) {       /* linear across RAM banks */
        int64_t lin = (int64_t)(a - 0xA000) + off + (int64_t)bank * 0x2000;
        if (lin < 0) lin = 0;
        return (uint32_t)(0xA000 + (lin & 0x1FFF)) | ((uint32_t)(lin >> 13) << 16);
    }
    return (uint16_t)(a + off);
}

static uint8_t surf_byte(const surf *s, int32_t off)
{
    if (s->cpu) return s->rd ? s->rd(s->ctx, cpu_offset(s->base, off)) : 0;
    return s->vram[(s->base + (uint32_t)off) & VMASK];
}

static uint8_t get_px(const surf *s, int x, int y)
{
    int32_t off = y * s->stride + (s->bpp == 8 ? x : x >> 1);
    uint8_t b = surf_byte(s, off);
    if (s->bpp == 8) return b;
    return (x & 1) ? (b & 0x0F) : (uint8_t)(b >> 4);    /* high nibble is the left pixel */
}

static void put_px(const surf *s, int x, int y, uint8_t c)
{
    uint8_t *vram = s->vram;
    uint32_t a = (s->base + (uint32_t)(y * s->stride + (s->bpp == 8 ? x : x >> 1))) & VMASK;
    if (s->bpp == 8) { vram[a] = c; return; }
    if (x & 1) vram[a] = (uint8_t)((vram[a] & 0xF0) | (c & 0x0F));
    else vram[a] = (uint8_t)((vram[a] & 0x0F) | (c << 4));
}

/* ---- fast row writes ------------------------------------------------------ */

static inline uint32_t ld32(const uint8_t *p) { uint32_t w; memcpy(&w, p, 4); return w; }
static inline void st32(uint8_t *p, uint32_t w) { memcpy(p, &w, 4); }

/* 0xFF in each byte of x that is nonzero, 0x00 in each that is zero */
static inline uint32_t nzmask8(uint32_t x)
{
#if defined(__ARM_FEATURE_SIMD32) && __ARM_FEATURE_SIMD32
    uint32_t r;
    __asm__("usub8 %0, %1, %2\n\tsel %0, %3, %4"
            : "=&r"(r) : "r"(x), "r"(0x01010101u), "r"(0xFFFFFFFFu), "r"(0u) : "cc");
    return r;
#else
    uint32_t h = (x | ((x & 0x7F7F7F7Fu) + 0x7F7F7F7Fu)) & 0x80808080u;
    return (h - (h >> 7)) | h;
#endif
}

/* 0xF in each nibble of x that is nonzero, 0x0 in each that is zero */
static inline uint32_t nzmask4(uint32_t x)
{
    uint32_t t = x | (x >> 1);
    t |= t >> 2;
    return (t & 0x11111111u) * 15u;
}

/* KEY at 4 bpp for whole bytes: n destination bytes from source bytes that are either aligned
 * with them (shift 0) or one pixel to the right (shift 4: each destination byte takes the low
 * nibble of one source byte and the high nibble of the next). */
static inline void key4_bytes(uint8_t *d, const uint8_t *s, int n, int shift, uint8_t key)
{
    uint32_t k = (key & 0x0F) * 0x11111111u;
    int i = 0;
    if (shift == 0) {
        for (; i + 4 <= n; i += 4) {
            uint32_t p = ld32(s + i), m = nzmask4(p ^ k);
            if (m) st32(d + i, (p & m) | (ld32(d + i) & ~m));
        }
    } else {
        for (; i + 4 <= n; i += 4) {        /* the bytes of src+i shifted left one nibble */
            uint8_t b[4];
            for (int q = 0; q < 4; q++) b[q] = (uint8_t)(s[i + q] << 4 | s[i + q + 1] >> 4);
            uint32_t p = ld32(b), m = nzmask4(p ^ k);
            if (m) st32(d + i, (p & m) | (ld32(d + i) & ~m));
        }
    }
    for (; i < n; i++) {
        uint32_t p = shift ? (uint8_t)(s[i] << 4 | s[i + 1] >> 4) : s[i];
        uint32_t m = nzmask4(p ^ k) & 0xFF;
        d[i] = (uint8_t)((p & m) | (d[i] & ~m));
    }
}

/* Fills pixels x0..x1-1 of the row starting at VRAM address row (unwrapped:
 * the caller checked the row's bytes don't cross the end of VRAM). */
static inline void fill_bytes(uint8_t *p, int n, uint8_t b)   /* short runs inline, long ones memset */
{
    if (n < 12) { while (n-- > 0) *p++ = b; }
    else memset(p, b, (size_t)n);
}

/* pixels x0..x1-1 of the row at p (unwrapped) */
static inline void fill_span(uint8_t *p, int bpp, int x0, int x1, uint8_t c)
{
    if (x1 <= x0) return;
    if (bpp == 8) { fill_bytes(p + x0, x1 - x0, c); return; }
    int x = x0;
    if (x & 1) { p[x >> 1] = (uint8_t)((p[x >> 1] & 0xF0) | (c & 0x0F)); x++; }
    int full = (x1 - x) >> 1;
    if (full > 0) { fill_bytes(p + (x >> 1), full, (uint8_t)((c << 4) | (c & 0x0F))); x += full * 2; }
    if (x < x1) p[x >> 1] = (uint8_t)((p[x >> 1] & 0x0F) | (c << 4));
}

static void fill_row(uint8_t *vram, uint32_t row, int bpp, int x0, int x1, uint8_t c)
{
    fill_span(vram + row, bpp, x0, x1, c);
}

/* the bytes pixels x0..x1-1 occupy, relative to a row's start */
static inline int32_t byte_of(int bpp, int x) { return bpp == 8 ? x : x >> 1; }

/* true if VRAM addresses lo..hi (unmasked, lo <= hi) stay inside one copy of VRAM */
static inline bool no_wrap(int64_t lo, int64_t hi) { return lo >= 0 && hi < VRAM_SIZE; }

/* 4 bpp pixels c0..c1-1 of a rectangle row, one at a time */
static inline void row4_px(uint8_t *d, const uint8_t *s, int op, bool flip, int w, int dx0, int sx0,
                           int c0, int c1, uint8_t key)
{
    for (int c = c0; c < c1; c++) {
        int sx = sx0 + (flip ? w - 1 - c : c), dx = dx0 + c;
        uint8_t b = s[sx >> 1];
        uint8_t px = (sx & 1) ? (b & 0x0F) : (uint8_t)(b >> 4);
        if (op == OP_KEY && px == (key & 0x0F)) continue;
        uint8_t *q = d + (dx >> 1);
        *q = (dx & 1) ? (uint8_t)((*q & 0xF0) | px) : (uint8_t)((*q & 0x0F) | (px << 4));
    }
}

/* One rectangle row from a VRAM source row: pixels c0..c1-1 of the destination, from source
 * pixels sx0 + (flip ? w-1-c : c). Constant bpp, op and flip in each caller. */
static inline void rect_row(uint8_t *d, const uint8_t *s, int bpp, int op, bool flip, int w, int dx0,
                            int sx0, int c0, int c1, uint8_t key)
{
    if (bpp == 8) {
        if (op == OP_COPY && !flip) { memcpy(d + dx0 + c0, s + sx0 + c0, (size_t)(c1 - c0)); return; }
        if (op == OP_KEY && !flip) {        /* four pixels at a time: keep those equal to the key */
            uint32_t k4 = key * 0x01010101u;
            uint8_t *q = d + dx0 + c0;
            const uint8_t *p = s + sx0 + c0;
            int n = c1 - c0, i = 0;
            for (; i + 4 <= n; i += 4) {
                uint32_t px = ld32(p + i), m = nzmask8(px ^ k4);
                if (m) st32(q + i, (px & m) | (ld32(q + i) & ~m));
            }
            for (; i < n; i++) if (p[i] != key) q[i] = p[i];
            return;
        }
        for (int c = c0; c < c1; c++) {
            uint8_t px = s[sx0 + (flip ? w - 1 - c : c)];
            if (op == OP_KEY && px == key) continue;
            d[dx0 + c] = px;
        }
        return;
    }
    if (!flip && c1 - c0 >= 8) {            /* 4 bpp, whole destination bytes in the middle */
        int c = c0;
        if ((dx0 + c) & 1) {                /* a leading odd pixel */
            row4_px(d, s, op, false, w, dx0, sx0, c, c + 1, key);
            c++;
        }
        int bytes = (c1 - c) >> 1, sx = sx0 + c, dx = dx0 + c;
        if (op == OP_COPY && !(sx & 1)) memcpy(d + (dx >> 1), s + (sx >> 1), (size_t)bytes);
        else if (op == OP_KEY) key4_bytes(d + (dx >> 1), s + (sx >> 1), bytes, (sx & 1) ? 4 : 0, key);
        else row4_px(d, s, op, false, w, dx0, sx0, c, c + bytes * 2, key);
        c += bytes * 2;
        if (c < c1) row4_px(d, s, op, false, w, dx0, sx0, c, c1, key);
        return;
    }
    row4_px(d, s, op, flip, w, dx0, sx0, c0, c1, key);
}

/* ---- operations ----------------------------------------------------------
 * Each returns the number of pixels it touched; with draw = false it only
 * counts, which is how GO computes the cost. */
static uint32_t do_rect(uint8_t *vram, const blit_job *j, bool draw, blit_cpu_read_fn rd, void *ctx,
                        uint32_t *rows_out, bool *phase_out)
{
    int bpp = (j->format & FMT_8BPP) ? 8 : 4;
    bool src_cpu = j->op == OP_DMA || (j->src & 0x800000);
    surf src = { vram, rd, ctx, j->src & (src_cpu ? 0x7FFFFF : 0x1FFFF), j->src_stride, bpp, src_cpu };
    surf dst = { vram, rd, ctx, j->dst & 0x1FFFF, j->dst_stride, bpp, false };
    int w = j->width, h = j->height;
    int dx0 = 0, dy0 = 0, sx0 = 0, sy0 = 0;
    int cx0 = 0, cy0 = 0, cx1 = w, cy1 = h;          /* clip in rectangle space */

    if (j->format & FMT_PIXEL) {
        dx0 = j->xy[0]; dy0 = j->xy[1]; sx0 = j->xy[2]; sy0 = j->xy[3];
        int clip_w = j->xy[4], clip_h = j->xy[5];
        if (cx0 < -dx0) cx0 = -dx0;
        if (cy0 < -dy0) cy0 = -dy0;
        if (cx1 > clip_w - dx0) cx1 = clip_w - dx0;
        if (cy1 > clip_h - dy0) cy1 = clip_h - dy0;
    }
    if (cx1 <= cx0 || cy1 <= cy0) { *rows_out = 0; *phase_out = false; return 0; }
    *rows_out = (uint32_t)(cy1 - cy0);
    *phase_out = bpp == 4 && j->op != OP_FILL && ((dx0 ^ sx0) & 1);
    uint32_t count = (uint32_t)(cx1 - cx0) * (uint32_t)(cy1 - cy0);  /* every pixel, keyed or not */
    if (!draw) return count;

    bool flipx = j->format & FMT_FLIPX, flipy = j->format & FMT_FLIPY;
    /* destination rows dy0+cy0 .. dy0+cy1-1, bytes of pixels dx0+cx0 .. dx0+cx1-1 */
    int64_t d_lo = (int64_t)dst.base + (int64_t)(dy0 + cy0) * dst.stride + byte_of(bpp, dx0 + cx0);
    int64_t d_hi = (int64_t)dst.base + (int64_t)(dy0 + cy1 - 1) * dst.stride + byte_of(bpp, dx0 + cx1 - 1);
    bool fast = no_wrap(d_lo, d_hi);
    if (fast && j->op != OP_FILL) {
        if (src_cpu) fast = false;
        else {                              /* the source rows and pixels the job reads */
            int r0 = flipy ? h - cy1 : cy0, r1 = flipy ? h - 1 - cy0 : cy1 - 1;
            int c0 = flipx ? w - cx1 : cx0, c1 = flipx ? w - 1 - cx0 : cx1 - 1;
            int64_t s_lo = (int64_t)src.base + (int64_t)(sy0 + r0) * src.stride + byte_of(bpp, sx0 + c0);
            int64_t s_hi = (int64_t)src.base + (int64_t)(sy0 + r1) * src.stride + byte_of(bpp, sx0 + c1);
            if (sy0 + r0 < 0 || sx0 + c0 < 0 || !no_wrap(s_lo, s_hi)) fast = false;
            else if (s_lo <= d_hi && d_lo <= s_hi) fast = false;   /* overlapping: pixel order matters */
        }
    }
    if (fast) {
        for (int r = cy0; r < cy1; r++) {
            uint8_t *d = vram + dst.base + (int64_t)(dy0 + r) * dst.stride;
            if (j->op == OP_FILL) {
                fill_row(vram, (uint32_t)(d - vram), bpp, dx0 + cx0, dx0 + cx1, j->colour);
                continue;
            }
            int sr = flipy ? h - 1 - r : r;
            const uint8_t *s = vram + src.base + (int64_t)(sy0 + sr) * src.stride;
            uint8_t key = j->key;
            int op = j->op == OP_KEY ? OP_KEY : OP_COPY;
            if (bpp == 8) {
                if (op == OP_KEY) { if (flipx) rect_row(d, s, 8, OP_KEY, true, w, dx0, sx0, cx0, cx1, key);
                                    else rect_row(d, s, 8, OP_KEY, false, w, dx0, sx0, cx0, cx1, key); }
                else { if (flipx) rect_row(d, s, 8, OP_COPY, true, w, dx0, sx0, cx0, cx1, key);
                       else rect_row(d, s, 8, OP_COPY, false, w, dx0, sx0, cx0, cx1, key); }
            } else {
                if (op == OP_KEY) { if (flipx) rect_row(d, s, 4, OP_KEY, true, w, dx0, sx0, cx0, cx1, key);
                                    else rect_row(d, s, 4, OP_KEY, false, w, dx0, sx0, cx0, cx1, key); }
                else { if (flipx) rect_row(d, s, 4, OP_COPY, true, w, dx0, sx0, cx0, cx1, key);
                       else rect_row(d, s, 4, OP_COPY, false, w, dx0, sx0, cx0, cx1, key); }
            }
        }
        return count;
    }

    for (int r = cy0; r < cy1; r++) {       /* the reference, pixel by pixel */
        int sr = flipy ? h - 1 - r : r;
        for (int c = cx0; c < cx1; c++) {
            uint8_t px;
            if (j->op == OP_FILL) {
                px = j->colour;
            } else {
                int sc = flipx ? w - 1 - c : c;
                px = get_px(&src, sx0 + sc, sy0 + sr);
                if (j->op == OP_KEY && px == (bpp == 8 ? j->key : (j->key & 0x0F))) continue;
            }
            put_px(&dst, dx0 + c, dy0 + r, px);
        }
    }
    return count;
}

/* Draws the line; the cost is per point of the whole line, clipped or not, so counting is left
 * to the caller */
static void do_line(uint8_t *vram, const blit_job *j)
{
    surf dst = { vram, NULL, NULL, j->dst & 0x1FFFF, j->dst_stride, (j->format & FMT_8BPP) ? 8 : 4, false };
    int x0 = j->xy[0], y0 = j->xy[1], x1 = j->xy[2], y1 = j->xy[3];
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    bool inside = x0 >= 0 && y0 >= 0 && x0 < j->width && y0 < j->height &&
                  x1 >= 0 && y1 >= 0 && x1 < j->width && y1 < j->height;
    if (inside) {                           /* every point is too: Bresenham stays in the box */
        uint32_t n = (uint32_t)(dx > -dy ? dx : -dy) + 1;
        int bpp = dst.bpp;
        int ylo = y0 < y1 ? y0 : y1, yhi = y0 < y1 ? y1 : y0, xlo = x0 < x1 ? x0 : x1, xhi = x0 < x1 ? x1 : x0;
        int64_t lo = (int64_t)dst.base + (int64_t)ylo * dst.stride + byte_of(bpp, xlo);
        int64_t hi = (int64_t)dst.base + (int64_t)yhi * dst.stride + byte_of(bpp, xhi);
        int64_t lo2 = (int64_t)dst.base + (int64_t)ylo * dst.stride + byte_of(bpp, xhi);
        int64_t hi2 = (int64_t)dst.base + (int64_t)yhi * dst.stride + byte_of(bpp, xlo);
        if (no_wrap(lo < lo2 ? lo : lo2, hi > hi2 ? hi : hi2)) {
            uint8_t *row = vram + dst.base + (int64_t)y0 * dst.stride;
            int32_t step = sy * (int32_t)dst.stride;
            uint8_t c = j->colour, hi_n = (uint8_t)(c << 4), lo_n = c & 0x0F;
            if (bpp == 8)                   /* n points, one step between each */
                for (uint32_t i = 0;; ) {
                    row[x0] = c;
                    if (++i == n) break;
                    int e2 = 2 * err;
                    if (e2 >= dy) { err += dy; x0 += sx; }
                    if (e2 <= dx) { err += dx; row += step; }
                }
            else
                for (uint32_t i = 0;; ) {
                    uint8_t *q = row + (x0 >> 1);
                    *q = (x0 & 1) ? (uint8_t)((*q & 0xF0) | lo_n) : (uint8_t)((*q & 0x0F) | hi_n);
                    if (++i == n) break;
                    int e2 = 2 * err;
                    if (e2 >= dy) { err += dy; x0 += sx; }
                    if (e2 <= dx) { err += dx; row += step; }
                }
            return;
        }
    }
    for (;;) {
        if (x0 >= 0 && y0 >= 0 && x0 < j->width && y0 < j->height) {
            put_px(&dst, x0, y0, j->colour);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Edge function with a top-left fill rule so shared edges are drawn once. */
static inline int64_t edge(int ax, int ay, int bx, int by, int px, int py)
{
    return (int64_t)(bx - ax) * (py - ay) - (int64_t)(by - ay) * (px - ax);
}

static inline bool top_left(int ax, int ay, int bx, int by)
{
    return (ay == by && bx < ax) || by < ay;
}

static inline int64_t floor_div(int64_t a, int64_t b)   /* b > 0 */
{
    if (a >= INT32_MIN && a <= INT32_MAX && b <= INT32_MAX) {   /* the usual case: the CPU's own divide */
        int32_t a32 = (int32_t)a, b32 = (int32_t)b, q = a32 / b32;
        return (a32 % b32 != 0 && a32 < 0) ? q - 1 : q;
    }
    int64_t q = a / b;                      /* coordinates far off screen: a library routine on the M33 */
    return (a % b != 0 && a < 0) ? q - 1 : q;
}

/* One edge of a triangle, followed down the rows. Where the edge value plus bias is >= 0 is
 * either all of a row (horizontal edges: k == 0), or the pixels from minx + lo on (k > 0), or up
 * to minx + hi (k < 0), with the bound floor(e / |k|) for the edge value e at x = minx. e grows by
 * the same step every row, so the bound is kept as a quotient and remainder: exact, with one
 * division per triangle instead of one per row. */
typedef struct espan {
    int kind;                   /* 0 horizontal, 1 lower bound (lo = -q), 2 upper bound (hi = q) */
    int64_t e, de;              /* horizontal: the edge value and its step per row */
    int64_t q, dq;              /* floor(e / K) and floor(de / K) */
    int64_t r, dr, K;           /* remainders in [0, K) */
} espan;

static void espan_init(espan *s, int ax, int ay, int bx, int by, int bias, int minx, int miny)
{
    int64_t e = edge(ax, ay, bx, by, minx, miny) + bias;
    int64_t k = -(int64_t)(by - ay);                     /* change per pixel in x */
    s->de = bx - ax;
    if (k == 0) { s->kind = 0; s->e = e; return; }
    s->kind = k > 0 ? 1 : 2;
    s->K = k > 0 ? k : -k;
    s->q = floor_div(e, s->K);  s->r = e - s->q * s->K;
    s->dq = floor_div(s->de, s->K); s->dr = s->de - s->dq * s->K;
}

static inline bool espan_apply(const espan *s, int64_t *lo, int64_t *hi)
{
    if (s->kind == 0) return s->e >= 0;
    if (s->kind == 1) { if (-s->q > *lo) *lo = -s->q; }
    else if (s->q < *hi) *hi = s->q;
    return true;
}

static inline void espan_next(espan *s)
{
    if (s->kind == 0) { s->e += s->de; return; }
    s->q += s->dq;
    s->r += s->dr;
    if (s->r >= s->K) { s->r -= s->K; s->q++; }
}

/* The same in 32 bits, for triangles with every coordinate in -8192..8191: then any edge value
 * in the bounding box is below 2 x 16383 x 16383 < 2^31. Each row's span is
 * max(0, -L0, -L1) .. min(w, H0, H1) from two lower and two upper bounds; a triangle has at most
 * two of each and at most one horizontal edge, and an unused bound never limits. */
typedef struct span32 { int32_t q, dq, r, dr, K; } span32;

static inline void span32_next(span32 *s)
{
    s->q += s->dq;
    s->r += s->dr;
    if (s->r >= s->K) { s->r -= s->K; s->q++; }
}

static void tri32_row_fill(uint8_t *vram, const surf *dst, int y, int xs, int xe, uint8_t colour)
{
    int64_t row = (int64_t)dst->base + (int64_t)y * dst->stride;
    if (no_wrap(row + byte_of(dst->bpp, xs), row + byte_of(dst->bpp, xe - 1)))
        fill_row(vram, (uint32_t)row, dst->bpp, xs, xe, colour);
    else
        for (int x = xs; x < xe; x++) put_px(dst, x, y, colour);
}

static inline int32_t floor_div32(int32_t a, int32_t b)   /* b > 0 */
{
    int32_t q = a / b;
    return (a % b != 0 && a < 0) ? q - 1 : q;
}

/* On a row strictly between two vertex rows exactly two edges cross it, one bounding each side, and
 * the third edge's line meets the row outside the span between them (lines of a triangle meet only
 * at its vertices), so its test holds for every pixel there: only the two need following. Vertex
 * rows, at most three, test all three edges directly. */
static uint32_t tri32(uint8_t *vram, const blit_job *j, bool draw, const surf *dst, const int *vx, const int *vy,
                      const int *bias, int minx, int maxx, int miny, int maxy, blit_span_fn emit, void *ectx)
{
    struct { int32_t e0, de, k, ylo, yhi; } E[3];
    for (int i = 0; i < 3; i++) {           /* edges a -> b: (1,2), (2,0), (0,1) */
        int a = (i + 1) % 3, b = (i + 2) % 3;
        E[i].e0 = (int32_t)edge(vx[a], vy[a], vx[b], vy[b], minx, miny) + bias[i];
        E[i].de = vx[b] - vx[a];
        E[i].k = -(vy[b] - vy[a]);
        E[i].ylo = vy[a] < vy[b] ? vy[a] : vy[b];
        E[i].yhi = vy[a] < vy[b] ? vy[b] : vy[a];
    }
    int32_t w = maxx - minx;
    int bpp = dst->bpp;
    uint8_t c = j->colour;
    /* when the whole bounding box sits inside VRAM without wrapping, rows are plain pointers */
    int64_t first = (int64_t)dst->base + (int64_t)miny * dst->stride + byte_of(bpp, minx);
    int64_t last = (int64_t)dst->base + (int64_t)maxy * dst->stride + byte_of(bpp, maxx);
    uint8_t *row = NULL;
    if (draw && no_wrap(first, last)) row = vram + dst->base + (int64_t)miny * dst->stride;
    int32_t stride = dst->stride;
    uint32_t count = 0;
    int y = miny;
    while (y <= maxy) {
        if (y == vy[0] || y == vy[1] || y == vy[2]) {
            int32_t lo = 0, hi = w;
            bool in = true;
            for (int i = 0; i < 3; i++) {
                int32_t e = E[i].e0 + (y - miny) * E[i].de;
                if (E[i].k == 0) { if (e < 0) in = false; }
                else if (E[i].k > 0) { int32_t t = -floor_div32(e, E[i].k); if (t > lo) lo = t; }
                else { int32_t t = floor_div32(e, -E[i].k); if (t < hi) hi = t; }
            }
            if (in && lo <= hi) {
                count += (uint32_t)(hi - lo + 1);
                if (row) fill_span(row, bpp, minx + lo, minx + hi + 1, c);
                else if (emit) emit(ectx, y, minx + lo, minx + hi + 1);
                else if (draw) tri32_row_fill(vram, dst, y, minx + lo, minx + hi + 1, c);
            }
            if (row) row += stride;
            y++;
            continue;
        }
        int yend = maxy + 1;                /* the run of rows up to the next vertex row */
        for (int v = 0; v < 3; v++)
            if (vy[v] > y && vy[v] < yend) yend = vy[v];
        span32 L = { 0, 0, 0, 0, 1 }, H = { 0, 0, 0, 0, 1 };
        for (int i = 0; i < 3; i++) {
            if (!(E[i].ylo < y && y < E[i].yhi)) continue;
            int32_t K = E[i].k > 0 ? E[i].k : -E[i].k;
            int32_t e = E[i].e0 + (y - miny) * E[i].de;
            span32 sp;
            sp.q = floor_div32(e, K);
            sp.r = e - sp.q * K;
            sp.dq = floor_div32(E[i].de, K);
            sp.dr = E[i].de - sp.dq * K;
            sp.K = K;
            if (E[i].k > 0) L = sp; else H = sp;
        }
        for (; y < yend; y++) {
            int32_t lo = -L.q, hi = H.q;
            if (lo < 0) lo = 0;
            if (hi > w) hi = w;
            span32_next(&L);
            span32_next(&H);
            if (lo <= hi) {
                count += (uint32_t)(hi - lo + 1);
                if (row) fill_span(row, bpp, minx + lo, minx + hi + 1, c);
                else if (emit) emit(ectx, y, minx + lo, minx + hi + 1);
                else if (draw) tri32_row_fill(vram, dst, y, minx + lo, minx + hi + 1, c);
            }
            if (row) row += stride;
        }
    }
    return count;
}

static uint32_t do_tri(uint8_t *vram, const blit_job *j, bool draw, uint32_t *rows, blit_span_fn emit,
                       void *ectx)
{
    surf dst = { vram, NULL, NULL, j->dst & 0x1FFFF, j->dst_stride, (j->format & FMT_8BPP) ? 8 : 4, false };
    int x0 = j->xy[0], y0 = j->xy[1], x1 = j->xy[2], y1 = j->xy[3], x2 = j->xy[4], y2 = j->xy[5];
    int64_t area = edge(x0, y0, x1, y1, x2, y2);
    if (area == 0) return 0;
    if (area < 0) { int t = x1; x1 = x2; x2 = t; t = y1; y1 = y2; y2 = t; }   /* make it counter-clockwise */

    int minx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    int maxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    int miny = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    int maxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > j->width - 1) maxx = j->width - 1;
    if (maxy > j->height - 1) maxy = j->height - 1;

    int b0 = top_left(x1, y1, x2, y2) ? 0 : -1;
    int b1 = top_left(x2, y2, x0, y0) ? 0 : -1;
    int b2 = top_left(x0, y0, x1, y1) ? 0 : -1;
    uint32_t count = 0;
    if (maxx < minx || maxy < miny) return 0;
    *rows = (uint32_t)(maxy - miny + 1);    /* the rows walked, each charged whether it has pixels or not */
    if (x0 >= -8192 && x0 < 8192 && y0 >= -8192 && y0 < 8192 && x1 >= -8192 && x1 < 8192 &&
        y1 >= -8192 && y1 < 8192 && x2 >= -8192 && x2 < 8192 && y2 >= -8192 && y2 < 8192) {
        int vx[3] = { x0, x1, x2 }, vy[3] = { y0, y1, y2 }, bias[3] = { b0, b1, b2 };
        return tri32(vram, j, draw, &dst, vx, vy, bias, minx, maxx, miny, maxy, emit, ectx);
    }
    espan e0, e1, e2;
    espan_init(&e0, x1, y1, x2, y2, b0, minx, miny);
    espan_init(&e1, x2, y2, x0, y0, b1, minx, miny);
    espan_init(&e2, x0, y0, x1, y1, b2, minx, miny);
    for (int y = miny; y <= maxy; y++) {    /* each row's pixels inside all three edges: one span */
        int64_t lo = 0, hi = maxx - minx;
        bool in0 = espan_apply(&e0, &lo, &hi), in1 = espan_apply(&e1, &lo, &hi);   /* all three narrow */
        bool in = espan_apply(&e2, &lo, &hi) && in0 && in1;
        espan_next(&e0); espan_next(&e1); espan_next(&e2);
        if (!in || lo > hi) continue;
        int xs = minx + (int)lo, xe = minx + (int)hi + 1;
        count += (uint32_t)(xe - xs);
        if (emit) emit(ectx, y, xs, xe);
        if (!draw) continue;
        int64_t row = (int64_t)dst.base + (int64_t)y * dst.stride;
        if (no_wrap(row + byte_of(dst.bpp, xs), row + byte_of(dst.bpp, xe - 1)))
            fill_row(vram, (uint32_t)row, dst.bpp, xs, xe, j->colour);
        else
            for (int x = xs; x < xe; x++) put_px(&dst, x, y, j->colour);
    }
    return count;
}

static uint16_t reg16(const uint8_t *reg, int r) { return (uint16_t)(reg[r] | (reg[r + 1] << 8)); }
static uint32_t reg24(const uint8_t *reg, int r) { return (uint32_t)(reg[r] | (reg[r + 1] << 8) | (reg[r + 2] << 16)); }

void blit_job_from_regs(const uint8_t reg[0x20], uint8_t ctrl, blit_job *j)
{
    j->src = reg24(reg, 0x00);
    j->dst = reg24(reg, 0x03);
    j->width = reg16(reg, 0x06);
    j->height = reg16(reg, 0x08);
    j->src_stride = reg16(reg, 0x0A);
    j->dst_stride = reg16(reg, 0x0C);
    j->colour = reg[0x0E];
    j->key = reg[0x0F];
    j->format = reg[0x10];
    j->op = reg[0x11];
    j->ctrl = ctrl;
    for (int i = 0; i < 6; i++) j->xy[i] = (int16_t)reg16(reg, 0x14 + i * 2);
    j->end = 0;
}

uint32_t blit_run_job(uint8_t *vram, const blit_job *j, bool draw, blit_cpu_read_fn rd, void *ctx)
{
    uint32_t rows = 0;
    bool phase = false;
    int bpp = (j->format & FMT_8BPP) ? 8 : 4;
    switch (j->op) {
    case OP_COPY: case OP_FILL: case OP_KEY: case OP_DMA: {
        uint32_t px = do_rect(vram, j, draw, rd, ctx, &rows, &phase);
        uint32_t bytes = (px * (uint32_t)bpp + 7) / 8;
        uint32_t extra = phase ? rows : 0;
        switch (j->op) {
        case OP_COPY: return 8 + bytes / 2 + extra;
        case OP_FILL: return 8 + bytes / 4;
        case OP_KEY:  return 8 + px + extra;
        default:      return 8 + bytes + extra;
        }
    }
    case OP_LINE: {                         /* 16 + 1 per point of the line, drawn or clipped */
        if (draw) do_line(vram, j);
        int dx = j->xy[2] - j->xy[0], dy = j->xy[3] - j->xy[1];
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        return 16 + (uint32_t)(dx > dy ? dx : dy) + 1;
    }
    case OP_TRI: {                          /* 32 + 1 per row of the clipped box + 1 per pixel */
        uint32_t rows = 0;
        uint32_t px = do_tri(vram, j, draw, &rows, NULL, NULL);
        return 32 + rows + px;
    }
    default:      return 8;
    }
}

uint32_t blit_tri_spans(const blit_job *j, blit_span_fn emit, void *ctx)
{
    uint32_t rows = 0;
    uint32_t px = do_tri(NULL, j, false, &rows, emit, ctx);
    return 32 + rows + px;
}

void blit_draw_span(uint8_t *vram, const blit_job *j, int y, int xs, int xe)
{
    surf dst = { vram, NULL, NULL, j->dst & 0x1FFFF, j->dst_stride, (j->format & FMT_8BPP) ? 8 : 4, false };
    tri32_row_fill(vram, &dst, y, xs, xe, j->colour);
}
