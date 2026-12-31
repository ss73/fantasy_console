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
// The 65C02 console (console.c) uses the same queues with its own clock: each access carries the
// start of the instruction making it, and core 1 applies it before drawing line L only if that is
// before L's start, which is when the emulator draws a line. Its blitter jobs come to core 1 when
// they complete on the CPU's clock, as markers in the same stream as the register writes, so they
// land in the emulator's order too. VRAM reads see the CPU's own pending writes: data port writes
// carry their address, and a read looks through the queue before VRAM.
//
// APU writes carry the sample they must precede, counted from the program's audio origin: sample k
// is CPU cycle origin + k x 2540 / 7 (22,050 a second), the mapping the emulator uses as well.
//
// Not yet: DMA blits from CPU memory (they read 0), and the display list writing to chips other
// than the VDP.

#include "bus.h"

#include <string.h>

#include "audio.h"
#include "blit.h"
#include "dvi.h"
#include "fast.h"
#include "hardware/structs/m33.h"
#include "hardware/sync.h"
#include "pico.h"

extern const uint8_t console_palette[], console_font[];

vdp console_vdp;

#ifndef EVENTS
#define EVENTS 1024                                    // pending register writes; a power of two
#endif
#define AHEAD (30 * 2 * CYCLES_PER_DVI_LINE)          // how far the program may run past core 1
#define FREE_AHEAD (150 * CYCLES_PER_DVI_LINE)         // ...in Lua mode (stamps ahead: luacart.c's raster)

#define EV_BLIT 0xFF                                   // a blitter job completes here (console.c)
#define EV_VDP_RESET 0xFE                              // the VDP's registers reset (console.c)
#define EV_READ 0x80                                   // | reg: a data port read, which steps its address

typedef struct {
    uint64_t cycle;
    uint32_t addr;                                     // data port writes: the VRAM address written
    uint8_t reg, val;
} event_t;

static event_t events[EVENTS];
static volatile uint32_t ev_head, ev_tail;             // head written by core 0, tail by core 1

#ifndef APU_EVENTS
#define APU_EVENTS 4096                                // pending APU writes; a power of two
#endif

typedef struct {
    uint32_t sample;                                   // applied before this sample (it wraps)
    uint8_t reg, val;
} apu_event_t;

static apu_event_t apu_events[APU_EVENTS];
static volatile uint32_t apu_head, apu_tail;

// PCM_DATA writes come in bursts (a driver refills half a 2 KB FIFO at once), so the ones that reach
// the same sample travel as one event (val: their number less one), their bytes in this ring
#define PCM_RING 4096                                  // a power of two
#define APU_PCM_DATA 0x0A
static uint8_t pcm_ring[PCM_RING];
static uint32_t pcm_head;                              // core 0
static volatile uint32_t pcm_tail;                     // core 1
static bool run_open;                                  // core 0: a run of PCM_DATA writes not yet queued
static uint32_t run_sample, run_count;
static uint32_t run_left;                              // core 1: bytes left in the run it is applying
static volatile uint64_t cpu_pos = UINT64_MAX;         // core 0: every write up to here is queued
static volatile uint64_t core1_pos;                    // core 1: the start of the line it draws next
static volatile bool free_run;                         // core 1 doesn't wait for the program (Lua)
static uint64_t audio_origin;                          // the CPU cycle of sample 0

// core 0's side
static uint64_t cpu_now, frame_start, wake;
static uint64_t published;                             // what cpu_pos last said
static uint64_t next_publish;                          // the next DVI line boundary to publish at
static uint64_t gate_limit;                            // core 1's position + AHEAD, as last read
static uint32_t idle;                                  // core 0 cycles spent waiting for core 1

// The write path runs from the XIP cache pinned as SRAM, off the main SRAM core 1 and DMA keep busy
#define BUS_FAST XIP_FAST("bus_text")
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

static void flush_run(void);

