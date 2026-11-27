/* Blitter: COPY, FILL, KEY, DMA, LINE, TRI on 4 or 8 bpp VRAM bitmaps.
 *
 * GO snapshots the registers into a job and computes its cost from the
 * documented model; the job's pixels are written when the CPU clock reaches
 * the completion cycle. One job can queue behind the running one. */
#include <string.h>
#include "machine.h"

enum { OP_COPY, OP_FILL, OP_KEY, OP_DMA, OP_LINE, OP_TRI };
enum { FMT_8BPP = 1, FMT_FLIPX = 2, FMT_FLIPY = 4, FMT_PIXEL = 8 };

void blit_reset(machine *m)
{
    memset(&m->blit, 0, sizeof m->blit);
}

/* ---- pixel access --------------------------------------------------------- */
typedef struct surf {
    machine *m;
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
    if (s->cpu) return machine_cpu_read(s->m, cpu_offset(s->base, off));
    return s->m->vdp.vram[(s->base + (uint32_t)off) & (VRAM_SIZE - 1)];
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
    uint8_t *vram = s->m->vdp.vram;
    uint32_t a = (s->base + (uint32_t)(y * s->stride + (s->bpp == 8 ? x : x >> 1))) & (VRAM_SIZE - 1);
    if (s->bpp == 8) { vram[a] = c; return; }
    if (x & 1) vram[a] = (uint8_t)((vram[a] & 0xF0) | (c & 0x0F));
    else vram[a] = (uint8_t)((vram[a] & 0x0F) | (c << 4));
}

/* ---- operations ----------------------------------------------------------
 * Each returns the number of pixels it touched; with draw = false it only
 * counts, which is how GO computes the cost. */
static uint32_t do_rect(machine *m, const blit_job *j, bool draw, uint32_t *rows_out, bool *phase_out)
{
    int bpp = (j->format & FMT_8BPP) ? 8 : 4;
    bool src_cpu = j->op == OP_DMA || (j->src & 0x800000);
    surf src = { m, j->src & (src_cpu ? 0x7FFFFF : 0x1FFFF), j->src_stride, bpp, src_cpu };
    surf dst = { m, j->dst & 0x1FFFF, j->dst_stride, bpp, false };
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

    uint32_t count = 0;
    for (int r = cy0; r < cy1; r++) {
        int sr = (j->format & FMT_FLIPY) ? h - 1 - r : r;
        for (int c = cx0; c < cx1; c++) {
            count++;
            if (!draw) continue;
            uint8_t px;
            if (j->op == OP_FILL) {
                px = j->colour;
            } else {
                int sc = (j->format & FMT_FLIPX) ? w - 1 - c : c;
                px = get_px(&src, sx0 + sc, sy0 + sr);
                if (j->op == OP_KEY && px == (bpp == 8 ? j->key : (j->key & 0x0F))) continue;
            }
            put_px(&dst, dx0 + c, dy0 + r, px);
        }
    }
    return count;
}

