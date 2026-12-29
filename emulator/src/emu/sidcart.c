/* SID personality: a .sid file run as a cart. The tune's own 6502 code runs on its own copy of the
 * CPU core against a 64 KB C64 (sidplay.c), and each SID write it makes comes out as APU writes at
 * its moment on the C64's clock, rescaled to the console's. The machine's 65C02 is halted, and the
 * line hook does the work: at each line it runs the play calls due before the line ends, setting
 * the machine's clock to each write's moment, so the APU hears them in time, in the emulator and on
 * the console alike. In the vertical blank it reads pad 1 (left and right change the song, A or
 * Start restarts it) and redraws the screen: the text layer over a display-list gradient, with bar
 * glyphs of its own in the font's blank codes, all written through the VDP's data port as a cart
 * would. (firmware/src/sidplayer.c is the same player as a firmware build of its own.) */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "sidcart.h"
#include "sidplay.h"

extern const unsigned char font_8x8[1024];
extern const unsigned char palette_rgb565[512];   /* RGB565, little-endian */

/* I/O registers, by the low byte of $9Fxx */
enum {
    ADDR0_L = 0x20, ADDR0_M, ADDR0_H, DATA0, DC_CTRL = 0x28, BORDER, DLIST_L = 0x2E, DLIST_H,
    L0_CONFIG = 0x34, L1_CONFIG = 0x3C, L1_MAP, L1_TILE, L1_PAL, APU = 0x60,
};

#define TEXTMAP 0x1E000
#define FONT    0x1F000
#define DLIST   0x1F800
#define PALETTE 0x1FA00
#define PAL_SKY 48

typedef struct {
    uint16_t freq;
    uint8_t wave, pw, vol, ctrl, ad, sr;
    bool trig;                      /* gate went on since the last frame */
    float env;
    int stage;                      /* 0 off, 1 attack, 2 decay/sustain, 3 release */
} sid_voice;

struct sidcart {
    machine *m;
    sidplay sp;
    bool ok;
    int song;
    uint64_t t0;                    /* machine cycle the song started at */
    uint64_t call_c64;              /* C64 cycle the current call started at */
    uint32_t frames;                /* since the song started */
    uint16_t pad_prev;
    sid_voice voice[4];             /* what the tune has written to the APU, for the display */
    uint8_t sel, cut_l, cut_h, mode, route;
};

size_t sidcart_size(void) { return sizeof(sidcart); }

/* ---- the registers, as a 65C02 program would write them */

/* Each write takes a 65C02's STA: on the console, writes all at one moment would fill the queue
 * to the video core, which can't take them before the CPU's clock moves past that moment */
#define WRITE_CYCLES 4

static void w(sidcart *c, uint8_t r, uint8_t v)
{
    machine_io_write_internal(c->m, r, v);
    c->m->now += WRITE_CYCLES;
}

static void vram_at(sidcart *c, uint32_t a)       /* data port 0 at a, stepping by 1 */
{
    w(c, ADDR0_L, (uint8_t)a);
    w(c, ADDR0_M, (uint8_t)(a >> 8));
    w(c, ADDR0_H, (uint8_t)(0x10 | ((a >> 16) & 1)));
}

static void colour(sidcart *c, int i, int r, int g, int b)
{
    uint16_t v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    vram_at(c, PALETTE + (uint32_t)i * 2);
    w(c, DATA0, (uint8_t)v);
    w(c, DATA0, (uint8_t)(v >> 8));
}

static void text(sidcart *c, int col, int row, uint8_t colour_, const char *s)
{
    vram_at(c, TEXTMAP + (uint32_t)(row * 64 + col) * 2);
    for (; *s; s++) {
        w(c, DATA0, (uint8_t)*s);
        w(c, DATA0, (uint8_t)(colour_ << 4));      /* 1 bpp text: the colour in bits 12-15 */
    }
}

static void bar(sidcart *c, int col, int row, uint8_t colour_, int width, int pixels)
{
    vram_at(c, TEXTMAP + (uint32_t)(row * 64 + col) * 2);
    for (int i = 0; i < width; i++) {
        int p = pixels - i * 8;
        w(c, DATA0, (uint8_t)(p >= 8 ? 8 : p > 0 ? p : 0));   /* codes 1-8: 1-8 columns lit */
        w(c, DATA0, (uint8_t)(colour_ << 4));
    }
}

/* ---- the tune's writes, at their time */

