/* The console: 65C02, banked memory, I/O page and virtual chips.
 *
 * Everything under src/core is portable C99 with no I/O of its own, so it can
 * run in the Pico 2 firmware as well as the desktop emulator. The host
 * (frontend) supplies input, drains video and audio, and backs the storage
 * mailbox through the host_if callbacks. */
#ifndef MACHINE_H
#define MACHINE_H

#include <stdint.h>
#include <stdbool.h>
#include "cpu65c02.h"

/* ---- timing ------------------------------------------------------------
 * 8 MHz CPU, 640x480@60 DVI = 525 lines per frame. One DVI line is 254 CPU
 * cycles, so a frame is 133,350 cycles (8.001 MHz effective). A logical
 * scanline (320x240) spans two DVI lines. */
#define CPU_HZ              8000000u
#define DVI_LINES           525
#define CYCLES_PER_DVI_LINE 254
#define CYCLES_PER_FRAME    (DVI_LINES * CYCLES_PER_DVI_LINE)
/* 60 frames a second: the clock everything real-time follows, audio included
 * (22,050 samples per 8,001,000 cycles, one every 2540/7 cycles) */
#define CYCLES_PER_SECOND   (CYCLES_PER_FRAME * 60u)
#define SCREEN_W            320
#define FB_W                640     /* the frame as shown: 640 wide (320-wide pixels twice) */
#define SCREEN_H            240
#define VBLANK_DVI_LINE     480

/* ---- memory ------------------------------------------------------------ */
/* Fixed RAM backing: only $0000-$9EFF is used, which is all the Pico 2 build
 * keeps (-DMACHINE_RAM_SIZE=0x9F00). */
#ifndef MACHINE_RAM_SIZE
#define MACHINE_RAM_SIZE 0x10000
#endif
#define RAM_BANKS   16
#define ROM_BANKS   131         /* 0 kernal, 1 monitor, 2 BASIC, 3-130 cart */
#define ROM_BANK_CART_FIRST 3
#define VRAM_SIZE   0x20000

/* ---- IRQ sources (IRQ_STATUS / IRQ_ENABLE bits) ------------------------- */
enum {
    IRQ_VSYNC = 0x01, IRQ_LINE = 0x02, IRQ_SPRCOL = 0x04, IRQ_BLIT = 0x08,
    IRQ_TIMER = 0x10, IRQ_IO = 0x20, IRQ_APU = 0x40, IRQ_MXU = 0x80
};

/* Pad buttons, in serial / auto-read order (1 = pressed). */
enum {
    PAD_B = 1 << 0, PAD_Y = 1 << 1, PAD_SELECT = 1 << 2, PAD_START = 1 << 3,
    PAD_UP = 1 << 4, PAD_DOWN = 1 << 5, PAD_LEFT = 1 << 6, PAD_RIGHT = 1 << 7,
    PAD_A = 1 << 8, PAD_X = 1 << 9, PAD_L = 1 << 10, PAD_R = 1 << 11
};

