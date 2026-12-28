// The blitter on core 1. GO hands over a job with the CPU cycle it was written at; its cost comes
// from the same model as in the emulator (blit_ops.c), and it starts when the previous job ends.
// Core 1 runs the whole job just before drawing the first line that starts at or after its
// completion cycle, so no line ever shows it half done and every line shows exactly what the
// emulator shows. The queue is single-producer, single-consumer: the VDP demo fills it on core 1
// itself, the program on core 0 through bus.c.
//
// A TRI never reads VRAM, so working out its cost already finds every row's pixels: blit_cost
// keeps those spans for core 1, which then only fills them instead of walking the edges again.

#include "blit.h"

#include "hardware/structs/m33.h"
#include "hardware/sync.h"

#ifndef BLIT_QUEUE
#define BLIT_QUEUE 512                                 // jobs; a power of two
#endif
#ifndef BLIT_SPANS
#define BLIT_SPANS 4096                                // TRI rows handed to core 1; a power of two
#endif
#define QUEUE BLIT_QUEUE
#define SPANS BLIT_SPANS
#define SPAN_CAP (SPANS / 4)                           // a TRI with more rows draws the slow way
#define NO_SPANS UINT32_MAX

typedef struct {
    uint16_t y, xs, xe;
} span_t;

static uint8_t *vram;
static blit_job queue[QUEUE];
static uint32_t q_span0[QUEUE], q_nspan[QUEUE], q_cost[QUEUE];
static span_t spans[SPANS];
static uint32_t sp_head;                               // producer
static volatile uint32_t sp_tail;                      // core 1: spans before here are free
static uint32_t pend0, pendn = NO_SPANS, pend_cost;    // producer: what blit_cost found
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

static void keep_span(void *ctx, int y, int xs, int xe) {
    uint32_t *n = ctx;
    if (*n >= SPAN_CAP) {                              // too many: draw it from the job instead
        *n = SPAN_CAP + 1;
        return;
    }
    span_t *s = &spans[(pend0 + *n) & (SPANS - 1)];
    s->y = (uint16_t)y;
    s->xs = (uint16_t)xs;
    s->xe = (uint16_t)xe;
    (*n)++;
}

// The producer's side: the next job's modelled cost. For a TRI it may wait for room for its
// spans, which core 1 frees as it runs jobs; jobs ending at or before the CPU's published clock must
// not need this one, so the caller publishes first.
uint32_t blit_cost(const blit_job *j) {
    pendn = NO_SPANS;
    if (j->op != 5)                                    // TRI
        return pend_cost = blit_run_job(vram, j, false, NULL, NULL);
    while (sp_head - sp_tail > SPANS - SPAN_CAP)
        tight_loop_contents();
    uint32_t n = 0;
    pend0 = sp_head;
    pend_cost = blit_tri_spans(j, keep_span, &n);
    if (n <= SPAN_CAP) {
        pendn = n;
        sp_head += n;
    }
    return pend_cost;
}

bool blit_push(const blit_job *j) {
    if (q_head - q_tail >= QUEUE)
        return false;
    uint32_t i = q_head & (QUEUE - 1);
    queue[i] = *j;
    q_span0[i] = pend0;
    q_nspan[i] = pendn;
    q_cost[i] = pend_cost;
    pendn = NO_SPANS;
    __dmb();
    q_head++;
    return true;
}

bool blit_go(const blit_job *j, uint64_t cycle) {
    if (q_head - q_tail >= QUEUE)
        return false;
    blit_job d = *j;
    uint64_t start = cycle > last_end ? cycle : last_end;
    d.end = start + blit_run_job(vram, j, false, NULL, NULL);
    pendn = NO_SPANS;
    pend_cost = (uint32_t)(d.end - start);
    last_end = d.end;
    return blit_push(&d);
}

uint32_t blit_pending(void) {
    return q_head - q_tail;
}

bool blit_next_end(uint64_t *end) {
    if (q_tail == q_head)
        return false;
    __dmb();
    *end = queue[q_tail & (QUEUE - 1)].end;
    return true;
}

// Runs the oldest job. DMA from CPU memory reads 0 until the CPU is here.
void blit_run_next(void) {
    {
        uint32_t i = q_tail & (QUEUE - 1);
        blit_job *j = &queue[i];
        uint32_t t0 = m33_hw->dwt_cyccnt, cost, n = q_nspan[i];
        if (n != NO_SPANS) {                           // a TRI whose rows the producer found
            for (uint32_t k = 0; k < n; k++) {
                const span_t *s = &spans[(q_span0[i] + k) & (SPANS - 1)];
                blit_draw_span(vram, j, s->y, s->xs, s->xe);
            }
            cost = q_cost[i];
            __dmb();
            sp_tail = q_span0[i] + n;
        } else {
            cost = blit_run_job(vram, j, true, NULL, NULL);
        }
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

static void commit_until(uint64_t t) {                 // every job that finishes by cycle t
    uint64_t end;
    while (blit_next_end(&end) && end <= t)
        blit_run_next();
}

void blit_stats_frame(void) {
    if (++frames == 60) {
        blit_stats_t s = { jobs, modelled / 60, host / 60, burst, { 0 } };
        for (int i = 0; i < 6; i++) { s.op_host[i] = op_host[i] / 60; op_host[i] = 0; }
        stats = s;
        jobs = modelled = host = burst = frames = 0;
    }
}

void blit_frame(uint32_t f) {
    frame = f;
    blit_stats_frame();
    commit_until(line_cycle(f, 0));
}

void blit_line(int y) {
    commit_until(line_cycle(frame, y));
}

blit_stats_t blit_stats(void) {
    return stats;
}
