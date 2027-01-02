/* Debugger. See debugger.h. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "debugger.h"
#include "disasm.h"

extern const unsigned char font_8x8[1024];

#define COLS (DBG_W / 8)
#define ROWS (DBG_H / 8)

#define RGB(r, g, b) (uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))
#define C_BACK  RGB(12, 14, 28)
#define C_BAR   RGB(48, 56, 160)
#define C_TEXT  RGB(220, 224, 235)
#define C_DIM   RGB(120, 128, 160)
#define C_HEAD  RGB(255, 200, 90)
#define C_PC    RGB(255, 150, 60)
#define C_BP    RGB(255, 80, 80)
#define C_OK    RGB(110, 220, 120)

typedef uint16_t (*canvas)[DBG_W];

/* ---- drawing ---------------------------------------------------------------- */
static void fill(canvas c, int x, int y, int w, int h, uint16_t col)
{
    for (int j = y < 0 ? 0 : y; j < y + h && j < DBG_H; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < DBG_W; i++) c[j][i] = col;
}

static void text(canvas c, int col, int row, uint16_t colour, const char *fmt, ...)
{
    char s[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    if (row < 0 || row >= ROWS) return;
    for (const char *p = s; *p && col < COLS; p++, col++) {
        unsigned ch = (unsigned char)*p;
        if (ch >= 128) ch = '?';
        const unsigned char *g = &font_8x8[ch * 8];
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
                if (g[y] & (0x80 >> x)) c[row * 8 + y][col * 8 + x] = colour;
    }
}

static void heading(canvas c, int col, int row, const char *s)
{
    text(c, col, row, C_HEAD, "%s", s);
}

static uint16_t pal(machine *m, int i)
{
    const uint8_t *p = &m->vdp.vram[0x1FA00 + i * 2];
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* ---- control ------------------------------------------------------------------ */
void debugger_init(debugger *d)
{
    memset(d, 0, sizeof *d);
    d->follow = true;
    d->mem_addr = 0x0400;
    snprintf(d->status, sizeof d->status, "SPACE PAUSE  S STEP  N FRAME  K BREAKPOINT  TAB PAGE");
}

void debugger_attach(debugger *d, machine *m, bool on)
{
    (void)d;
    m->dbg_active = on;
    if (!on) m->dbg_steps = 0;
}

static uint8_t peek_cb(void *ctx, uint16_t a) { return machine_peek(ctx, a); }

static int typed_addr(debugger *d, uint16_t *out)
{
    if (!d->input_len) return 0;
    unsigned v = 0;
    for (int i = 0; i < d->input_len; i++) {
        char ch = d->input[i];
        v = v * 16 + (unsigned)(ch <= '9' ? ch - '0' : ch - 'A' + 10);
    }
    *out = (uint16_t)v;
    d->input_len = 0;
    return 1;
}

static void toggle_bp(debugger *d, machine *m, uint16_t a)
{
    for (int i = 0; i < m->dbg_nbp; i++) {
        if (m->dbg_bp[i] == a) {
            m->dbg_bp[i] = m->dbg_bp[--m->dbg_nbp];
            snprintf(d->status, sizeof d->status, "BREAKPOINT AT $%04X REMOVED", a);
            return;
        }
    }
    if (m->dbg_nbp == (int)(sizeof m->dbg_bp / sizeof m->dbg_bp[0])) {
        snprintf(d->status, sizeof d->status, "NO MORE BREAKPOINTS (16)");
        return;
    }
    m->dbg_bp[m->dbg_nbp++] = a;
    snprintf(d->status, sizeof d->status, "BREAKPOINT AT $%04X", a);
}

/* Executes one instruction (several frames may pass while the CPU waits). */
static void step(debugger *d, machine *m)
{
    m->dbg_steps = 1;
    m->dbg_skip_bp = true;
    for (int i = 0; i < 600 && m->dbg_steps; i++)
        if (!machine_run_frame(m)) break;
    m->dbg_steps = 0;
    d->paused = true;
    snprintf(d->status, sizeof d->status, "STEPPED TO $%04X", m->cpu.pc);
}

bool debugger_run_frame(debugger *d, machine *m)
{
    if (d->paused) return false;
    if (!machine_run_frame(m)) {
        d->paused = true;
        snprintf(d->status, sizeof d->status, "BREAKPOINT AT $%04X", m->cpu.pc);
    }
    return true;
}

void debugger_key(debugger *d, machine *m, int key)
{
    if (key >= 'a' && key <= 'z') key -= 32;
    uint16_t a;
    switch (key) {
    case ' ':
        d->paused = !d->paused;
        if (!d->paused) m->dbg_skip_bp = true;          /* leave the breakpoint we are on */
        snprintf(d->status, sizeof d->status, d->paused ? "PAUSED AT $%04X" : "RUNNING", m->cpu.pc);
        return;
    case 'S': step(d, m); return;
    case 'N':
        m->dbg_skip_bp = true;
        if (!machine_run_frame(m)) snprintf(d->status, sizeof d->status, "BREAKPOINT AT $%04X", m->cpu.pc);
        else snprintf(d->status, sizeof d->status, "FRAME DONE, PC $%04X", m->cpu.pc);
        d->paused = true;
        return;
    case 'K': toggle_bp(d, m, typed_addr(d, &a) ? a : m->cpu.pc); return;
    case 'X': m->dbg_nbp = 0; snprintf(d->status, sizeof d->status, "BREAKPOINTS CLEARED"); return;
    case 'G':
        if (!typed_addr(d, &a)) return;
        if (d->page == DBG_PAGE_MEM) d->mem_addr = (uint16_t)(a & 0xFFF0);
        else { d->dis_addr = a; d->follow = false; d->page = DBG_PAGE_CPU; }
        return;
    case 'P': d->follow = true; return;
    case 'R': if (typed_addr(d, &a)) d->mem_rom_bank = (uint8_t)a; return;
    case 'M': if (typed_addr(d, &a)) d->mem_ram_bank = (uint8_t)(a % RAM_BANKS); return;
    case DBG_KEY_TAB: d->page = (d->page + 1) % DBG_PAGES; return;
    case DBG_KEY_F1: case DBG_KEY_F2: case DBG_KEY_F3: case DBG_KEY_F4: d->page = key - DBG_KEY_F1; return;
    case DBG_KEY_BACKSPACE: if (d->input_len) d->input_len--; return;
    case DBG_KEY_ESC: d->input_len = 0; return;
    case DBG_KEY_UP: d->mem_addr -= 16; if (!d->follow) d->dis_addr--; return;
    case DBG_KEY_DOWN: d->mem_addr += 16; if (!d->follow) d->dis_addr++; return;
    case DBG_KEY_PGUP: d->mem_addr -= 16 * 32; return;
    case DBG_KEY_PGDN: d->mem_addr += 16 * 32; return;
    default: break;
    }
    bool hex = (key >= '0' && key <= '9') || (key >= 'A' && key <= 'F');
    if (hex && d->input_len < 4) d->input[d->input_len++] = (char)key;
}

/* ---- pages ------------------------------------------------------------------------ */
static void page_cpu(debugger *d, machine *m, canvas c)
{
    cpu65c02 *cpu = &m->cpu;
    heading(c, 1, 3, "REGISTERS");
    text(c, 1, 4, C_TEXT, "PC %04X  A %02X  X %02X  Y %02X  S %02X", cpu->pc, cpu->a, cpu->x, cpu->y, cpu->s);
    char fl[9];
    for (int i = 0; i < 8; i++) fl[i] = (cpu->p & (0x80 >> i)) ? "NV-BDIZC"[i] : '.';
    fl[8] = 0;
    text(c, 1, 5, C_TEXT, "P  %02X %s", cpu->p, fl);
    text(c, 1, 6, C_TEXT, "ROM BANK %3d  RAM BANK %3d", m->rom_sel, m->ram_sel);
    text(c, 1, 7, C_DIM, "%s%s", cpu->waiting ? "WAITING (WAI) " : "", cpu->stopped ? "STOPPED (STP)" : "");
    int dl = (int)((m->now - m->frame_base) / CYCLES_PER_DVI_LINE);
    text(c, 1, 8, C_TEXT, "CYCLE %llu  FRAME %d  LINE %d", (unsigned long long)m->now, m->frame, dl / 2);
    text(c, 1, 9, C_TEXT, "IRQ STATUS %02X  ENABLE %02X  LINE %s", m->irq_status, m->irq_enable, cpu->irq_line ? "LOW" : "HIGH");

    heading(c, 1, 11, "DISASSEMBLY");
    if (d->follow) d->dis_addr = cpu->pc;
    uint16_t a = d->dis_addr;
    for (int r = 0; r < 26; r++) {
        char ins[32];
        int len = disasm(a, peek_cb, m, ins, sizeof ins);
        bool bp = false;
        for (int i = 0; i < m->dbg_nbp; i++) if (m->dbg_bp[i] == a) bp = true;
        uint16_t col = a == cpu->pc ? C_PC : C_TEXT;
        char bytes[12] = "";
        for (int i = 0; i < len; i++) snprintf(bytes + i * 3, sizeof bytes - (size_t)i * 3, "%02X ", machine_peek(m, (uint16_t)(a + i)));
        text(c, 1, 12 + r, bp ? C_BP : C_DIM, "%c", bp ? '*' : ' ');
        text(c, 2, 12 + r, col, "%c%04X  %-9s %s", a == cpu->pc ? '>' : ' ', a, bytes, ins);
        a = (uint16_t)(a + len);
    }

    heading(c, 46, 3, "STACK");
    for (int r = 0; r < 16; r++) {
        int s = cpu->s + 1 + r;
        if (s > 0xFF) break;
        text(c, 46, 4 + r, C_TEXT, "01%02X  %02X", s, m->ram[0x100 + s]);
    }

    heading(c, 60, 3, "BREAKPOINTS");
    if (!m->dbg_nbp) text(c, 60, 4, C_DIM, "NONE");
    for (int i = 0; i < m->dbg_nbp; i++) text(c, 60, 4 + i, C_BP, "$%04X", m->dbg_bp[i]);

    heading(c, 46, 22, "LAST FRAME (CYCLES)");
    static const char *names[4] = { "CPU", "WAITING", "BLITTER", "MXU" };
    for (int i = 0; i < 4; i++) {
        uint64_t v = m->prof_last[i];
        int pct = (int)(v * 100 / CYCLES_PER_FRAME);
        text(c, 46, 23 + i, C_TEXT, "%-8s %6llu %3d%%", names[i], (unsigned long long)v, pct);
        int w = pct > 100 ? 100 : pct;      /* bar to the right, 80 px = a whole frame */
        fill(c, 66 * 8, (23 + i) * 8 + 1, w * 8 / 10, 6, i == 0 ? C_OK : i == 1 ? C_DIM : C_HEAD);
    }
}

static uint8_t mem_peek(debugger *d, machine *m, uint16_t a, bool *io)
{
    *io = a >= 0x9F00 && a < 0xA000;
    if (*io) return 0;
    if (a >= 0xA000 && a < 0xC000) return m->ram_bank[d->mem_ram_bank][a - 0xA000];
    if (a >= 0xC000) {
        int bank = a >= 0xFFFA ? 0 : d->mem_rom_bank;
        return (bank < ROM_BANKS && m->rom[bank]) ? m->rom[bank][a - 0xC000] : 0xFF;
    }
    if (a < 2) return a ? m->rom_sel : m->ram_sel;
    return m->ram[a];
}

static void page_mem(debugger *d, machine *m, canvas c)
{
    text(c, 1, 3, C_HEAD, "MEMORY   $A000 WINDOW: RAM BANK %d (M)   $C000 WINDOW: ROM BANK %d (R)",
         d->mem_ram_bank, d->mem_rom_bank);
    for (int r = 0; r < 48; r++) {
        uint16_t a = (uint16_t)(d->mem_addr + r * 16);
        char hexs[64] = "", chars[20] = "";
        for (int i = 0; i < 16; i++) {
            bool io;
            uint8_t v = mem_peek(d, m, (uint16_t)(a + i), &io);
            snprintf(hexs + i * 3, sizeof hexs - (size_t)i * 3, io ? "-- " : "%02X ", v);
            chars[i] = io ? ' ' : (v >= 32 && v < 127 ? (char)v : '.');
        }
        chars[16] = 0;
        text(c, 1, 5 + r, C_TEXT, "%04X  %s %s", a, hexs, chars);
    }
}

static void page_video(machine *m, canvas c)
{
    vdp *v = &m->vdp;
    heading(c, 1, 3, "VDP");
    text(c, 1, 4, C_TEXT, "DC_CTRL %02X  BORDER %02X  LINE_CMP %d  DLIST $%05X  SPRITES IN USE %d", v->dc_ctrl,
         v->border, v->line_cmp, v->dlist_base * 4, (v->dc_ctrl >> 5) ? (v->dc_ctrl >> 5) * 16 : 128);
    text(c, 1, 5, C_TEXT, "ADDR0 $%05X  ADDR1 $%05X", v->addr[0], v->addr[1]);
    for (int i = 0; i < 2; i++) {
        vdp_layer *l = &v->layer[i];
        int bpp = 1 << ((l->config >> 1) & 3);
        if (l->config & 1)
            text(c, 1, 7 + i, C_TEXT, "L%d BITMAP %dBPP  BASE $%05X  PAL %d%s%s", i, bpp, l->tile_base * 512, l->pal_ofs,
                 (l->scroll_x & 0x8000) ? "  HI-RES" : "", (v->dc_ctrl & (2 << i)) ? "" : "  (OFF)");
        else
            text(c, 1, 7 + i, C_TEXT, "L%d TILES %dBPP %dX%d MAP %dX%d  MAP $%05X TILES $%05X  SCROLL %d,%d%s%s", i, bpp,
                 (l->config & 8) ? 16 : 8, (l->config & 8) ? 16 : 8, 32 << ((l->config >> 4) & 3),
                 32 << ((l->config >> 6) & 3), l->map_base * 512, l->tile_base * 512, l->scroll_x & 0x0FFF, l->scroll_y,
                 (l->scroll_x & 0x8000) ? "  HI-RES" : "", (v->dc_ctrl & (2 << i)) ? "" : "  (OFF)");
    }

    heading(c, 1, 10, "PALETTE");
    for (int i = 0; i < 256; i++) fill(c, 8 + (i % 16) * 12, 88 + (i / 16) * 8, 11, 7, pal(m, i));

    heading(c, 28, 10, "SPRITES (ACTIVE)");
    int row = 11;
    for (int i = 0; i < 128 && row < 34; i++) {
        const uint8_t *a = &v->vram[0x1FC00 + i * 8];
        int depth = (a[6] >> 2) & 3;
        if (!depth) continue;
        int x = (a[2] | (a[3] << 8)) & 0x3FF; if (x & 0x200) x -= 0x400;
        int y = (a[4] | (a[5] << 8)) & 0x3FF; if (y & 0x200) y -= 0x400;
        text(c, 28, row++, C_TEXT, "%3d  X%4d Y%4d  %2dX%-2d %dBPP  $%05X  D%d", i, x, y, 8 << (a[7] & 3),
             8 << ((a[7] >> 2) & 3), (a[1] & 0x80) ? 8 : 4, ((a[0] | (a[1] << 8)) & 0xFFF) * 32, depth);
    }
    if (row == 11) text(c, 28, 11, C_DIM, "NONE");

    /* the current frame, half size */
    heading(c, 1, 36, "SCREEN");
    for (int y = 0; y < SCREEN_H / 2; y++)
        for (int x = 0; x < SCREEN_W / 2; x++) c[37 * 8 + y][8 + x] = m->fb[y * 2][x * 4];

    /* tiles of layer 1 (the text layer at boot) */
    vdp_layer *l = &v->layer[1];
    int bpp = 1 << ((l->config >> 1) & 3);
    heading(c, 24, 36, "LAYER 1 TILES 0-255");
    uint32_t base = (uint32_t)l->tile_base * 512;
    for (int t = 0; t < 256; t++)
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) {
                uint32_t bit = (uint32_t)(y * 8 + x) * (uint32_t)bpp;
                uint8_t b = v->vram[(base + (uint32_t)t * (uint32_t)(8 * bpp) + (bit >> 3)) & (VRAM_SIZE - 1)];
                uint8_t p = (uint8_t)((b >> (8 - bpp - (bit & 7))) & ((1 << bpp) - 1));
                c[37 * 8 + (t / 32) * 9 + y][24 * 8 + (t % 32) * 9 + x] = p ? (bpp == 1 ? C_TEXT : pal(m, p)) : C_BACK;
            }
}

static void page_chips(machine *m, canvas c)
{
    blitter *b = &m->blit;
    static const char *ops[] = { "COPY", "FILL", "KEY", "DMA", "LINE", "TRI", "?", "?" };
    heading(c, 1, 3, "BLITTER");
    text(c, 1, 4, C_TEXT, "%s  JOBS %d  OP %s  FORMAT %02X", b->count ? "BUSY" : "IDLE", b->count, ops[b->reg[0x11] & 7], b->reg[0x10]);
    text(c, 1, 5, C_TEXT, "SRC $%06X DST $%06X  %dX%d  STRIDES %d/%d", b->reg[0] | (b->reg[1] << 8) | (b->reg[2] << 16),
         b->reg[3] | (b->reg[4] << 8) | (b->reg[5] << 16), b->reg[6] | (b->reg[7] << 8), b->reg[8] | (b->reg[9] << 8),
         b->reg[10] | (b->reg[11] << 8), b->reg[12] | (b->reg[13] << 8));

    heading(c, 1, 7, "APU");
    static const char *waves[] = { "PULSE", "TRI", "SAW", "NOISE" };
    static const char *stages[] = { "OFF", "ATTACK", "DECAY", "SUSTAIN", "RELEASE" };
    for (int i = 0; i < 4; i++) {
        apu_voice *v = &m->apu.v[i];
        text(c, 1, 8 + i, C_TEXT, "V%d %-5s FREQ %5d %7.1f HZ  VOL %2d  %-7s %s", i, waves[v->wave & 3], v->freq,
             v->freq * 22050.0 / 65536.0, v->volume, stages[v->env_stage], (v->ctrl & 1) ? "GATE" : "");
    }
    for (int i = 4; i < 6; i++) {
        apu_voice *v = &m->apu.v[i];
        text(c, 1, 8 + i, C_TEXT, "V%d PCM  RATE %3d  FIFO %4d  VOL %2d%s", i, v->pcm_rate, v->fifo_count, v->volume,
             (v->pcm_ctrl & 2) ? "  LOOP" : "");
    }
    text(c, 1, 14, C_TEXT, "MASTER %d", m->apu.master_vol);

    mxu *x = &m->mxu;
    static const char *fmts[] = { "INT16", "INT32", "FIX16", "FLOAT" };
    heading(c, 1, 16, "MXU");
    text(c, 1, 17, C_TEXT, "A %08X  B %08X  C %08X  R %08X", x->a, x->b, x->c, x->r);
    text(c, 1, 18, C_TEXT, "FMT %s  STATUS %02X  BATCH %s  VCOUNT %d", fmts[x->fmt & 3], x->status,
         x->batch_busy ? "BUSY" : "IDLE", x->vcount);

    heading(c, 1, 20, "SYSTEM");
    text(c, 1, 21, C_TEXT, "TIMER0 %5d  TIMER1 %5d  CTRL %02X", m->timer_reload[0], m->timer_reload[1], m->timer_ctrl);
    text(c, 1, 22, C_TEXT, "IRQ STATUS %02X ENABLE %02X", m->irq_status, m->irq_enable);

    heading(c, 1, 24, "INPUT");
    text(c, 1, 25, C_TEXT, "PAD1 %03X  PAD2 %03X  JOY_CTRL %02X  KEYS QUEUED %d", m->in.pad[0], m->in.pad[1],
         m->in.joy_ctrl, m->in.kcount);
    text(c, 1, 26, C_TEXT, "MOUSE %d,%d  BUTTONS %d", m->in.mx, m->in.my, m->in.mbuttons);

    modem *md = &m->mdm;
    heading(c, 1, 28, "MODEM");
    text(c, 1, 29, C_TEXT, "%s  %s  RX %d  TX %d  NETWORK %s", md->command_mode ? "COMMAND" : "DATA",
         md->carrier ? "CARRIER" : md->dialling ? "DIALLING" : "NO CARRIER", md->rx_count, md->tx_count,
         md->allowed ? "ALLOWED" : "DENIED");

    heading(c, 1, 31, "STORAGE");
    text(c, 1, 32, C_TEXT, "STATUS %02X  ADDR $%04X  LEN %d  BANK %d  HANDLE %d", m->st.status, m->st.addr, m->st.len,
         m->st.bank, m->st.handle);
}

void debugger_draw(debugger *d, machine *m, uint16_t buf[DBG_H][DBG_W])
{
    canvas c = buf;
    fill(c, 0, 0, DBG_W, DBG_H, C_BACK);
    fill(c, 0, 0, DBG_W, 10, C_BAR);
    static const char *tabs[DBG_PAGES] = { "F1 CPU", "F2 MEMORY", "F3 VIDEO", "F4 CHIPS" };
    int col = 1;
    for (int i = 0; i < DBG_PAGES; i++) {
        text(c, col, 0, i == d->page ? C_HEAD : C_DIM, "%s", tabs[i]);
        col += (int)strlen(tabs[i]) + 3;
    }
    text(c, COLS - 9, 0, d->paused ? C_PC : C_OK, "%s", d->paused ? " PAUSED" : "RUNNING");

    switch (d->page) {
    case DBG_PAGE_CPU: page_cpu(d, m, c); break;
    case DBG_PAGE_MEM: page_mem(d, m, c); break;
    case DBG_PAGE_VIDEO: page_video(m, c); break;
    default: page_chips(m, c); break;
    }

    fill(c, 0, DBG_H - 16, DBG_W, 16, C_BAR);
    text(c, 1, ROWS - 2, C_TEXT, "%s", d->status);
    text(c, 1, ROWS - 1, C_DIM, "ADDR: %.*s_   G GO  K BREAK  X CLEAR  P FOLLOW PC  R/M BANKS  S STEP  N FRAME",
         d->input_len, d->input);
}
