/* Blitter registers, queue and timing in the emulator; the operations are in
 * blit_ops.c.
 *
 * GO snapshots the registers into a job and computes its cost from the
 * documented model; the job's pixels are written when the CPU clock reaches
 * the completion cycle. One job can queue behind the running one. */
#include <string.h>
#include "machine.h"

void blit_reset(machine *m)
{
    memset(&m->blit, 0, sizeof m->blit);
}

/* DMA sources read CPU memory through the machine */
static uint8_t cpu_read(void *ctx, uint32_t addr24)
{
    return machine_cpu_read((machine *)ctx, addr24);
}

static uint32_t run_job(machine *m, const blit_job *j, bool draw)
{
    return blit_run_job(m->vdp.vram, j, draw, cpu_read, m);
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