static void on_apu(void *ctx, uint32_t cycle, uint8_t reg, uint8_t val)
{
    sidcart *c = ctx;
    machine *m = c->m;
    uint64_t t = c->t0 + (c->call_c64 + cycle) * CYCLES_PER_SECOND / c->sp.clock;
    if (t > m->now) m->now = t;
    machine_io_write_internal(m, (uint8_t)(APU + reg), val);
    if (reg == 0) { c->sel = val & 3; return; }
    switch (reg) {
    case 1: c->voice[c->sel].freq = (uint16_t)((c->voice[c->sel].freq & 0xFF00) | val); break;
    case 2: c->voice[c->sel].freq = (uint16_t)((c->voice[c->sel].freq & 0x00FF) | val << 8); break;
    case 3: c->voice[c->sel].vol = val; break;
    case 5: c->voice[c->sel].wave = val; break;
    case 6: c->voice[c->sel].ad = val; break;
    case 7: c->voice[c->sel].sr = val; break;
    case 8:
        if ((val & 1) && !(c->voice[c->sel].ctrl & 1)) c->voice[c->sel].trig = true;
        c->voice[c->sel].ctrl = val;
        break;
    case 0x0D: c->voice[c->sel].pw = val; break;
    case 0x0E: c->cut_l = val; break;
    case 0x0F: c->cut_h = val; break;
    case 0x10: c->mode = val; break;
    case 0x11: c->route = val; break;
    }
}

/* ---- the screen */

static const uint16_t attack_ms[16] = { 2, 8, 16, 24, 38, 56, 68, 80, 100, 250, 500, 800, 1000, 3000,
                                        5000, 8000 };

