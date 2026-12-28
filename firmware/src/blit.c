// The blitter on core 1. GO hands over a job with the CPU cycle it was written at; its cost comes
// from the same model as in the emulator (blit_ops.c), and it starts when the previous job ends.
// Core 1 runs the whole job just before drawing the first line that starts at or after its
// completion cycle, so no line ever shows it half done and every line shows exactly what the
// emulator shows. Until the 65C02 runs here the VDP demo writes the jobs, on core 1 itself; the
// queue is single-producer, single-consumer so core 0 can take the producer's side later.

#include "blit.h"

#include "hardware/structs/m33.h"
#include "hardware/sync.h"

#define QUEUE 64                                       // jobs; a power of two

static uint8_t *vram;
static blit_job queue[QUEUE];
static volatile uint32_t q_head, q_tail;               // head written by the producer, tail by core 1
static uint64_t last_end;                              // producer: when the last job finishes
static uint32_t frame;                                 // core 1: the frame being drawn

static uint32_t jobs, modelled, host, burst, frames;   // core 1's running totals for one second
static uint32_t op_host[6];
static volatile blit_stats_t stats;

void blit_init(uint8_t *v) {
    vram = v;
}

static uint64_t line_cycle(uint32_t f, int y) {        // the CPU cycle line y of frame f starts
    return (uint64_t)f * CYCLES_PER_FRAME + (uint64_t)y * 2 * CYCLES_PER_DVI_LINE;
}

uint64_t blit_vblank_cycle(uint32_t f) {
    uint64_t t = line_cycle(f, 0), vblank = (DVI_LINES - VBLANK_DVI_LINE) * CYCLES_PER_DVI_LINE;
    return t > vblank ? t - vblank : 0;
}

bool blit_go(const blit_job *j, uint64_t cycle) {
    if (q_head - q_tail >= QUEUE)
        return false;
    blit_job *d = &queue[q_head & (QUEUE - 1)];
    *d = *j;
    uint64_t start = cycle > last_end ? cycle : last_end;
    d->end = start + blit_run_job(vram, j, false, NULL, NULL);
    last_end = d->end;
    __dmb();
    q_head++;
    return true;
}

// Runs every job that finishes by cycle t. DMA from CPU memory reads 0 until the CPU is here.
static void commit_until(uint64_t t) {
    while (q_tail != q_head) {
        blit_job *j = &queue[q_tail & (QUEUE - 1)];
        if (j->end > t)
            break;
        uint32_t t0 = m33_hw->dwt_cyccnt;
        uint32_t cost = blit_run_job(vram, j, true, NULL, NULL);
        uint32_t c = m33_hw->dwt_cyccnt - t0;
        jobs++;
        modelled += cost;
        host += c;
        op_host[j->op < 6 ? j->op : 0] += c;
        if (c > burst)
            burst = c;
        __dmb();
        q_tail++;
    }
}

void blit_frame(uint32_t f) {
    frame = f;
    if (++frames == 60) {
        blit_stats_t s = { jobs, modelled / 60, host / 60, burst, { 0 } };
        for (int i = 0; i < 6; i++) { s.op_host[i] = op_host[i] / 60; op_host[i] = 0; }
        stats = s;
        jobs = modelled = host = burst = frames = 0;
    }
    commit_until(line_cycle(f, 0));
}

void blit_line(int y) {
    commit_until(line_cycle(frame, y));
}

blit_stats_t blit_stats(void) {
    return stats;
}