/* ---- host interface ----------------------------------------------------- */
typedef struct host_if {
    void *ctx;
    void (*debug_out)(void *ctx, uint8_t byte);
    /* Assets: open by name, returns a handle >= 0 or -1; size in *size. */
    int  (*asset_open)(void *ctx, const char *name, uint32_t *size);
    uint32_t (*asset_read)(void *ctx, int handle, uint32_t pos, uint8_t *dst, uint32_t len);
    void (*asset_close)(void *ctx, int handle);
    /* Save file (max 8 KB): load returns bytes read, store returns 0 on success. */
    uint32_t (*save_load)(void *ctx, uint8_t *dst, uint32_t max);
    int  (*save_store)(void *ctx, const uint8_t *src, uint32_t len);
    void (*return_to_launcher)(void *ctx);
    /* The program selected a ROM bank that is not mapped (m->rom[bank] is
     * NULL): the host may map it now with machine_set_rom_bank, possibly
     * unmapping another. The Pico 2 serves cart banks from a cache this way. */
    void (*rom_select)(void *ctx, int bank);
    /* BASIC files in the console's /basic folder. mode 0 = read, 1 = create or
     * truncate for writing, 2 = read a text listing of the folder (name
     * ignored). Returns a handle >= 0 or -1; size in *size. */
    int  (*file_open)(void *ctx, const char *name, int mode, uint32_t *size);
    uint32_t (*file_read)(void *ctx, int handle, uint32_t pos, uint8_t *dst, uint32_t len);
    uint32_t (*file_write)(void *ctx, int handle, const uint8_t *src, uint32_t len);   /* appends */
    void (*file_close)(void *ctx, int handle);
    /* Start the cart or program with this name (BASIC's CART"name"). The
     * host switches at the end of the frame; returns 0 if it was found. */
    int  (*start_program)(void *ctx, const char *name);
    /* Network for the modem (one TCP connection). net_open starts connecting
     * and returns 0, or -1 at once on failure. net_state: 0 idle,
     * 1 connecting, 2 connected, 3 failed or closed by the remote end.
     * net_recv returns bytes read (0 if none waiting). */
    int  (*net_open)(void *ctx, const char *host, int port);
    int  (*net_state)(void *ctx);
    uint32_t (*net_send)(void *ctx, const uint8_t *src, uint32_t len);
    uint32_t (*net_recv)(void *ctx, uint8_t *dst, uint32_t max);
    void (*net_close)(void *ctx);
} host_if;

/* ---- VDP ---------------------------------------------------------------- */
typedef struct vdp_layer {
    uint16_t scroll_x, scroll_y;
    uint8_t config, map_base, tile_base, pal_ofs;
} vdp_layer;

#define VDP_PALETTE_ADDR 0x1FA00   /* 256 x RGB565, little-endian */
#define VDP_SPRITE_ADDR  0x1FC00   /* 128 x 8 bytes */

typedef struct vdp {
    uint8_t vram[VRAM_SIZE];
    uint32_t addr[2];           /* 17-bit address */
    uint8_t addr_hi[2];         /* raw $9F22/$9F26: A16, decrement, step index */
    uint8_t dc_ctrl, border;
    uint16_t line_cmp, dlist_base;
    vdp_layer layer[2];
    uint32_t dlist_ptr;         /* VRAM address of the next display-list entry */
    bool dlist_done;
    uint8_t collisions;         /* collision bits gathered this frame */
} vdp;

/* ---- blitter ------------------------------------------------------------ */
typedef struct blit_job {
    uint32_t src, dst;
    uint16_t width, height, src_stride, dst_stride;
    uint8_t colour, key, format, op, ctrl;
    int16_t xy[6];
    uint64_t end;               /* completion cycle */
} blit_job;

typedef struct blitter {
    uint8_t reg[0x20];          /* raw register file $9F40-$9F5F */
    blit_job job[2];            /* [0] running, [1] queued */
    int count;                  /* jobs in flight: 0, 1 or 2 */
} blitter;

/* ---- APU ---------------------------------------------------------------- */
#define APU_RATE        22050
#define APU_PCM_FIFO    2048
#ifndef APU_OUT_SIZE
#define APU_OUT_SIZE    8192    /* the emulator's output ring; the Pico 2 build has its own */
#endif

typedef struct apu_voice {
    /* registers */
    uint16_t freq;
    uint8_t volume, pan, wave, atk_dec, sus_rel, ctrl, pcm_rate, pcm_ctrl;
    uint8_t pw;                 /* pulse width in 256ths of a cycle */
    /* oscillator state */
    uint32_t phase;             /* 16.16 */
    uint32_t noise;
    bool msb_prev;
    int env_stage;              /* 0 off, 1 attack, 2 decay, 3 sustain, 4 release */
    uint32_t env;               /* 0 .. 255, the SID's envelope counter */
    uint32_t env_acc;           /* 1 MHz cycles towards its next step, 16.16 */
    uint8_t env_exp;            /* steps skipped so far by decay's and release's slowing */
    /* PCM state */
    int8_t fifo[APU_PCM_FIFO];
    uint16_t fifo_head, fifo_count, fifo_play;
    uint32_t pcm_phase;         /* 8.8 position within the current sample */
    bool half_flag;
} apu_voice;

