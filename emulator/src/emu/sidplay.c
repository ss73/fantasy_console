// A PSID player on the emulator's CPU core; see sidplay.h.
//
// The C64 around the tune is only what PSID tunes lean on: RAM with the processor port's banking
// at $01, the SID at $D400 (mirrored every 32 bytes), the raster counter, CIA 1's timer A latch
// (which times CIA tunes), and from the kernal only its interrupt entry and exits. A play address
// of 0 means the tune installed its own interrupt handler, which runs as from a real interrupt.
//
// SID to APU: the APU's envelope times are the SID's, and its gate, sync and ring bits are the
// SID's control bits 0-2, so those copy over. Frequencies are rescaled from the C64 clock, the
// 12-bit pulse width becomes PW's 8 bits, and the filter's cutoff, resonance, routing and modes map
// onto the APU filter (a 6581's cutoff curve through a table, an 8580's directly). Not carried over:
// combined waveforms (played as one of their parts, quieter), the test bit (silences the voice), and
// samples played through the volume register.

#include "sidplay.h"

#include <string.h>

enum { A_SEL, A_FREQ_LO, A_FREQ_HI, A_VOLUME, A_PAN, A_WAVE, A_ATK_DEC, A_SUS_REL, A_CTRL,
       A_MASTER = 0x0C, A_PW, A_CUT_L, A_CUT_H, A_MODE, A_ROUTE };

#define SENTINEL 0xFFF8                                // calls return here, which ends them
#define INIT_LIMIT 20000000u                           // C64 cycles before giving up on a call
#define PLAY_LIMIT 200000u

// ---- the translation

static void emit(sidplay *s, uint8_t r, uint8_t v) {
    s->out(s->ctx, s->now, r, v);
}

static void sel(sidplay *s, int v) {
    if (s->apu_sel != v) {
        s->apu_sel = (uint8_t)v;
        emit(s, A_SEL, (uint8_t)v);
    }
}

static void set_freq(sidplay *s, int sv) {
    uint32_t f = s->sid[sv * 7] | (uint32_t)s->sid[sv * 7 + 1] << 8;
    // APU = SID x clock / 2^24 x 65,536 / 22,050 = SID x clock / 5,644,800
    uint64_t a = ((uint64_t)f * s->clock + 2822400) / 5644800;
    if (a > 65535)
        a = 65535;
    sel(s, sv);
    emit(s, A_FREQ_LO, (uint8_t)a);
    emit(s, A_FREQ_HI, (uint8_t)(a >> 8));
    if (sv == 2) {                                     // the shadow that modulates voice 0
        sel(s, 3);
        emit(s, A_FREQ_LO, (uint8_t)a);
        emit(s, A_FREQ_HI, (uint8_t)(a >> 8));
    }
}

static void set_pw(sidplay *s, int sv, bool force) {
    uint8_t pw = (uint8_t)((s->sid[sv * 7 + 2] | (s->sid[sv * 7 + 3] & 15) << 8) >> 4);
    if (pw == s->apu_pw[sv] && !force)
        return;
    s->apu_pw[sv] = pw;
    sel(s, sv);
    emit(s, A_PW, pw);
}

static void set_ctrl(sidplay *s, int sv) {
    uint8_t c = s->sid[sv * 7 + 4], w = c >> 4;        // waveforms: tri 1, saw 2, pulse 4, noise 8
    uint8_t wave = (w & 8) ? 3 : (w & 2) ? 2 : (w & 1) ? 1 : 0;
    uint8_t vol = 40;                                  // headroom for three voices and resonance
    if (!w || (c & 8))
        vol = 0;                                       // no waveform, or the test bit: silent
    else if (w & 8)
        vol = (w & 7) ? 0 : 40;                        // noise with anything else locks up: silent
    else if (w & (w - 1))
        vol = 25;                                      // combined: one part, quieter
    if (sv == 2 && (s->sid[0x18] & 0x80) && !(s->sid[0x17] & 4))
        vol = 0;                                       // 3OFF: voice 3 cut unless it is filtered
    if (wave != s->apu_wave[sv]) {
        s->apu_wave[sv] = wave;
        sel(s, sv);
        emit(s, A_WAVE, wave);
        set_pw(s, sv, true);                           // writing WAVE resets PW
    }
    if (vol != s->apu_vol[sv]) {
        s->apu_vol[sv] = vol;
        sel(s, sv);
        emit(s, A_VOLUME, vol);
    }
    if ((c & 7) != s->apu_ctrl[sv]) {                  // gate, sync, ring
        s->apu_ctrl[sv] = c & 7;
        sel(s, sv);
        emit(s, A_CTRL, c & 7);
    }
}