static void envelopes(sidcart *c)                 /* the APU's envelopes, followed a frame at a time */
{
    const float dt = 1000.0f / 60.0f;
    for (int v = 0; v < 3; v++) {
        sid_voice *x = &c->voice[v];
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

static void note_name(char *p, uint16_t freq)     /* the APU frequency as the nearest note */
{
    static const char *names[12] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };
    if (freq < 20) { strcpy(p, "---"); return; }
    float hz = (float)freq * 22050.0f / 65536.0f;
    int n = (int)(69.0f + 12.0f * log2f(hz / 440.0f) + 100.5f) - 100;   /* rounded (lrintf would cost the console RAM) */
    if (n < 12 || n > 119) { strcpy(p, "???"); return; }
    snprintf(p, 4, "%s%d", names[n % 12], n / 12 - 1);
}

static const uint8_t voice_colour[3] = { 3, 13, 10 };   /* cyan, green, pink */

static void draw(sidcart *c)
{
    char buf[48], note[4];
    envelopes(c);
    uint32_t secs = c->frames / 60;
    snprintf(buf, sizeof buf, "TIME %2lu:%02lu", (unsigned long)(secs / 60), (unsigned long)(secs % 60));
    text(c, 28, 8, 15, buf);
    static const char *waves[4] = { "PULSE", "TRI  ", "SAW  ", "NOISE" };
    for (int v = 0; v < 3; v++) {
        sid_voice *x = &c->voice[v];
        int row = 11 + v * 3;
        note_name(note, x->vol ? x->freq : 0);
        snprintf(buf, sizeof buf, "VOICE %d  %s  %s%s%s%s", v + 1, note, x->vol ? waves[x->wave & 3] : "     ",
                 (x->ctrl & 2) ? " SYNC" : "     ", (x->ctrl & 4) ? " RING" : "     ",
                 (c->route & (1 << v)) ? " FILT" : "     ");
        text(c, 1, row, voice_colour[v], buf);
        bar(c, 1, row + 1, voice_colour[v], 20, x->vol ? (int)(x->env * 160.0f) : 0);
        bar(c, 23, row + 1, 11, 8, (x->wave & 3) == 0 && x->vol ? x->pw / 4 : 0);   /* pulse width */
    }
    uint32_t cut = c->cut_l | (uint32_t)(c->cut_h & 7) << 8;
    snprintf(buf, sizeof buf, "FILTER %s%s%s RES %2d  CUT %5lu HZ   ", (c->mode & 1) ? "LP " : "   ",
             (c->mode & 2) ? "BP " : "   ", (c->mode & 4) ? "HP " : "   ", c->mode >> 4,
             (unsigned long)(30 + cut * 585 / 100));
    text(c, 1, 21, 7, buf);
    bar(c, 1, 22, 7, 32, (int)(cut / 8));
}

static void draw_info(sidcart *c)
{
    char buf[48];
    uint32_t centihz = (uint32_t)((uint64_t)c->sp.clock * 100 / c->sp.period);
    snprintf(buf, sizeof buf, "SONG %d OF %d   %s %s %lu.%lu HZ      ", c->song, c->sp.info.songs,
             c->sp.info.ntsc ? "NTSC" : "PAL", c->sp.info.mos8580 ? "8580" : "6581",
             (unsigned long)(centihz / 100), (unsigned long)(centihz / 10 % 10));
    text(c, 1, 7, 15, buf);
}

static void setup(sidcart *c)
{
    vram_at(c, PALETTE);                           /* the console's palette and font: the kernal */
    for (int i = 0; i < 512; i++)                  /* that would load them doesn't run */
        w(c, DATA0, palette_rgb565[i]);
    for (int k = 0; k < 16; k++)                   /* deep blue at the top to violet */
        colour(c, PAL_SKY + k, 8 + k * 3, 6 + k, 40 + k * 3);
    vram_at(c, FONT);
    for (int i = 0; i < 1024; i++) {               /* codes 1-8: bars 1-8 pixels wide */
        int code = i / 8, y = i % 8;
        uint8_t row = code >= 1 && code <= 8 ? (y == 0 || y == 7 ? 0 : (uint8_t)(0xFF << (8 - code))) : font_8x8[i];
        w(c, DATA0, row);
    }
    vram_at(c, DLIST);                             /* a new backdrop every 15 lines */
    for (int k = 0; k < 16; k++) {
        w(c, DATA0, (uint8_t)(k * 15)); w(c, DATA0, 0);
        w(c, DATA0, BORDER); w(c, DATA0, (uint8_t)(PAL_SKY + k));
    }
    w(c, DATA0, 0xFF); w(c, DATA0, 0xFF);
    for (int row = 0; row < 30; row++) {           /* the visible 40 x 30 of the map, empty */
        vram_at(c, TEXTMAP + (uint32_t)row * 128);
        for (int i = 0; i < 40; i++) {
            w(c, DATA0, ' ');
            w(c, DATA0, 0);
        }
    }
    w(c, DLIST_L, (uint8_t)(DLIST / 4)); w(c, DLIST_H, (uint8_t)(DLIST / 4 >> 8));
    w(c, L0_CONFIG, 0x00);                         /* layer 0 off */
    w(c, L1_CONFIG, 0x10);                         /* layer 1: 1 bpp text, 8x8, 64x32 map */
    w(c, L1_MAP, TEXTMAP / 512);
    w(c, L1_TILE, FONT / 512);
    w(c, L1_PAL, 0);
    w(c, DC_CTRL, 0x15);                           /* display, layer 1, display list */
}

static void start_song(sidcart *c, int song)
{
    c->song = song;
    c->t0 = c->m->now;
    c->call_c64 = 0;
    c->frames = 0;
    memset(c->voice, 0, sizeof c->voice);
    c->route = c->mode = c->cut_l = c->cut_h = 0;
    sid_start(&c->sp, song);
    draw_info(c);
}

static void frame(sidcart *c)                     /* in the vertical blank */
{
    uint16_t pad = c->m->in.pad[0], down = (uint16_t)(pad & ~c->pad_prev);
    c->pad_prev = pad;
    if (!c->ok) return;
    int songs = c->sp.info.songs, to = 0;
    if (down & (PAD_RIGHT | PAD_UP)) to = c->song < songs ? c->song + 1 : 1;
    else if (down & (PAD_LEFT | PAD_DOWN)) to = c->song > 1 ? c->song - 1 : songs;
    else if (down & (PAD_A | PAD_START)) to = c->song;
    if (to) start_song(c, to);
    draw(c);
    c->frames++;
}

static void line_hook(machine *m, void *ctx, int dvi_line, uint64_t line_end)
{
    sidcart *c = ctx;
    if (c->ok) {
        for (;;) {                                 /* the play calls due before the line ends */
            uint64_t next = c->t0 + c->sp.total * CYCLES_PER_SECOND / c->sp.clock;
            if (next >= line_end) break;
            if (next > m->now) m->now = next;
            c->call_c64 = c->sp.total;
            sid_play(&c->sp);
        }
    }
    if (dvi_line == VBLANK_DVI_LINE) frame(c);
}

void sidcart_paused(sidcart *c, uint64_t cycles)
{
    if (c) c->t0 += cycles;
}

const char *sidcart_title(const uint8_t *d, uint32_t len, char out[33])
{
    if (len < 0x76 || (memcmp(d, "PSID", 4) && memcmp(d, "RSID", 4))) return NULL;
    memcpy(out, d + 0x16, 32);
    out[32] = 0;
    return out;
}

sidcart *sidcart_start(machine *m, void *mem, const uint8_t *psid, uint32_t len)
{
    sidcart *c = mem;
    memset(c, 0, sizeof *c);
    c->m = m;
    m->cpu.stopped = true;                         /* no 65C02 in this personality */
    setup(c);
    text(c, 1, 1, 7, "SID PLAYER");
    text(c, 1, 27, 12, "LEFT RIGHT: SONG   A: AGAIN");
    c->ok = sid_load(&c->sp, psid, len, on_apu, c);
    if (!c->ok) {
        text(c, 1, 3, 2, c->sp.error ? c->sp.error : "NOT A PSID FILE");
    } else {
        text(c, 1, 3, 1, c->sp.info.name);
        text(c, 1, 4, 15, c->sp.info.author);
        text(c, 1, 5, 12, c->sp.info.released);
        start_song(c, c->sp.info.start_song);
    }
    m->line_hook = line_hook;
    m->frame_hook_ctx = c;
    return c;
}

void sidcart_stop(sidcart *c)
{
    if (!c) return;
    if (c->m->frame_hook_ctx == c) { c->m->line_hook = NULL; c->m->frame_hook_ctx = NULL; }
}