typedef struct apu {
    uint8_t voice_sel, master_vol;
    apu_voice v[6];
    /* filter: registers, coefficients (8.24) and state */
    uint16_t filt_cut;          /* 0-2047 */
    uint8_t filt_mode, filt_route;
    int32_t f_a1, f_a2, f_a3, f_k;
    int32_t f_ic1, f_ic2;
    int32_t dc_x, dc_y;         /* the output's DC blocker: last input, last output << 8 */
    uint64_t samples_done;      /* total samples generated since reset */
    int16_t out[APU_OUT_SIZE];  /* ring buffer drained by the host */
    uint32_t out_head, out_count;
} apu;

/* ---- MXU ---------------------------------------------------------------- */
typedef struct mxu {
    uint32_t a, b, c, r;
    uint8_t fmt, status, msel, mdst, mport_pos;
    uint32_t m[8][16];          /* 8 slots of 4x4, row-major, raw 32-bit words */
    uint32_t vsrc, vdst;        /* 24-bit: address + bank */
    uint16_t vcount;
    uint8_t vmode;
    uint64_t ready;             /* cycle at which R / the matrix result is ready */
    bool batch_busy, batch_irq;
    uint64_t batch_end;
} mxu;

/* ---- input -------------------------------------------------------------- */
typedef struct input {
    uint16_t pad[2];            /* live state from the host */
    uint32_t shift[2];
    uint16_t autoread[2];
    uint8_t joy_ctrl;
    /* keyboard */
    uint8_t kfifo_code[16], kfifo_flags[16];
    uint8_t khead, kcount, kstatus_flags, kleds;
    /* mouse */
    int32_t mdx, mdy, mwheel;   /* accumulated since the last latch */
    uint8_t mbuttons, mouse_ctrl;
    int16_t lat_dx, lat_dy, lat_wheel;
    int16_t mx, my, lat_x, lat_y;
    bool mouse_changed;
} input;

/* ---- storage mailbox ---------------------------------------------------- */
enum { ST_KIND_ASSET, ST_KIND_SAVE, ST_KIND_FILE_READ, ST_KIND_FILE_WRITE };

typedef struct storage {
    uint8_t status;
    uint16_t addr, len;
    uint8_t bank, handle;
    struct { int host; uint32_t pos, size; uint8_t kind; bool open; } h[4];   /* kind: ST_KIND_* */
    uint8_t save_buf[8192];
    uint32_t save_len;
} storage;

/* ---- modem --------------------------------------------------------------- */
#define MODEM_BUF 512

typedef struct modem {
    uint8_t rx[MODEM_BUF], tx[MODEM_BUF];
    uint16_t rx_head, rx_count, tx_head, tx_count;
    char cmd[64];
    uint8_t cmd_len;
    uint8_t ctrl;
    bool command_mode, echo, overflow, carrier, dialling, allowed;
    uint8_t plus_count;
    uint32_t last_write_frame, plus_frame;
    uint32_t frames;            /* frames since reset, for the +++ guard time */
} modem;

