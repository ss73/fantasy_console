// The SID player: a program on core 0 that plays a PSID tune (sidplay.c) and shows what it does.
// Like the teapot it reaches the chips only through the I/O page (bus.c): the tune's SID writes,
// translated, go to the APU's registers at their moment on the C64's clock, rescaled to the CPU's;
// the screen is the text layer over a display-list gradient, with bar glyphs of its own in the
// font's blank codes. The tune is built in (cmake -DCONSOLE_SID_FILE=...). Over USB serial, + and -
// change the song, 1-9 pick one, r restarts it.

#include "sidplayer.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "bus.h"
#include "dvi.h"
#include "hdmi.h"
#include "pico/stdio.h"
#include "hardware/structs/m33.h"
#include "sidplay.h"

extern const uint8_t sid_tune[], sid_tune_end[];

#define CPU_PER_SECOND ((uint64_t)CYCLES_PER_FRAME * 60)   // 8,001,000

// I/O registers, by the low byte of $9Fxx
enum {
    ADDR0_L = 0x20, ADDR0_M, ADDR0_H, DATA0, DC_CTRL = 0x28, BORDER, DLIST_L = 0x2E, DLIST_H,
    L0_CONFIG = 0x34, L1_CONFIG = 0x3C, L1_MAP, L1_TILE, L1_PAL,
    APU = 0x60,
};

#define TEXTMAP 0x1E000
#define FONT    0x1F000
#define DLIST   0x1F800
#define PAL_SKY 48

static sidplay sp;
static uint64_t t0;                                    // CPU cycle the song started at
static uint64_t call_c64;                              // C64 cycle the current call started at
static uint32_t longest;                               // longest play call this second, C64 cycles
static uint32_t play_cyc, draw_cyc;                    // core 0 cycles this second, waits excluded

// what the program has written to the APU, for the display
static struct {
    uint16_t freq;
    uint8_t wave, pw, vol, ctrl, ad, sr;
    bool trig;                                         // gate went on since the last frame
    float env;
    int stage;                                         // 0 off, 1 attack, 2 decay/sustain, 3 release
} voice[4];
static uint8_t sel, cut_l, cut_h, mode, route, master;

// ---- the program's register helpers, as a 65C02 program would have them

static void w(uint8_t r, uint8_t v) {
    bus_write(r, v);
}

static void vram_at(uint32_t a) {                      // data port 0 at a, stepping by 1
    w(ADDR0_L, (uint8_t)a);
    w(ADDR0_M, (uint8_t)(a >> 8));
    w(ADDR0_H, (uint8_t)(0x10 | ((a >> 16) & 1)));
}

static void colour(int i, int r, int g, int b) {
    uint16_t c = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    vram_at(VDP_PALETTE_ADDR + (uint32_t)i * 2);
    w(DATA0, (uint8_t)c);
    w(DATA0, (uint8_t)(c >> 8));
}

static void text(int col, int row, uint8_t c, const char *s) {
    vram_at(TEXTMAP + (uint32_t)(row * 64 + col) * 2);
    for (; *s; s++) {
        w(DATA0, (uint8_t)*s);
        w(DATA0, (uint8_t)(c << 4));                   // 1 bpp text: the colour in bits 12-15
    }
}

static void bar(int col, int row, uint8_t c, int width, int pixels) {   // width cells, filled pixels
    vram_at(TEXTMAP + (uint32_t)(row * 64 + col) * 2);
    for (int i = 0; i < width; i++) {
        int p = pixels - i * 8;
        w(DATA0, (uint8_t)(p >= 8 ? 8 : p > 0 ? p : 0));   // codes 1-8: 1-8 columns lit
        w(DATA0, (uint8_t)(c << 4));
    }
}