static uint32_t do_line(machine *m, const blit_job *j, bool draw)
{
    surf dst = { m, j->dst & 0x1FFFF, j->dst_stride, (j->format & FMT_8BPP) ? 8 : 4, false };
    int x0 = j->xy[0], y0 = j->xy[1], x1 = j->xy[2], y1 = j->xy[3];
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    uint32_t count = 0;
    for (;;) {
        if (x0 >= 0 && y0 >= 0 && x0 < j->width && y0 < j->height) {
            count++;
            if (draw) put_px(&dst, x0, y0, j->colour);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
    return count;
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

static uint32_t do_tri(machine *m, const blit_job *j, bool draw)
{
    surf dst = { m, j->dst & 0x1FFFF, j->dst_stride, (j->format & FMT_8BPP) ? 8 : 4, false };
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
    for (int y = miny; y <= maxy; y++) {
        for (int x = minx; x <= maxx; x++) {
            if (edge(x1, y1, x2, y2, x, y) + b0 < 0) continue;
            if (edge(x2, y2, x0, y0, x, y) + b1 < 0) continue;
            if (edge(x0, y0, x1, y1, x, y) + b2 < 0) continue;
            count++;
            if (draw) put_px(&dst, x, y, j->colour);
        }
    }
    return count;
}

static uint32_t run_job(machine *m, const blit_job *j, bool draw)
{
    uint32_t rows = 0;
    bool phase = false;
    int bpp = (j->format & FMT_8BPP) ? 8 : 4;
    switch (j->op) {
    case OP_COPY: case OP_FILL: case OP_KEY: case OP_DMA: {
        uint32_t px = do_rect(m, j, draw, &rows, &phase);
        uint32_t bytes = (px * (uint32_t)bpp + 7) / 8;
        uint32_t extra = phase ? rows : 0;
        switch (j->op) {
        case OP_COPY: return 8 + bytes / 2 + extra;
        case OP_FILL: return 8 + bytes / 4;
        case OP_KEY:  return 8 + px + extra;
        default:      return 8 + bytes + extra;
        }
    }
    case OP_LINE: return 16 + do_line(m, j, draw);
    case OP_TRI:  return 32 + do_tri(m, j, draw);
    default:      return 8;
    }
}

/* ---- registers ------------------------------------------------------------ */
static uint16_t reg16(const blitter *b, int r) { return (uint16_t)(b->reg[r] | (b->reg[r + 1] << 8)); }
static uint32_t reg24(const blitter *b, int r) { return (uint32_t)(b->reg[r] | (b->reg[r + 1] << 8) | (b->reg[r + 2] << 16)); }

static void commit_first(machine *m)
{
    blitter *b = &m->blit;
    run_job(m, &b->job[0], true);
    if (b->job[0].ctrl & 2) machine_raise_irq(m, IRQ_BLIT);
    b->job[0] = b->job[1];
    b->count--;
}

void blit_update(machine *m)
{
    blitter *b = &m->blit;
    while (b->count > 0 && b->job[0].end <= m->now) commit_first(m);
}

void blit_flush(machine *m)
{
    blitter *b = &m->blit;
    if (!b->count) return;
    uint64_t end = b->job[b->count - 1].end;
    if (end > m->now + m->stall) m->stall = (uint32_t)(end - m->now);
    while (b->count) commit_first(m);
}

uint64_t blit_next_event(machine *m)
{
    return m->blit.count ? m->blit.job[0].end : UINT64_MAX;
}

static void go(machine *m, uint8_t ctrl)
{
    blitter *b = &m->blit;
    if (b->count == 2) {                    /* queue full: wait for the running job */
        uint64_t end = b->job[0].end;
        if (end > m->now + m->stall) m->stall = (uint32_t)(end - m->now);
        commit_first(m);
    }
    blit_job j;
    j.src = reg24(b, 0x00);
    j.dst = reg24(b, 0x03);
    j.width = reg16(b, 0x06);
    j.height = reg16(b, 0x08);
    j.src_stride = reg16(b, 0x0A);
    j.dst_stride = reg16(b, 0x0C);
    j.colour = b->reg[0x0E];
    j.key = b->reg[0x0F];
    j.format = b->reg[0x10];
    j.op = b->reg[0x11];
    j.ctrl = ctrl;
    for (int i = 0; i < 6; i++) j.xy[i] = (int16_t)reg16(b, 0x14 + i * 2);
    uint64_t start = b->count ? b->job[b->count - 1].end : m->now + m->stall;
    j.end = start + run_job(m, &j, false);
    m->prof[PROF_BLIT] += j.end - start;
    b->job[b->count++] = j;
}

uint8_t blit_read(machine *m, uint8_t r)
{
    blitter *b = &m->blit;
    if (r == 0x13) return (uint8_t)((b->count ? 0x80 : 0) | (b->count == 2 ? 0x40 : 0));
    if (r == 0x12) return 0;
    return b->reg[r & 0x1F];
}

void blit_write(machine *m, uint8_t r, uint8_t v)
{
    blitter *b = &m->blit;
    r &= 0x1F;
    if (r == 0x12) { if (v & 1) go(m, v); return; }
    if (r == 0x13) return;
    b->reg[r] = v;
}