/* ---- the machine -------------------------------------------------------- */
typedef struct machine {
    cpu65c02 cpu;
    uint64_t now;               /* CPU cycles since power-on */
    uint64_t frame_base;        /* cycle at which the current frame started */
    uint32_t stall;             /* cycles added by the current instruction's I/O */

    uint8_t ram[MACHINE_RAM_SIZE];      /* CPU address space backing (fixed RAM) */
    uint8_t ram_bank[RAM_BANKS][0x2000];
    const uint8_t *rom[ROM_BANKS];      /* each bank's 16 KB, NULL if not mapped */
    uint8_t (*rom_store)[0x4000];       /* machine_load_rom_bank's copies (machine_create) */
    uint8_t ram_sel, rom_sel;

    /* system block */
    uint8_t irq_status, irq_enable;
    uint16_t timer_reload[2];
    uint8_t timer_ctrl;
    uint64_t timer_fire[2];
    uint8_t frame;
    uint32_t cycles_latch;
    uint32_t rng;

#ifndef MACHINE_CHIPS_EXTERNAL
    /* The Pico 2 keeps these on core 1 instead (-DMACHINE_CHIPS_EXTERNAL); the
     * machine reaches them only through the vdp_ and apu_ functions below. */
    vdp vdp;
    apu apu;
#endif
    blitter blit;
    mxu mxu;
    input in;
    storage st;
    modem mdm;

#ifndef MACHINE_NO_FB
    uint16_t fb[SCREEN_H][FB_W];        /* RGB565 output of the last frame, 640 wide */
#endif
    host_if host;

    /* frame position, so a frame can stop at a breakpoint and resume */
    bool in_frame, line_started;
    int dvi_line;

    /* debugger (inactive unless dbg_active) */
    bool dbg_active;
    uint16_t dbg_bp[16];
    int dbg_nbp;
    uint32_t dbg_steps;         /* > 0: stop after this many instructions */
    bool dbg_skip_bp;           /* resume past the breakpoint we stopped at */
    bool dbg_stopped;           /* the last run_frame stopped early */

    /* per-frame profile in CPU cycles: CPU working, CPU waiting, blitter, MXU */
    uint64_t prof[4], prof_last[4];

    /* Called at the start of every frame (the firmware's Lua personality), or
     * at the start of every DVI line with the cycle the line ends at (the
     * emulator's: Lua takes machine time, so the picture is drawn meanwhile) */
    void (*frame_hook)(struct machine *m, void *ctx);
    void (*line_hook)(struct machine *m, void *ctx, int dvi_line, uint64_t line_end);
    void *frame_hook_ctx;
} machine;

enum { PROF_CPU, PROF_IDLE, PROF_BLIT, PROF_MXU };

machine *machine_create(const host_if *host);
void machine_destroy(machine *m);
/* Sets up a machine in place, without ROM storage (machine_load_rom_bank then
 * does nothing; map banks with machine_set_rom_bank). For the Pico 2. */
void machine_init(machine *m, const host_if *host);
void machine_reset(machine *m);         /* power-on style reset of all chips */
/* Runs to the end of the frame. Returns false if the debugger stopped it
 * early (a breakpoint or a finished step); calling again resumes. */
bool machine_run_frame(machine *m);
/* Reads CPU space without side effects (the I/O page reads as $FF). */
uint8_t machine_peek(machine *m, uint16_t addr);

/* Load a 16 KB ROM bank (shorter data is padded with $FF). */
void machine_load_rom_bank(machine *m, int bank, const uint8_t *data, uint32_t len);
/* Map a ROM bank to 16 KB the host keeps (NULL unmaps it). */
void machine_set_rom_bank(machine *m, int bank, const uint8_t *data);
/* Write bytes into CPU space; addresses in $A000-$BFFF go to the given RAM bank. */
void machine_poke(machine *m, uint16_t addr, uint8_t bank, const uint8_t *data, uint32_t len);

/* Host input */
void machine_set_pad(machine *m, int slot, uint16_t buttons);
void machine_key_event(machine *m, uint8_t hid_code, bool released);
void machine_mouse_event(machine *m, int dx, int dy, int wheel, uint8_t buttons);

/* Audio: copy up to max samples (mono, 16-bit, 22,050 Hz); returns count. */
uint32_t machine_take_audio(machine *m, int16_t *dst, uint32_t max);

/* ---- internal, shared between chip files -------------------------------- */
void machine_raise_irq(machine *m, uint8_t bits);
void machine_timers_update(machine *m);         /* fire timers due by m->now */
void machine_update_irq(machine *m);
void machine_io_write_internal(machine *m, uint8_t reg, uint8_t value);   /* display list, Lua */
uint8_t machine_io_read_internal(machine *m, uint8_t reg);                /* Lua peek */
uint8_t machine_cpu_read(machine *m, uint32_t addr24);              /* addr + bank<<16 */
void machine_cpu_write(machine *m, uint32_t addr24, uint8_t value);