static void BUS_FAST publish(uint64_t t) {                      // every write before t is queued
    if (run_open)
        flush_run();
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
    uint64_t ahead = free_run ? FREE_AHEAD : AHEAD;
    gate_limit = rd64(&core1_pos) + ahead;
    if (cpu_now <= gate_limit)
        return;
    publish(cpu_now - 1);
    uint32_t t0 = m33_hw->dwt_cyccnt;
    while (cpu_now > (gate_limit = rd64(&core1_pos) + ahead))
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

static void BUS_FAST push_event(uint8_t r, uint8_t val, uint32_t addr) {
    gate();
    wait_room(&ev_head, &ev_tail, EVENTS);
    event_t *e = &events[ev_head & (EVENTS - 1)];
    e->cycle = cpu_now;
    e->addr = addr;
    e->reg = r;
    e->val = val;
    __dmb();
    ev_head++;
}

static uint32_t sample_at(uint64_t t) {                // the first sample a write at cycle t reaches
    return t > audio_origin ? (uint32_t)((t - audio_origin) * 7 / 2540) : 0;
}

static void BUS_FAST put_apu(uint32_t sample, uint8_t r, uint8_t val) {
    wait_room(&apu_head, &apu_tail, APU_EVENTS);
    apu_event_t *e = &apu_events[apu_head & (APU_EVENTS - 1)];
    e->sample = sample;
    e->reg = r;
    e->val = val;
    __dmb();
    apu_head++;
}

static void BUS_FAST flush_run(void) {                 // queue the open run of PCM_DATA writes
    run_open = false;                                  // first: queueing may publish, which flushes
    put_apu(run_sample, APU_PCM_DATA, (uint8_t)(run_count - 1));
}

static void BUS_FAST push_apu_at(uint32_t s, uint8_t r, uint8_t val) {
    gate();
    if (r != APU_PCM_DATA) {
        if (run_open)
            flush_run();
        put_apu(s, r, val);
        return;
    }
    if (run_open && (run_sample != s || run_count == 256))
        flush_run();
    if (pcm_head - pcm_tail >= PCM_RING) {             // the ring is full: let the mixer catch up
        if (run_open)
            flush_run();
        wait_room(&pcm_head, &pcm_tail, PCM_RING);
    }
    pcm_ring[pcm_head++ & (PCM_RING - 1)] = val;
    if (!run_open) {
        run_open = true;
        run_sample = s;
        run_count = 0;
    }
    run_count++;
}

static void BUS_FAST push_apu(uint8_t r, uint8_t val) {
    push_apu_at(sample_at(cpu_now), r, val);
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
        push_apu(reg - 0x60, val);
    } else if (reg >= 0x20 && reg < 0x40) {            // VDP: to core 1 at this cycle
        uint8_t r = reg - 0x20;
        if ((r == 0x3 || r == 0x7) && n_in_flight)      // the data port waits for the blitter
            stall_until(in_flight[n_in_flight - 1]);
        push_event(r, val, 0);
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

void bus_audio_origin(uint64_t t) {
    audio_origin = t;
}

uint64_t bus_audio_origin_cycle(void) {
    return audio_origin;
}

// ---- core 0: the 65C02 console's side

void bus_set_now(uint64_t t) {
    if (t > cpu_now)
        cpu_now = t;
    publish_lazily();
    gate();
}

void bus_vdp_write(uint8_t r, uint8_t val, uint32_t addr) {
    push_event(r, val, addr);
}

void bus_vdp_read(uint8_t r) {
    push_event((uint8_t)(EV_READ | r), 0, 0);
}

void bus_idle_until(uint64_t t) {
    if (t > cpu_now)
        cpu_now = t;
    publish(cpu_now);
}

void bus_quiesce(void) {
    publish(cpu_now);
    uint32_t t0 = m33_hw->dwt_cyccnt;
    while (ev_tail != ev_head)
        tight_loop_contents();
    idle += m33_hw->dwt_cyccnt - t0;
}

void bus_vdp_reset(void) {
    push_event(EV_VDP_RESET, 0, 0);
}

void bus_apu_write(uint8_t r, uint8_t val) {
    push_apu(r, val);
}

void bus_apu_write_at(uint32_t sample, uint8_t r, uint8_t val) {
    push_apu_at(sample, r, val);
}

void bus_blit_commit(const blit_job *j) {
    blit_job q = *j;
    q.end = UINT64_MAX;                                // core 1 runs it at its marker, not by time
    gate();
    while (!blit_push(&q)) {
        publish(cpu_now);
        tight_loop_contents();
    }
    push_event(EV_BLIT, 0, 0);
}

void bus_blit_drain(void) {
    publish(cpu_now);                                  // core 1 runs the markers it has passed
    uint32_t t0 = m33_hw->dwt_cyccnt;
    while (blit_pending())
        tight_loop_contents();
    idle += m33_hw->dwt_cyccnt - t0;
}

COLD uint32_t bus_mark(void) {
    publish(cpu_now);
    return ev_head;
}

COLD bool bus_reached(uint32_t mark) {
    return (int32_t)(ev_tail - mark) >= 0 && !blit_pending();
}

uint8_t bus_vram_read(uint32_t addr) {
    // the newest pending write to addr, if core 1 hasn't applied it yet; core 1 only moves the tail,
    // so whatever it applies meanwhile is in VRAM by the time we look there
    uint32_t tail = ev_tail;
    __dmb();
    for (uint32_t i = ev_head; i != tail; i--) {
        const event_t *e = &events[(i - 1) & (EVENTS - 1)];
        if ((e->reg == 0x3 || e->reg == 0x7) && e->addr == addr)
            return e->val;
    }
    __dmb();
    return console_vdp.vram[addr];
}

void bus_wait_core1(uint64_t t) {
    publish(cpu_now);
    uint32_t t0 = m33_hw->dwt_cyccnt;
    while (rd64(&core1_pos) < t)
        tight_loop_contents();
    idle += m33_hw->dwt_cyccnt - t0;
}

void bus_free_run(bool on) {
    free_run = on;
    gate_limit = 0;                                    // (it may have been reached with FREE_AHEAD)
}

uint64_t bus_core1_pos(void) {
    return rd64(&core1_pos);
}

bool bus_apu_idle(void) {
    return apu_head == apu_tail;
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

// Applies the next write or runs the next blit due before cycle b, in cycle order; false if there is
// none, or it is a blit and blits may not run now. Only safe up to where the program has published:
// everything it wrote before then is already queued.
static bool apply_step(uint64_t b, bool blits) {
    uint64_t ec = UINT64_MAX, be = UINT64_MAX;
    if (ev_tail != ev_head) {
        __dmb();
        ec = events[ev_tail & (EVENTS - 1)].cycle;
    }
    blit_next_end(&be);
    if (ec < b && ec <= be) {                          // a write first when both are due together
        event_t *e = &events[ev_tail & (EVENTS - 1)];
        if (e->reg == EV_BLIT) {
            if (!blits)
                return false;
            blit_run_next();
        } else if (e->reg == EV_VDP_RESET) {
            vdp_regs_reset(&console_vdp);
        } else if (e->reg & EV_READ) {
            (void)vdp_reg_read(&console_vdp, e->reg & 0x1F, 0);
        } else {
            vdp_reg_write(&console_vdp, e->reg, e->val);
        }
        __dmb();
        ev_tail++;
        return true;
    }
    if (be <= b && blits) {
        blit_run_next();
        return true;
    }
    return false;
}

// Everything due before cycle b. In Lua mode the blits wait for bus_idle, and what follows one in
// the queue waits with it: a frame's drawing never delays the lines being sent
static void apply_upto(uint64_t b) {
    bool blits = !free_run;
    while (apply_step(b, blits))
        ;
}

static void apply_until(uint64_t t) {
    wr64(&core1_pos, t);
    uint64_t p = rd64(&cpu_pos);
    if (p < t && !free_run) {                          // wait for the program to pass this line,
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
    apply_until(line_cycle(f, 0) + free_run);          // (Lua's raster writes for line 0 land at the frame's
                                                       // very start, after its palette is copied in: luacart.c)
    vdp_dlist_begin(&console_vdp);
    console_vdp.collisions = 0;
}

// Core 1, waiting for the output in Lua mode: the next write or blit due before line y (the next
// frame's first for y = DVI_HEIGHT), one at a time, so that the renderer goes on as soon as the
// output has room for a line. Once the frame's last line is drawn, its position says so (the cycle
// before the next frame's first line), until the vertical blank starts the next frame: Lua's frame
// starts there (console.c), with nothing on screen left to draw
void bus_idle(int y) {
    if (!free_run)
        return;
    if (y >= DVI_HEIGHT) {
        uint64_t done = line_cycle(frame + 1, 0) - 1;
        if (rd64(&core1_pos) < done)
            wr64(&core1_pos, done);
        (void)apply_step(done + 1, true);
    } else {
        (void)apply_step(line_cycle(frame, y), true);
    }
}

void bus_line(int y) {
    apply_until(line_cycle(frame, y));
    if (console_vdp.dc_ctrl & 0x10)
        vdp_dlist_line(&console_vdp, y, dlist_io, NULL);
}

bool bus_apu_ready(uint64_t cycle) {
    return free_run || rd64(&cpu_pos) >= cycle;
}

bool bus_apu_next(uint32_t sample, uint8_t *reg, uint8_t *val) {
    if (run_left) {                                    // the next byte of a run of PCM_DATA writes
        *reg = APU_PCM_DATA;
        *val = pcm_ring[pcm_tail & (PCM_RING - 1)];
        __dmb();
        pcm_tail++;
        if (--run_left == 0) {
            __dmb();
            apu_tail++;
        }
        return true;
    }
    if (apu_tail == apu_head)
        return false;
    __dmb();
    const apu_event_t *e = &apu_events[apu_tail & (APU_EVENTS - 1)];
    if ((int32_t)(e->sample - sample) > 0)
        return false;
    if (e->reg == APU_PCM_DATA) {
        run_left = e->val + 1u;
        return bus_apu_next(sample, reg, val);
    }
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