// A 6581's cutoff in Hz at every 256th register value (chips vary a lot; this is a typical one)
static const uint16_t cut6581[9] = { 220, 240, 330, 650, 1500, 3200, 5500, 8000, 10500 };

static void set_cutoff(sidplay *s) {
    uint32_t n = (s->sid[0x15] & 7) | (uint32_t)s->sid[0x16] << 3, a = n;
    if (!s->info.mos8580) {                            // to Hz on a 6581, then to the APU's scale
        uint32_t i = n >> 8, f = n & 255;
        uint32_t hz = cut6581[i] + (cut6581[i + 1] - cut6581[i]) * f / 256;
        a = hz <= 30 ? 0 : (hz - 30) * 100 / 585;
        if (a > 2047)
            a = 2047;
    }
    emit(s, A_CUT_L, (uint8_t)a);
    emit(s, A_CUT_H, (uint8_t)(a >> 8));
}

static void set_filter(sidplay *s) {
    emit(s, A_MODE, (uint8_t)((s->sid[0x17] & 0xF0) | ((s->sid[0x18] >> 4) & 7)));
    emit(s, A_ROUTE, s->sid[0x17] & 7);
}

static void sid_write(sidplay *s, uint8_t r, uint8_t v) {
    s->sid[r] = v;
    if (r < 21) {
        int sv = r / 7;
        switch (r % 7) {
        case 0: case 1: set_freq(s, sv); break;
        case 2: case 3: set_pw(s, sv, false); break;
        case 4: set_ctrl(s, sv); break;
        case 5: sel(s, sv); emit(s, A_ATK_DEC, v); break;
        case 6: sel(s, sv); emit(s, A_SUS_REL, v); break;
        }
        return;
    }
    switch (r) {
    case 0x15: case 0x16: set_cutoff(s); break;
    case 0x17: set_filter(s); set_ctrl(s, 2); break;
    case 0x18:
        set_filter(s);
        emit(s, A_MASTER, (uint8_t)((v & 15) * 4 + ((v & 15) >> 2)));   // 0-15 to 0-63
        set_ctrl(s, 2);
        break;
    }
}

// ---- the C64 side

static uint64_t abs_cycle(const sidplay *s) {
    return s->total + s->now;
}

static uint8_t osc3(sidplay *s) {                      // SID voice 3's waveform, top 8 bits
    uint64_t t = abs_cycle(s);
    uint32_t f = s->sid[14] | (uint32_t)s->sid[15] << 8;
    uint32_t old = s->osc3_phase;
    s->osc3_phase = (uint32_t)(old + f * (t - s->osc3_at)) & 0xFFFFFF;
    s->osc3_at = t;
    uint8_t c = s->sid[18];
    uint32_t p = s->osc3_phase;
    if (c & 0x80) {                                    // noise: a few steps of the LFSR per read
        for (int i = 0; i < 8; i++) {
            uint32_t n = s->osc3_noise;
            s->osc3_noise = ((n << 1) | (((n >> 22) ^ (n >> 17)) & 1)) & 0x7FFFFF;
        }
        return (uint8_t)(s->osc3_noise >> 15);
    }
    if (c & 0x20) return (uint8_t)(p >> 16);
    if (c & 0x10) return (uint8_t)(((p & 0x800000) ? ~p : p) >> 15);
    if (c & 0x40) return (p >> 12) >= (uint32_t)(s->sid[16] | (s->sid[17] & 15) << 8) ? 0xFF : 0;
    return 0;
}

static bool io_on(const sidplay *s) {
    return (s->mem[1] & 3) && (s->mem[1] & 4);
}

static uint8_t io_read(sidplay *s, uint16_t a) {
    if (a >= 0xD400 && a < 0xD800) {
        switch (a & 0x1F) {
        case 0x19: case 0x1A: return 0xFF;             // paddles
        case 0x1B: return osc3(s);
        case 0x1C: return (s->sid[18] & 1) ? (uint8_t)((s->sid[20] >> 4) * 0x11) : 0;
        default: return 0;
        }
    }
    uint32_t line_cycles = s->info.ntsc ? 65 : 63, lines = s->info.ntsc ? 263 : 312;
    uint32_t line = (uint32_t)(abs_cycle(s) / line_cycles % lines);
    switch (a) {
    case 0xD011: return (uint8_t)(0x1B | (line & 0x100 ? 0x80 : 0));
    case 0xD012: return (uint8_t)line;
    case 0xDC04: case 0xDC05: {                        // timer A counting down from its latch
        uint32_t v = s->cia_latch - (uint32_t)(abs_cycle(s) % ((uint32_t)s->cia_latch + 1));
        return (uint8_t)(a == 0xDC04 ? v : v >> 8);
    }
    default: return 0;
    }
}

