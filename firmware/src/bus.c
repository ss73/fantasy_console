// The I/O page between a program on core 0 and the chips on core 1, as the spec's raster timing
// rule has it. The program (C for now, standing in for the 65C02) keeps a CPU clock; every access
// costs 4 cycles. VDP register and VRAM port writes go to core 1 tagged with their cycle, and core
// 1 applies each one before drawing the first line that starts at or after it. The blitter's
// registers live on core 0: GO costs the job with the shared model, stalls the CPU when two jobs
// are already in flight, and hands the job to core 1, which runs it at its completion cycle. Core
// 1 merges writes and blits in cycle order, and waits for the program to pass a line's start
// before drawing it, so every line shows exactly the state at its CPU cycle (while waiting it does
// whatever the program has already passed). The program may run at most 30 lines ahead of the line
// core 1 draws. APU writes go to the mixer the same way, tagged with their cycle: it applies each
// before the first sample at or after it, and mixes a sample only once the program has passed it.
//
// Not yet: CPU reads of VDP and APU state other than SCANLINE (they need core 1's answer), DMA
// blits from CPU memory, the APU's interrupt and the other chips.

#include "bus.h"

#include <string.h>

#include "audio.h"
#include "blit.h"
#include "dvi.h"
#include "hardware/structs/m33.h"
#include "hardware/sync.h"
#include "pico.h"

extern const uint8_t console_palette[], console_font[];

vdp console_vdp;

#define EVENTS 1024                                    // pending register writes; a power of two
#define AHEAD (30 * 2 * CYCLES_PER_DVI_LINE)          // how far the program may run past core 1

typedef struct {
    uint64_t cycle;
    uint8_t reg, val;
} event_t;

static event_t events[EVENTS];
static volatile uint32_t ev_head, ev_tail;             // head written by core 0, tail by core 1

#define APU_EVENTS 4096                                // pending APU writes; a power of two

typedef struct {
    uint32_t cycle;                                    // the low 32 bits (9 minutes) are enough
    uint8_t reg, val;
} apu_event_t;

static apu_event_t apu_events[APU_EVENTS];
static volatile uint32_t apu_head, apu_tail;
static volatile uint64_t cpu_pos = UINT64_MAX;         // core 0: every write up to here is queued
static volatile uint64_t core1_pos;                    // core 1: the start of the line it draws next

// core 0's side
static uint64_t cpu_now, frame_start, wake;
static uint64_t published;                             // what cpu_pos last said
static uint64_t next_publish;                          // the next DVI line boundary to publish at
static uint64_t gate_limit;                            // core 1's position + AHEAD, as last read
static uint32_t idle;                                  // core 0 cycles spent waiting for core 1

// The write path runs from the XIP cache pinned as SRAM, off the main SRAM core 1 and DMA keep busy
#define BUS_FAST __in_xip_ram("bus_text")
static uint32_t wake_frame;
static uint8_t blit_reg[0x20];
static uint64_t in_flight[2];                          // ends of the jobs the CPU sees running
static int n_in_flight;
static uint64_t blit_cycles;

// core 1's side
static uint32_t frame;
static volatile uint32_t waits;

// 64-bit positions shared between the cores: written low word first, and read until the high word
// is stable. Both only grow, so a torn read can only come out low, which just makes the reader wait
// a little longer.
static inline uint64_t rd64(volatile uint64_t *p) {
    volatile uint32_t *w = (volatile uint32_t *)p;
    uint32_t h, l;
    do {
        h = w[1];
        l = w[0];
    } while (h != w[1]);
    return (uint64_t)h << 32 | l;
}

static inline void wr64(volatile uint64_t *p, uint64_t v) {
    volatile uint32_t *w = (volatile uint32_t *)p;
    __dmb();
    w[0] = (uint32_t)v;
    w[1] = (uint32_t)(v >> 32);
    __dmb();
}

static uint64_t line_cycle(uint32_t f, int y) {        // the CPU cycle line y of frame f starts
    return (uint64_t)f * CYCLES_PER_FRAME + (uint64_t)y * 2 * CYCLES_PER_DVI_LINE;
}

static uint64_t vblank_cycle(uint32_t f) {             // vertical blank before frame f
    return line_cycle(f, 0) - (DVI_LINES - VBLANK_DVI_LINE) * CYCLES_PER_DVI_LINE;
}

void bus_init(void) {
    memset(&console_vdp, 0, sizeof console_vdp);
    vdp_regs_reset(&console_vdp);
    memcpy(&console_vdp.vram[VDP_PALETTE_ADDR], console_palette, 512);
    memcpy(&console_vdp.vram[0x1F000], console_font, 1024);
    console_vdp.vram[0x1F800] = console_vdp.vram[0x1F801] = 0xFF;   // an empty display list
    blit_init(console_vdp.vram);
}