void vdp_reset(machine *m);
uint8_t vdp_read(machine *m, uint8_t reg);
void vdp_write(machine *m, uint8_t reg, uint8_t value);
void vdp_begin_frame(machine *m);
void vdp_render_line(machine *m, int y);
/* Draws line y (0-239) as RGB565 from the VDP state alone (vdp_render.c). */
/* the registers and display list alone (vdp_regs.c); dvi_line is the CPU's position for SCANLINE */
void vdp_regs_reset(vdp *v);
uint8_t vdp_reg_read(vdp *v, uint8_t reg, int dvi_line);
void vdp_reg_write(vdp *v, uint8_t reg, uint8_t value);
void vdp_port_write(vdp *v, int port, uint8_t value);
void vdp_dlist_begin(vdp *v);
void vdp_dlist_line(vdp *v, int y, void (*io_write)(void *ctx, uint8_t reg, uint8_t val), void *ctx);
/* The same, each pixel's colour in both halves of a word (a doubled pixel). */
void vdp_compose_line_x2(vdp *v, int y, uint32_t *dst);
void vdp_data_write(machine *m, int port, uint8_t value);

void blit_reset(machine *m);
uint8_t blit_read(machine *m, uint8_t reg);
void blit_write(machine *m, uint8_t reg, uint8_t value);
void blit_update(machine *m);           /* commit jobs that have completed */
void blit_flush(machine *m);            /* stall the CPU until all jobs finish */
uint64_t blit_next_event(machine *m);
/* the operations alone (blit_ops.c): the job's cost in CPU cycles, and with draw its pixels;
 * rd reads CPU memory for DMA sources (NULL reads 0) */
typedef uint8_t (*blit_cpu_read_fn)(void *ctx, uint32_t addr24);
uint32_t blit_run_job(uint8_t *vram, const blit_job *j, bool draw, blit_cpu_read_fn rd, void *ctx);
void blit_job_from_regs(const uint8_t reg[0x20], uint8_t ctrl, blit_job *j);
/* A TRI job split in two, for running its rows somewhere else: blit_tri_spans returns the same cost
 * as blit_run_job and hands over each row's pixels xs..xe-1 (clipped, rows without pixels left out);
 * blit_draw_span then fills one of them exactly as the job would. */
typedef void (*blit_span_fn)(void *ctx, int y, int xs, int xe);
uint32_t blit_tri_spans(const blit_job *j, blit_span_fn emit, void *ctx);
void blit_draw_span(uint8_t *vram, const blit_job *j, int y, int xs, int xe);   /* what GO snapshots */

void apu_reset(machine *m);
uint8_t apu_read(machine *m, uint8_t reg);
void apu_write(machine *m, uint8_t reg, uint8_t value);
void apu_run_to(machine *m, uint64_t cycle);
/* the synth alone (apu_synth.c), for hosts that clock it themselves */
void apu_synth_reset(apu *a);
int16_t apu_synth_sample(apu *a, bool *half);   /* *half: a PCM FIFO fell below half full */
/* Only the PCM FIFOs' progress through one sample, as apu_synth_sample makes it:
 * for keeping their levels where the mixer runs elsewhere (the Pico 2's core 0). */
void apu_synth_pcm_tick(apu *a, bool *half);
uint8_t apu_synth_read(const apu *a, uint8_t reg);
void apu_synth_write(apu *a, uint8_t reg, uint8_t value);

void mxu_reset(machine *m);
uint8_t mxu_read(machine *m, uint8_t reg);
void mxu_write(machine *m, uint8_t reg, uint8_t value);
void mxu_update(machine *m);
uint64_t mxu_next_event(machine *m);

/* Modem: network access for this program is set by the host at load time. */
void modem_reset(machine *m);
uint8_t modem_read(machine *m, uint8_t reg);
void modem_write(machine *m, uint8_t reg, uint8_t value);
void modem_service(machine *m);         /* once per frame: move data to and from the host */
void machine_set_network_allowed(machine *m, bool allowed);

#endif