static void io_write(sidplay *s, uint16_t a, uint8_t v) {
    if (a >= 0xD400 && a < 0xD800) {
        if ((a & 0x1F) < 0x19)
            sid_write(s, a & 0x1F, v);
    } else if (a == 0xDC04) {
        s->cia_latch = (uint16_t)((s->cia_latch & 0xFF00) | v);
        s->cia_written = true;
    } else if (a == 0xDC05) {
        s->cia_latch = (uint16_t)((s->cia_latch & 0x00FF) | v << 8);
        s->cia_written = true;
    }
}

// The kernal ROM, as far as tunes use it: the interrupt entry, which saves A, X and Y and jumps
// through ($0314), and the two usual ways back out, which restore them and return from the interrupt
static uint8_t kernal_read(const sidplay *s, uint16_t a) {
    static const uint8_t exit_irq[6] = { 0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40 };   // PLA TAY PLA TAX PLA RTI
    static const uint8_t entry[8] = { 0x48, 0x8A, 0x48, 0x98, 0x48, 0x6C, 0x14, 0x03 };
    if (a >= 0xEA31 && a < 0xEA37) return exit_irq[a - 0xEA31];
    if (a >= 0xEA81 && a < 0xEA87) return exit_irq[a - 0xEA81];
    if (a >= 0xFF48 && a < 0xFF50) return entry[a - 0xFF48];
    if (a == 0xFFFE) return 0x48;
    if (a == 0xFFFF) return 0xFF;
    return s->mem[a];                                  // the rest of the ROM: RAM's contents
}

static uint8_t rd(void *ctx, uint16_t a) {
    sidplay *s = ctx;
    if (a >= 0xD000 && a < 0xE000 && io_on(s)) return io_read(s, a);
    if (a >= 0xE000 && (s->mem[1] & 2)) return kernal_read(s, a);
    return s->mem[a];
}

static void wr(void *ctx, uint16_t a, uint8_t v) {
    sidplay *s = ctx;
    if (a >= 0xD000 && a < 0xE000 && io_on(s))
        io_write(s, a, v);
    else
        s->mem[a] = v;                                 // under the ROMs, writes reach RAM
}

static void push(sidplay *s, uint8_t v) {
    s->mem[0x100 + s->cpu.s--] = v;
}

// Runs from pc until the code returns to SENTINEL. irq: entered as an interrupt (with the
// kernal's register saves when the kernal is mapped), rather than as a subroutine.
static void call(sidplay *s, uint16_t pc, uint8_t a, bool irq, uint32_t limit) {
    cpu65c02 *c = &s->cpu;
    c->s = 0xFF;
    if (irq) {
        push(s, SENTINEL >> 8);
        push(s, SENTINEL & 0xFF);
        push(s, c->p & ~FLAG_B);
        if (s->mem[1] & 2) {
            push(s, c->a);
            push(s, c->x);
            push(s, c->y);
        }
        c->p |= FLAG_I;
    } else {
        push(s, (SENTINEL - 1) >> 8);
        push(s, (SENTINEL - 1) & 0xFF);
    }
    c->pc = pc;
    c->a = a;
    c->irq_line = false;
    c->waiting = c->stopped = false;
    s->now = 0;
    while (c->pc != SENTINEL && s->now < limit && !c->stopped)
        s->now += (uint32_t)cpu_step(c);
}

// ---- loading and playing

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)(p[0] << 8 | p[1]);
}

static void copy_str(char *dst, const uint8_t *src) {
    memcpy(dst, src, 32);
    dst[32] = 0;
}