// ---- core 0: the program's side

static void BUS_FAST publish(uint64_t t) {                      // every write before t is queued
    if (t > published) {
        published = t;
        wr64(&cpu_pos, t);
    }
}

// Stays within AHEAD of core 1. Before waiting, tells core 1 how far it may go: it may be waiting
// for the program itself, which has queued everything before this access.
static void BUS_FAST gate(void) {
    if (cpu_now <= gate_limit)                         // core 1 only moves on: still allowed
        return;
    gate_limit = rd64(&core1_pos) + AHEAD;
    if (cpu_now <= gate_limit)
        return;
    publish(cpu_now - 1);
    uint32_t t0 = m33_hw->dwt_cyccnt;
    while (cpu_now > (gate_limit = rd64(&core1_pos) + AHEAD))
        tight_loop_contents();
    idle += m33_hw->dwt_cyccnt - t0;
}

static void BUS_FAST wait_room(volatile uint32_t *head, volatile uint32_t *tail, uint32_t size) {
    if (*head - *tail < size)
        return;
    publish(cpu_now - 1);                              // core 1 drains only what it knows is complete
    uint32_t t0 = m33_hw->dwt_cyccnt;
    while (*head - *tail >= size)
        tight_loop_contents();
    idle += m33_hw->dwt_cyccnt - t0;
}

// Core 1 needs the program's clock only as it passes line starts, which fall on DVI line boundaries,
// so a write publishes it only when it has crossed one since the last time
static void BUS_FAST publish_lazily(void) {
    if (cpu_now >= next_publish) {
        publish(cpu_now);
        next_publish = (cpu_now / CYCLES_PER_DVI_LINE + 1) * CYCLES_PER_DVI_LINE;
    }
}

static void retire(void) {                             // jobs finished by now leave the queue
    while (n_in_flight && in_flight[0] <= cpu_now) {
        in_flight[0] = in_flight[1];
        n_in_flight--;
    }
}

static void stall_until(uint64_t t) {
    if (t > cpu_now)
        cpu_now = t;
    retire();
}

static void go(uint8_t ctrl) {
    retire();
    if (n_in_flight == 2)                              // queue full: wait for the running job
        stall_until(in_flight[0]);
    publish(cpu_now);                                  // so core 1 can free what blit_cost waits for
    blit_job j;
    blit_job_from_regs(blit_reg, ctrl, &j);
    uint64_t start = n_in_flight ? in_flight[n_in_flight - 1] : cpu_now;
    uint32_t cost = blit_cost(&j);
    j.end = start + cost;
    blit_cycles += cost;
    in_flight[n_in_flight++] = j.end;
    gate();
    while (!blit_push(&j))
        tight_loop_contents();
}

uint64_t bus_now(void) {
    return cpu_now;
}

void BUS_FAST bus_write(uint8_t reg, uint8_t val) {
    cpu_now += 4;
    if (reg >= 0x40 && reg < 0x60) {                   // blitter: its registers stay on core 0
        uint8_t r = reg - 0x40;
        if (r != 0x12) {
            if (r != 0x13)
                blit_reg[r] = val;
            return;                                    // nothing for core 1: no need to publish
        }
        if (val & 1)
            go(val);
    } else if (reg >= 0x60 && reg < 0x80) {            // APU: to the mixer at this cycle
        gate();
        wait_room(&apu_head, &apu_tail, APU_EVENTS);
        apu_event_t *e = &apu_events[apu_head & (APU_EVENTS - 1)];
        e->cycle = (uint32_t)cpu_now;
        e->reg = reg - 0x60;
        e->val = val;
        __dmb();
        apu_head++;
    } else if (reg >= 0x20 && reg < 0x40) {            // VDP: to core 1 at this cycle
        uint8_t r = reg - 0x20;
        if ((r == 0x3 || r == 0x7) && n_in_flight)      // the data port waits for the blitter
            stall_until(in_flight[n_in_flight - 1]);
        gate();
        wait_room(&ev_head, &ev_tail, EVENTS);
        event_t *e = &events[ev_head & (EVENTS - 1)];
        e->cycle = cpu_now;
        e->reg = r;
        e->val = val;
        __dmb();
        ev_head++;
    }
    publish_lazily();
}