// numbers without printf, whose stack use would overrun core 0's scratch bank
static char *put_s(char *p, const char *s) {
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_u(char *p, uint32_t v, int width) {
    char d[10];
    int n = 0;
    do {
        d[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (width-- > n)
        *p++ = ' ';
    while (n)
        *p++ = d[--n];
    return p;
}

static char *pad(char *p, char *start, int width) {    // spaces to width, then the end
    while (p - start < width)
        *p++ = ' ';
    *p = 0;
    return p;
}

// ---- the tune's writes, at their time

static void on_apu(void *ctx, uint32_t cycle, uint8_t reg, uint8_t val) {
    (void)ctx;
    bus_wait_until(t0 + (call_c64 + cycle) * CPU_PER_SECOND / sp.clock);
    bus_write((uint8_t)(APU + reg), val);
    if (reg == 0) { sel = val & 3; return; }
    switch (reg) {
    case 1: voice[sel].freq = (uint16_t)((voice[sel].freq & 0xFF00) | val); break;
    case 2: voice[sel].freq = (uint16_t)((voice[sel].freq & 0x00FF) | val << 8); break;
    case 3: voice[sel].vol = val; break;
    case 5: voice[sel].wave = val; break;
    case 6: voice[sel].ad = val; break;
    case 7: voice[sel].sr = val; break;
    case 8:
        if ((val & 1) && !(voice[sel].ctrl & 1))
            voice[sel].trig = true;
        voice[sel].ctrl = val;
        break;
    case 0x0C: master = val; break;
    case 0x0D: voice[sel].pw = val; break;
    case 0x0E: cut_l = val; break;
    case 0x0F: cut_h = val; break;
    case 0x10: mode = val; break;
    case 0x11: route = val; break;
    }
}

static void start_song(int song) {
    t0 = bus_now();
    call_c64 = 0;
    memset(voice, 0, sizeof voice);
    sid_start(&sp, song);
}

// ---- the screen

static const uint16_t attack_ms[16] = { 2, 8, 16, 24, 38, 56, 68, 80, 100, 250, 500, 800, 1000, 3000,
                                        5000, 8000 };

static void envelopes(void) {                          // the APU's envelopes, followed a frame at a time
    const float dt = 1000.0f / 60.0f;
    for (int v = 0; v < 3; v++) {
        typeof(voice[0]) *x = &voice[v];
        if (x->trig) {
            x->stage = 1;
            x->trig = false;
        } else if (!(x->ctrl & 1) && x->stage && x->stage != 3) {
            x->stage = 3;
        }
        float sus = (float)(x->sr >> 4) / 15.0f;
        if (x->stage == 1) {
            x->env += dt / attack_ms[x->ad >> 4];
            if (x->env >= 1.0f) { x->env = 1.0f; x->stage = 2; }
        } else if (x->stage == 2) {
            x->env -= dt / (3.0f * attack_ms[x->ad & 15]);
            if (x->env < sus) x->env = sus;
        } else if (x->stage == 3) {
            x->env -= dt / (3.0f * attack_ms[x->sr & 15]);
            if (x->env <= 0.0f) { x->env = 0.0f; x->stage = 0; }
        }
    }
}

static char *note_name(char *p, uint16_t freq) {       // the APU frequency as the nearest note
    static const char *names[12] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };
    if (freq < 20)
        return put_s(p, "---");
    float hz = (float)freq * 22050.0f / 65536.0f;
    int m = (int)lrintf(69.0f + 12.0f * log2f(hz / 440.0f));
    if (m < 12 || m > 119)
        return put_s(p, "???");
    p = put_s(p, names[m % 12]);
    *p++ = (char)('0' + m / 12 - 1);
    return p;
}

static const uint8_t voice_colour[3] = { 3, 13, 10 };   // cyan, green, pink

static void draw(uint32_t frames) {
    char buf[48], *p;
    envelopes();
    uint32_t secs = frames / 60;
    p = put_s(buf, "TIME ");
    p = put_u(p, secs / 60, 2);
    *p++ = ':';
    *p++ = (char)('0' + secs % 60 / 10);
    *p++ = (char)('0' + secs % 10);
    pad(p, buf, 12);
    text(28, 8, 15, buf);
    for (int v = 0; v < 3; v++) {
        typeof(voice[0]) *x = &voice[v];
        int row = 11 + v * 3;
        p = put_s(buf, "VOICE ");
        *p++ = (char)('1' + v);
        p = put_s(p, "  ");
        p = note_name(p, x->vol ? x->freq : 0);
        static const char *waves[4] = { "PULSE", "TRI  ", "SAW  ", "NOISE" };
        p = put_s(p, "  ");
        p = put_s(p, x->vol ? waves[x->wave & 3] : "     ");
        p = put_s(p, (x->ctrl & 2) ? " SYNC" : "     ");
        p = put_s(p, (x->ctrl & 4) ? " RING" : "     ");
        p = put_s(p, (route & (1 << v)) ? " FILT" : "     ");
        pad(p, buf, 38);
        text(1, row, voice_colour[v], buf);
        bar(1, row + 1, voice_colour[v], 20, x->vol ? (int)(x->env * 160.0f) : 0);
        if ((x->wave & 3) == 0 && x->vol)               // the pulse width, as a second bar
            bar(23, row + 1, 11, 8, x->pw / 4);
        else
            bar(23, row + 1, 11, 8, 0);
    }
    uint32_t cut = cut_l | (uint32_t)(cut_h & 7) << 8;
    p = put_s(buf, "FILTER ");
    p = put_s(p, (mode & 1) ? "LP " : "   ");
    p = put_s(p, (mode & 2) ? "BP " : "   ");
    p = put_s(p, (mode & 4) ? "HP " : "   ");
    p = put_s(p, " RES ");
    p = put_u(p, mode >> 4, 2);
    p = put_s(p, "  CUT ");
    p = put_u(p, 30 + cut * 585 / 100, 5);
    p = put_s(p, " HZ");
    pad(p, buf, 38);
    text(1, 21, 7, buf);
    bar(1, 22, 7, 32, (int)(cut / 8));
}

static void draw_info(int song) {
    char buf[48], *p;
    p = put_s(buf, "SONG ");
    p = put_u(p, (uint32_t)song, 0);
    p = put_s(p, " OF ");
    p = put_u(p, sp.info.songs, 0);
    p = put_s(p, sp.info.ntsc ? "   NTSC " : "   PAL ");
    p = put_s(p, sp.info.mos8580 ? "8580 " : "6581 ");
    uint32_t centihz = (uint32_t)((uint64_t)sp.clock * 100 / sp.period);
    p = put_u(p, centihz / 100, 0);
    *p++ = '.';
    *p++ = (char)('0' + centihz / 10 % 10);
    p = put_s(p, " HZ");
    pad(p, buf, 38);
    text(1, 7, 15, buf);
}

static void setup(void) {
    for (int k = 0; k < 16; k++)                       // deep blue at the top to violet
        colour(PAL_SKY + k, 8 + k * 3, 6 + k, 40 + k * 3);
    vram_at(DLIST);                                    // a new backdrop every 15 lines
    for (int k = 0; k < 16; k++) {
        w(DATA0, (uint8_t)(k * 15)); w(DATA0, 0);
        w(DATA0, BORDER); w(DATA0, (uint8_t)(PAL_SKY + k));
    }
    w(DATA0, 0xFF); w(DATA0, 0xFF);
    w(DLIST_L, (uint8_t)(DLIST / 4)); w(DLIST_H, (uint8_t)(DLIST / 4 >> 8));
    vram_at(FONT + 8);                                 // codes 1-8: bars 1-8 pixels wide
    for (int c = 1; c <= 8; c++) {
        uint8_t row = (uint8_t)(0xFF << (8 - c));
        for (int y = 0; y < 8; y++)
            w(DATA0, y == 0 || y == 7 ? 0 : row);
    }
    for (int row = 0; row < 30; row++) {               // clear the visible 40 x 30 of the map
        vram_at(TEXTMAP + (uint32_t)row * 128);
        for (int i = 0; i < 40; i++) {
            w(DATA0, ' ');
            w(DATA0, 0);
        }
    }
    w(L0_CONFIG, 0x00);                                // layer 0 off
    w(L1_CONFIG, 0x10);                                // layer 1: 1 bpp text, 8x8, 64x32 map
    w(L1_MAP, TEXTMAP / 512);
    w(L1_TILE, FONT / 512);
    w(DC_CTRL, 0x15);                                  // display, layer 1, display list
}

// ---- core 1

void sidplayer_frame(uint32_t frame) {
    bus_frame(frame);
}

void sidplayer_line(int y, uint32_t *out) {
    bus_line(y);
    vdp_compose_line_x2(&console_vdp, y, out);
}

// ---- core 0: the program

void sidplayer_run(void) {
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;             // core 0's cycle counter, for the status
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    bool ok = sid_load(&sp, sid_tune, (uint32_t)(sid_tune_end - sid_tune), on_apu, NULL);
    bus_start();
    audio_bus_start(bus_now());                        // the tune's sample 0 is here
    setup();
    text(1, 1, 7, "SID PLAYER");
    text(1, 27, 12, "+ - 1-9 R OVER USB SERIAL: SONGS");
    if (!ok) {
        text(1, 3, 2, sp.error);
        for (;;) {
            bus_vsync_begin();
            bus_vsync_end();
        }
    }
    text(1, 3, 1, sp.info.name);
    text(1, 4, 15, sp.info.author);
    text(1, 5, 12, sp.info.released);
    int song = sp.info.start_song;
    start_song(song);
    draw_info(song);
    uint32_t frames = 0, second = 0;
    for (;;) {
        uint64_t next = t0 + sp.total * CPU_PER_SECOND / sp.clock;   // the next play call
        if (next < bus_next_vblank()) {
            bus_wait_until(next);
            call_c64 = sp.total;
            uint32_t c0 = m33_hw->dwt_cyccnt, i0 = bus_idle_cycles();
            sid_play(&sp);
            play_cyc += (m33_hw->dwt_cyccnt - c0) - (bus_idle_cycles() - i0);
            if (sp.now > longest)
                longest = sp.now;
            continue;
        }
        uint32_t c0 = m33_hw->dwt_cyccnt, i0 = bus_idle_cycles();
        draw(frames);                                  // a frame: the screen, then sleep to vblank
        draw_cyc += (m33_hw->dwt_cyccnt - c0) - (bus_idle_cycles() - i0);
        bus_vsync_begin();
        int c = getchar_timeout_us(0);                 // keys over USB serial, while asleep
        int to = song;
        if (c == '+' || c == '=' || c == 'n') to = song < sp.info.songs ? song + 1 : 1;
        else if (c == '-' || c == 'p') to = song > 1 ? song - 1 : sp.info.songs;
        else if (c >= '1' && c <= '9' && c - '0' <= sp.info.songs) to = c - '0';
        else if (c == 'r') to = -song;
        if (++second == 60) {
            static char line[320];
            char *p = put_s(line, "sid: song ");
            p = put_u(p, (uint32_t)song, 0);
            p = put_s(p, ", play call max ");
            p = put_u(p, longest, 0);
            p = put_s(p, " C64 cycles; ");
            p = put_u(p, dvi_late_lines(), 0);
            p = put_s(p, " late lines, ");
            p = put_u(p, hdmi_missed_lines(), 0);
            p = put_s(p, " lines without audio, ");
            p = put_u(p, audio_underruns(), 0);
            p = put_s(p, " underruns; core 0: tune ");
            p = put_u(p, play_cyc / 2520000, 0);       // percent of 252 MHz
            *p++ = '.';
            p = put_u(p, play_cyc / 252000 % 10, 0);
            p = put_s(p, "%, screen ");
            p = put_u(p, draw_cyc / 2520000, 0);
            *p++ = '.';
            p = put_u(p, draw_cyc / 252000 % 10, 0);
            p = put_s(p, "%, HDMI builder ");
            p = put_u(p, hdmi_build_cycles(), 0);
            p = put_s(p, " a line; core 1: mixer ");
            p = put_u(p, audio_cycles_per_sample(), 0);
            p = put_s(p, " a sample");
            play_cyc = draw_cyc = 0;
            *p = 0;
            stdio_puts_raw(line);
            second = 0;
            longest = 0;
        }
        bus_vsync_end();
        frames++;
        if (to != song) {
            song = to < 0 ? -to : to;
            start_song(song);
            draw_info(song);
            frames = 0;
        }
    }
}