bool sid_load(sidplay *s, const uint8_t *d, uint32_t len, sid_apu_fn out, void *ctx) {
    memset(s, 0, sizeof *s);
    s->out = out;
    s->ctx = ctx;
    if (len < 0x76 || (memcmp(d, "PSID", 4) && memcmp(d, "RSID", 4))) {
        s->error = "NOT A SID FILE";
        return false;
    }
    if (!memcmp(d, "RSID", 4)) {
        s->error = "RSID TUNES NEED A WHOLE C64";
        return false;
    }
    uint16_t version = be16(d + 4), offset = be16(d + 6);
    sid_info *i = &s->info;
    i->load = be16(d + 8);
    i->init = be16(d + 10);
    i->play = be16(d + 12);
    i->songs = (uint8_t)be16(d + 14);
    i->start_song = (uint8_t)be16(d + 16);
    i->speed = (uint32_t)be16(d + 18) << 16 | be16(d + 20);
    copy_str(i->name, d + 0x16);
    copy_str(i->author, d + 0x36);
    copy_str(i->released, d + 0x56);
    uint16_t flags = version >= 2 && len >= 0x7C ? be16(d + 0x76) : 0;
    if (flags & 1) {
        s->error = "COMPUTE! MUS DATA, NOT A TUNE";
        return false;
    }
    i->ntsc = ((flags >> 2) & 3) == 2;
    i->mos8580 = ((flags >> 4) & 3) == 2;
    if (offset >= len) {
        s->error = "NO TUNE DATA";
        return false;
    }
    s->data = d + offset;
    s->len = len - offset;
    if (!i->load) {                                    // the load address leads the data
        if (s->len < 2) {
            s->error = "NO TUNE DATA";
            return false;
        }
        i->load = (uint16_t)(s->data[0] | s->data[1] << 8);
        s->data += 2;
        s->len -= 2;
    }
    if (i->load + s->len > 0x10000)
        s->len = 0x10000 - i->load;
    if (!i->init)
        i->init = i->load;
    if (!i->songs)
        i->songs = 1;
    if (!i->start_song || i->start_song > i->songs)
        i->start_song = 1;
    s->clock = i->ntsc ? 1022727 : 985248;
    cpu_init(&s->cpu, rd, wr, s);
    return true;
}

void sid_start(sidplay *s, int song) {
    sid_info *i = &s->info;
    memset(s->mem, 0, sizeof s->mem);
    memcpy(&s->mem[i->load], s->data, s->len);
    s->mem[0] = 0x2F;
    s->mem[1] = i->init < 0xA000 ? 0x37 : i->init < 0xD000 ? 0x36 : i->init < 0xE000 ? 0x34 : 0x35;
    s->mem[0x0314] = 0x31;                             // the kernal's IRQ vector: its own handler
    s->mem[0x0315] = 0xEA;
    memset(s->sid, 0, sizeof s->sid);
    s->cia_latch = i->ntsc ? 0x4295 : 0x4025;          // the kernal's 60 Hz timer
    s->cia_written = false;
    s->total = 0;
    s->osc3_phase = 0;
    s->osc3_noise = 0x7FFFF8;
    s->osc3_at = 0;

    // the APU: everything silent, the shadow voice synced to voice 2 so it keeps its phase
    s->now = 0;
    s->apu_sel = 0xFF;
    emit(s, A_MASTER, 0);
    emit(s, A_ROUTE, 0);
    emit(s, A_MODE, 0);
    emit(s, A_CUT_L, 0);
    emit(s, A_CUT_H, 0);
    for (int v = 0; v < 4; v++) {
        sel(s, v);
        emit(s, A_CTRL, v == 3 ? 2 : 0);
        emit(s, A_VOLUME, 0);
        emit(s, A_WAVE, 0);
        emit(s, A_PW, 0);
        emit(s, A_FREQ_LO, 0);
        emit(s, A_FREQ_HI, 0);
        emit(s, A_ATK_DEC, 0);
        emit(s, A_SUS_REL, 0);
        s->apu_vol[v] = s->apu_wave[v] = s->apu_pw[v] = s->apu_ctrl[v] = 0;
    }

    if (song < 1 || song > i->songs)
        song = i->start_song;
    cpu_reset(&s->cpu);
    s->cpu.p = FLAG_I | FLAG_U;
    s->cpu.x = s->cpu.y = 0;
    call(s, i->init, (uint8_t)(song - 1), false, INIT_LIMIT);
    s->total += s->now;
    s->now = 0;
    bool cia = (i->speed >> (song - 1 < 31 ? song - 1 : 31)) & 1;
    if (cia)
        s->period = (uint32_t)s->cia_latch + 1;
    else
        s->period = i->ntsc ? 263 * 65 : 312 * 63;     // once a frame
}

void sid_play(sidplay *s) {
    uint16_t play = s->info.play;
    bool irq = !play;
    if (irq)                                           // the tune's own interrupt handler, through
        play = (s->mem[1] & 2) ? (uint16_t)(s->mem[0x0314] | s->mem[0x0315] << 8)   // the kernal's
                               : (uint16_t)(s->mem[0xFFFE] | s->mem[0xFFFF] << 8);  // or the CPU's vector
    call(s, play, s->cpu.a, irq, PLAY_LIMIT);
    s->total += s->period;
}