uint8_t bus_read(uint8_t reg) {
    cpu_now += 4;
    if (reg == 0x53) {                                 // blitter status: busy, queue full
        retire();
        return (uint8_t)((n_in_flight ? 0x80 : 0) | (n_in_flight == 2 ? 0x40 : 0));
    }
    if (reg == 0x2C || reg == 0x2D) {                  // SCANLINE, from the CPU's own clock
        int dl = (int)((cpu_now % CYCLES_PER_FRAME) / CYCLES_PER_DVI_LINE);
        return reg == 0x2C ? (uint8_t)(dl >> 1)
                           : (uint8_t)(((dl >> 1) >> 8) | (dl >= VBLANK_DVI_LINE ? 0x80 : 0));
    }
    return 0;
}

uint32_t bus_start(void) {
    wake_frame = dvi_frame_count() + 2;                // a vertical blank core 1 hasn't reached
    cpu_now = frame_start = vblank_cycle(wake_frame);
    published = next_publish = gate_limit = 0;
    publish(cpu_now);
    return wake_frame;
}

static uint32_t next_vblank_frame(void) {
    uint32_t f = (uint32_t)(cpu_now / CYCLES_PER_FRAME) + 1;
    if (vblank_cycle(f) <= cpu_now)
        f++;
    return f;
}

uint64_t bus_next_vblank(void) {
    return vblank_cycle(next_vblank_frame());
}

void bus_vsync_begin(void) {
    wake_frame = next_vblank_frame();
    wake = vblank_cycle(wake_frame);
    publish(wake);                                     // nothing until then: core 1 may go on
}

void bus_wait_until(uint64_t t) {
    if (t <= cpu_now)
        return;
    cpu_now = t;
    publish(t);                                        // nothing written before then
    gate();
}

uint32_t bus_vsync_end(void) {
    uint32_t t0 = m33_hw->dwt_cyccnt;
    while (wake > rd64(&core1_pos) + AHEAD)
        tight_loop_contents();
    idle += m33_hw->dwt_cyccnt - t0;
    cpu_now = frame_start = wake;
    retire();
    return wake_frame;
}

uint32_t bus_idle_cycles(void) {
    return idle;
}

uint64_t bus_blit_cycles(void) {
    return blit_cycles;
}

uint32_t bus_frame_cycles(void) {
    return (uint32_t)(cpu_now - frame_start);
}

// ---- core 1: the chips' side

static void dlist_io(void *ctx, uint8_t reg, uint8_t val) {
    (void)ctx;
    if (reg >= 0x20 && reg < 0x40)                     // the display list reaching the VDP itself
        vdp_reg_write(&console_vdp, reg - 0x20, val);
}

// Applies writes and runs blits in cycle order up to cycle b. Only safe up to where the program
// has published: everything it wrote before then is already queued.
static void apply_upto(uint64_t b) {
    for (;;) {
        uint64_t ec = UINT64_MAX, be = UINT64_MAX;
        if (ev_tail != ev_head) {
            __dmb();
            ec = events[ev_tail & (EVENTS - 1)].cycle;
        }
        blit_next_end(&be);
        if (ec <= b && ec <= be) {                     // a write first when both are due together
            event_t *e = &events[ev_tail & (EVENTS - 1)];
            vdp_reg_write(&console_vdp, e->reg, e->val);
            __dmb();
            ev_tail++;
        } else if (be <= b) {
            blit_run_next();
        } else {
            break;
        }
    }
}

static void apply_until(uint64_t t) {
    wr64(&core1_pos, t);
    uint64_t p = rd64(&cpu_pos);
    if (p < t) {                                       // wait for the program to pass this line,
        waits++;                                       // doing what it has already passed meanwhile,
        do {                                           // which may be what it waits for (a full queue)
            apply_upto(p);
            audio_fill();
            p = rd64(&cpu_pos);
        } while (p < t);
    }
    apply_upto(t);
}

void bus_frame(uint32_t f) {
    frame = f;
    blit_stats_frame();
    apply_until(line_cycle(f, 0));
    vdp_dlist_begin(&console_vdp);
    console_vdp.collisions = 0;
}

void bus_line(int y) {
    apply_until(line_cycle(frame, y));
    if (console_vdp.dc_ctrl & 0x10)
        vdp_dlist_line(&console_vdp, y, dlist_io, NULL);
}

bool bus_apu_ready(uint64_t cycle) {
    return rd64(&cpu_pos) >= cycle;
}

bool bus_apu_next(uint64_t cycle, uint8_t *reg, uint8_t *val) {
    if (apu_tail == apu_head)
        return false;
    __dmb();
    const apu_event_t *e = &apu_events[apu_tail & (APU_EVENTS - 1)];
    if ((int32_t)(e->cycle - (uint32_t)cycle) > 0)
        return false;
    *reg = e->reg;
    *val = e->val;
    __dmb();
    apu_tail++;
    return true;
}

uint64_t bus_vblank_cycle(uint32_t frame) {
    return vblank_cycle(frame);
}

uint32_t bus_core1_waits(void) {
    return waits;
}
