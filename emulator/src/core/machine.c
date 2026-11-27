/* Memory map, I/O page dispatch, system block, input, storage mailbox and
 * the frame loop. Chips live in vdp.c, blitter.c, apu.c and mxu.c. */
#include <stdlib.h>
#include <string.h>
#include "machine.h"

/* ---- IRQ ---------------------------------------------------------------- */
void machine_update_irq(machine *m)
{
    m->cpu.irq_line = (m->irq_status & m->irq_enable) != 0;
}

void machine_raise_irq(machine *m, uint8_t bits)
{
    m->irq_status |= bits;
    machine_update_irq(m);
}

/* ---- timers ------------------------------------------------------------- */
static uint64_t timer_period(machine *m, int t)
{
    uint32_t reload = m->timer_reload[t] ? m->timer_reload[t] : 0x10000;
    return (uint64_t)reload * 8;            /* counts CPU cycles / 8 */
}

static void timers_update(machine *m)
{
    for (int t = 0; t < 2; t++) {
        while ((m->timer_ctrl & (1 << t)) && m->timer_fire[t] <= m->now) {
            m->timer_ctrl |= (uint8_t)(0x10 << t);
            machine_raise_irq(m, IRQ_TIMER);
            if (m->timer_ctrl & (4 << t)) {          /* one-shot: stop */
                m->timer_ctrl &= (uint8_t)~(1 << t);
            } else {
                m->timer_fire[t] += timer_period(m, t);
            }
        }
    }
}

static void timer_ctrl_write(machine *m, uint8_t v)
{
    uint8_t old = m->timer_ctrl;
    /* bits 4-5 are write-1-to-clear fired flags */
    uint8_t fired = (uint8_t)(old & 0x30 & ~(v & 0x30));
    m->timer_ctrl = (uint8_t)((v & 0x0F) | fired);
    for (int t = 0; t < 2; t++)
        if ((v & (1 << t)) && !(old & (1 << t)))
            m->timer_fire[t] = m->now + timer_period(m, t);
    if (!(m->timer_ctrl & 0x30)) {
        m->irq_status &= (uint8_t)~IRQ_TIMER;
        machine_update_irq(m);
    }
}

/* ---- system block $9F00-$9F0F -------------------------------------------- */
static uint8_t sys_read(machine *m, uint8_t r)
{
    switch (r) {
    case 0x0: return m->irq_status;
    case 0x1: return m->irq_enable;
    case 0x2: return (uint8_t)m->timer_reload[0];
    case 0x3: return (uint8_t)(m->timer_reload[0] >> 8);
    case 0x4: return (uint8_t)m->timer_reload[1];
    case 0x5: return (uint8_t)(m->timer_reload[1] >> 8);
    case 0x6: return m->timer_ctrl;
    case 0x7: return m->frame;
    case 0x8: m->cycles_latch = (uint32_t)m->now; return (uint8_t)m->cycles_latch;
    case 0x9: return (uint8_t)(m->cycles_latch >> 8);
    case 0xA: return (uint8_t)(m->cycles_latch >> 16);
    case 0xB: return (uint8_t)(m->cycles_latch >> 24);
    case 0xC: return 0x00;                  /* personality 0 = 6502, spec v0 */
    case 0xD:                               /* xorshift32, deterministic */
        m->rng ^= m->rng << 13; m->rng ^= m->rng >> 17; m->rng ^= m->rng << 5;
        return (uint8_t)m->rng;
    default: return 0;
    }
}

static void sys_write(machine *m, uint8_t r, uint8_t v)
{
    switch (r) {
    case 0x0:
        m->irq_status &= (uint8_t)~v;
        if (v & IRQ_TIMER) m->timer_ctrl &= (uint8_t)~0x30;
        machine_update_irq(m);
        break;
    case 0x1: m->irq_enable = v; machine_update_irq(m); break;
    case 0x2: m->timer_reload[0] = (uint16_t)((m->timer_reload[0] & 0xFF00) | v); break;
    case 0x3: m->timer_reload[0] = (uint16_t)((m->timer_reload[0] & 0x00FF) | (v << 8)); break;
    case 0x4: m->timer_reload[1] = (uint16_t)((m->timer_reload[1] & 0xFF00) | v); break;
    case 0x5: m->timer_reload[1] = (uint16_t)((m->timer_reload[1] & 0x00FF) | (v << 8)); break;
    case 0x6: timer_ctrl_write(m, v); break;
    case 0xE:
        if (v & 1) { if (m->host.return_to_launcher) m->host.return_to_launcher(m->host.ctx); }
        else if (v & 2) machine_reset(m);
        break;
    case 0xF: if (m->host.debug_out) m->host.debug_out(m->host.ctx, v); break;
    default: break;
    }
}

/* ---- input $9F10-$9F17 --------------------------------------------------- */
static void pads_latch(machine *m)
{
    for (int i = 0; i < 2; i++)     /* 12 buttons, four 0s, then 1s */
        m->in.shift[i] = (uint32_t)(m->in.pad[i] & 0x0FFF) | 0xFFFF0000u;
}

static uint8_t input_read(machine *m, uint8_t r)
{
    switch (r) {
    case 0x0: return m->in.joy_ctrl;
    case 0x1: case 0x2: {
        int i = r - 1;
        uint8_t bit = (uint8_t)(m->in.shift[i] & 1);
        if (!(m->in.joy_ctrl & 1)) m->in.shift[i] = (m->in.shift[i] >> 1) | 0x80000000u;
        return bit;
    }
    case 0x4: return (uint8_t)m->in.autoread[0];
    case 0x5: return (uint8_t)(m->in.autoread[0] >> 8);
    case 0x6: return (uint8_t)m->in.autoread[1];
    case 0x7: return (uint8_t)(m->in.autoread[1] >> 8);
    default: return 0;
    }
}

static void input_write(machine *m, uint8_t r, uint8_t v)
{
    if (r != 0) return;
    m->in.joy_ctrl = v & 0x81;
    if (v & 1) pads_latch(m);
    if (!(v & 0x80)) m->in.autoread[0] = m->in.autoread[1] = 0;
}

void machine_set_pad(machine *m, int slot, uint16_t buttons)
{
    if (slot >= 0 && slot < 2) m->in.pad[slot] = buttons & 0x0FFF;
}

/* ---- keyboard and mouse $9FA0-$9FAF -------------------------------------- */
void machine_key_event(machine *m, uint8_t code, bool released)
{
    input *in = &m->in;
    if (in->kcount == 16) { in->kstatus_flags |= 0x40; return; }
    int slot = (in->khead + in->kcount) & 15;
    in->kfifo_code[slot] = code;
    in->kfifo_flags[slot] = released ? 1 : 0;
    in->kcount++;
    machine_raise_irq(m, IRQ_IO);
}

void machine_mouse_event(machine *m, int dx, int dy, int wheel, uint8_t buttons)
{
    input *in = &m->in;
    in->mdx += dx; in->mdy += dy; in->mwheel += wheel;
    int x = in->mx + dx, y = in->my + dy;
    in->mx = (int16_t)(x < 0 ? 0 : x > SCREEN_W - 1 ? SCREEN_W - 1 : x);
    in->my = (int16_t)(y < 0 ? 0 : y > SCREEN_H - 1 ? SCREEN_H - 1 : y);
    if (dx || dy || wheel || buttons != in->mbuttons) in->mouse_changed = true;
    if (buttons != in->mbuttons) machine_raise_irq(m, IRQ_IO);
    in->mbuttons = buttons;
}

static int16_t clamp16(int32_t v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

static uint8_t kbd_read(machine *m, uint8_t r)
{
    input *in = &m->in;
    switch (r) {
    case 0x0: return in->kcount ? in->kfifo_code[in->khead] : 0;
    case 0x1: {
        if (!in->kcount) return 0;
        uint8_t f = in->kfifo_flags[in->khead];
        in->khead = (in->khead + 1) & 15;
        in->kcount--;
        return f;
    }
    case 0x2: return (uint8_t)(in->kcount | in->kstatus_flags | (in->mouse_changed ? 0x80 : 0));
    case 0x5: return in->mbuttons;
    case 0x6: return (uint8_t)in->lat_dx;
    case 0x7: return (uint8_t)((uint16_t)in->lat_dx >> 8);
    case 0x8: return (uint8_t)in->lat_dy;
    case 0x9: return (uint8_t)((uint16_t)in->lat_dy >> 8);
    case 0xA: return (uint8_t)in->lat_wheel;
    case 0xC: return (uint8_t)in->lat_x;
    case 0xD: return (uint8_t)((uint16_t)in->lat_x >> 8);
    case 0xE: return (uint8_t)in->lat_y;
    case 0xF: return (uint8_t)((uint16_t)in->lat_y >> 8);
    default: return 0;
    }
}

static void kbd_write(machine *m, uint8_t r, uint8_t v)
{
    input *in = &m->in;
    switch (r) {
    case 0x2: if (v & 0x40) in->kstatus_flags &= (uint8_t)~0x40; break;
    case 0x3: in->kleds = v & 7; break;
    case 0x4:
        in->mouse_ctrl = v & 2;
        if (v & 1) {
            in->lat_dx = clamp16(in->mdx); in->lat_dy = clamp16(in->mdy);
            in->lat_wheel = clamp16(in->mwheel);
            in->lat_x = in->mx; in->lat_y = in->my;
            in->mdx = in->mdy = in->mwheel = 0;
            in->mouse_changed = false;
        }
        break;
    default: break;
    }
}

/* ---- modem $9FB0-$9FBF: see modem.c ---------------------------------------- */

/* ---- storage mailbox $9F18-$9F1F ------------------------------------------ */
enum { ST_OK = 0, ST_ERR_NOTFOUND = 1, ST_ERR_HANDLE = 2, ST_ERR_READONLY = 3,
       ST_ERR_NOSPACE = 4, ST_ERR_NOHANDLES = 5 };

/* Modelled SD speed: about 1.5 MB/s plus a fixed command overhead. */
static void st_charge(machine *m, uint32_t bytes) { m->stall += 2000 + bytes * 5; }

static void st_error(machine *m, int code) { m->st.status = (uint8_t)(code ? 0x40 | code : 0); }

/* Walks CPU space; past $BFFF in the bank window it continues in the next bank. */
static void st_advance(uint16_t *addr, uint8_t *bank)
{
    (*addr)++;
    if (*addr == 0xC000) { *addr = 0xA000; (*bank)++; }
}

/* Reads a zero-terminated name (at most max-1 characters) from CPU space. */
static void st_name(machine *m, char *name, int max)
{
    uint16_t a = m->st.addr; uint8_t bank = m->st.bank;
    int i;
    for (i = 0; i < max - 1; i++) {
        name[i] = (char)machine_cpu_read(m, a | ((uint32_t)bank << 16));
        if (!name[i]) break;
        st_advance(&a, &bank);
    }
    name[i] = 0;
}

static int st_free_slot(storage *st)
{
    for (int i = 0; i < 4; i++) if (!st->h[i].open) return i;
    return -1;
}

/* Marks a slot open and reports its handle and size (ST_LEN + ST_BANK<<16). */
static void st_opened(machine *m, int slot, int host, uint8_t kind, uint32_t size)
{
    storage *st = &m->st;
    st->h[slot].host = host;
    st->h[slot].kind = kind;
    st->h[slot].size = size;
    st->h[slot].pos = 0;
    st->h[slot].open = true;
    st->handle = (uint8_t)slot;
    st->len = (uint16_t)size;
    st->bank = (uint8_t)(size >> 16);
    st_charge(m, 0);
    st_error(m, ST_OK);
}

/* Commands: 1 OPEN asset or SAVE, 2 READ, 3 WRITE, 4 CLOSE, 5 SEEK,
 * 6 LOAD_VRAM, and for BASIC: 7 FOPEN (read a file in the BASIC folder),
 * 8 FCREATE (create or truncate it for writing), 9 DIROPEN (the folder
 * listing as a text file), 10 START (run the cart or program named). */
static void storage_cmd(machine *m, uint8_t cmd)
{
    storage *st = &m->st;
    int h = st->handle & 3;
    switch (cmd) {
    case 1: {                               /* OPEN */
        char name[17];
        st_name(m, name, sizeof name);
        int slot = st_free_slot(st);
        if (slot < 0) { st_error(m, ST_ERR_NOHANDLES); return; }
        if (strcmp(name, "SAVE") == 0) {
            st->save_len = m->host.save_load ? m->host.save_load(m->host.ctx, st->save_buf, sizeof st->save_buf) : 0;
            st_opened(m, slot, -1, ST_KIND_SAVE, st->save_len);
        } else {
            uint32_t size = 0;
            int hh = m->host.asset_open ? m->host.asset_open(m->host.ctx, name, &size) : -1;
            if (hh < 0) { st_error(m, ST_ERR_NOTFOUND); st_charge(m, 0); return; }
            st_opened(m, slot, hh, ST_KIND_ASSET, size);
        }
        return;
    }
    case 7: case 8: case 9: {               /* FOPEN, FCREATE, DIROPEN */
        char name[33];
        st_name(m, name, sizeof name);
        int slot = st_free_slot(st);
        if (slot < 0) { st_error(m, ST_ERR_NOHANDLES); return; }
        uint32_t size = 0;
        int mode = cmd - 7;
        int hh = m->host.file_open ? m->host.file_open(m->host.ctx, name, mode, &size) : -1;
        if (hh < 0) { st_error(m, mode == 1 ? ST_ERR_NOSPACE : ST_ERR_NOTFOUND); st_charge(m, 0); return; }
        st_opened(m, slot, hh, mode == 1 ? ST_KIND_FILE_WRITE : ST_KIND_FILE_READ, size);
        return;
    }
    case 10: {                              /* START */
        char name[33];
        st_name(m, name, sizeof name);
        int rc = m->host.start_program ? m->host.start_program(m->host.ctx, name) : -1;
        st_charge(m, 0);
        st_error(m, rc == 0 ? ST_OK : ST_ERR_NOTFOUND);
        return;
    }
    case 2: case 6: {                       /* READ, LOAD_VRAM */
        if (!st->h[h].open) { st_error(m, ST_ERR_HANDLE); return; }
        if (st->h[h].kind == ST_KIND_FILE_WRITE) { st_error(m, ST_ERR_HANDLE); return; }
        uint32_t left = st->h[h].size - st->h[h].pos;
        uint32_t n = st->len < left ? st->len : left;
        uint8_t buf[512];
        uint16_t a = st->addr; uint8_t bank = st->bank;
        uint32_t done = 0;
        while (done < n) {
            uint32_t chunk = n - done > sizeof buf ? (uint32_t)sizeof buf : n - done;
            switch (st->h[h].kind) {
            case ST_KIND_SAVE: memcpy(buf, st->save_buf + st->h[h].pos, chunk); break;
            case ST_KIND_ASSET: chunk = m->host.asset_read(m->host.ctx, st->h[h].host, st->h[h].pos, buf, chunk); break;
            default: chunk = m->host.file_read(m->host.ctx, st->h[h].host, st->h[h].pos, buf, chunk); break;
            }
            if (!chunk) break;
            for (uint32_t i = 0; i < chunk; i++) {
                if (cmd == 6) vdp_data_write(m, 0, buf[i]);
                else { machine_cpu_write(m, a | ((uint32_t)bank << 16), buf[i]); st_advance(&a, &bank); }
            }
            st->h[h].pos += chunk;
            done += chunk;
        }
        st->len = (uint16_t)done;
        st_charge(m, done);
        st_error(m, ST_OK);
        return;
    }
    case 3: {                               /* WRITE: save file or FCREATE handle */
        if (!st->h[h].open) { st_error(m, ST_ERR_HANDLE); return; }
        uint16_t a = st->addr; uint8_t bank = st->bank;
        uint32_t n = st->len;
        if (st->h[h].kind == ST_KIND_FILE_WRITE) {
            uint8_t buf[512];
            uint32_t done = 0;
            while (done < n) {
                uint32_t chunk = n - done > sizeof buf ? (uint32_t)sizeof buf : n - done;
                for (uint32_t i = 0; i < chunk; i++) {
                    buf[i] = machine_cpu_read(m, a | ((uint32_t)bank << 16));
                    st_advance(&a, &bank);
                }
                if (m->host.file_write(m->host.ctx, st->h[h].host, buf, chunk) != chunk) {
                    st_error(m, ST_ERR_NOSPACE); return;
                }
                done += chunk;
            }
            st->h[h].pos += n;
            st->h[h].size = st->h[h].pos;
            st_charge(m, n);
            st_error(m, ST_OK);
            return;
        }
        if (st->h[h].kind != ST_KIND_SAVE) { st_error(m, ST_ERR_READONLY); return; }
        if (st->h[h].pos + n > sizeof st->save_buf) { st_error(m, ST_ERR_NOSPACE); return; }
        for (uint32_t i = 0; i < n; i++) {
            st->save_buf[st->h[h].pos++] = machine_cpu_read(m, a | ((uint32_t)bank << 16));
            st_advance(&a, &bank);
        }
        if (st->h[h].pos > st->save_len) st->save_len = st->h[h].pos;
        st->h[h].size = st->save_len;
        st_charge(m, n);
        st_error(m, ST_OK);
        return;
    }
    case 4:                                 /* CLOSE */
        if (!st->h[h].open) { st_error(m, ST_ERR_HANDLE); return; }
        st->h[h].open = false;
        switch (st->h[h].kind) {
        case ST_KIND_SAVE:
            if (m->host.save_store && m->host.save_store(m->host.ctx, st->save_buf, st->save_len) != 0) {
                st_error(m, ST_ERR_NOSPACE); return;
            }
            st_charge(m, st->save_len);
            break;
        case ST_KIND_ASSET:
            if (m->host.asset_close) m->host.asset_close(m->host.ctx, st->h[h].host);
            st_charge(m, 0);
            break;
        default:
            if (m->host.file_close) m->host.file_close(m->host.ctx, st->h[h].host);
            st_charge(m, 0);
            break;
        }
        st_error(m, ST_OK);
        return;
    case 5: {                               /* SEEK: position = ST_LEN + ST_BANK<<16 */
        if (!st->h[h].open) { st_error(m, ST_ERR_HANDLE); return; }
        if (st->h[h].kind == ST_KIND_FILE_WRITE) { st_error(m, ST_ERR_HANDLE); return; }
        uint32_t pos = st->len | ((uint32_t)st->bank << 16);
        st->h[h].pos = pos > st->h[h].size ? st->h[h].size : pos;
        st_error(m, ST_OK);
        return;
    }
    default: return;
    }
}

static uint8_t storage_read(machine *m, uint8_t r)
{
    storage *st = &m->st;
    switch (r) {
    case 0x1: return st->status;
    case 0x2: return (uint8_t)st->addr;
    case 0x3: return (uint8_t)(st->addr >> 8);
    case 0x4: return (uint8_t)st->len;
    case 0x5: return (uint8_t)(st->len >> 8);
    case 0x6: return st->bank;
    case 0x7: return st->handle;
    default: return 0;
    }
}

static void storage_write(machine *m, uint8_t r, uint8_t v)
{
    storage *st = &m->st;
    switch (r) {
    case 0x0: storage_cmd(m, v); break;
    case 0x2: st->addr = (uint16_t)((st->addr & 0xFF00) | v); break;
    case 0x3: st->addr = (uint16_t)((st->addr & 0x00FF) | (v << 8)); break;
    case 0x4: st->len = (uint16_t)((st->len & 0xFF00) | v); break;
    case 0x5: st->len = (uint16_t)((st->len & 0x00FF) | (v << 8)); break;
    case 0x6: st->bank = v; break;
    case 0x7: st->handle = v & 3; break;
    default: break;
    }
}

/* ---- I/O page ------------------------------------------------------------- */
static uint8_t io_read(machine *m, uint8_t r)
{
    if (r < 0x10) return sys_read(m, r);
    if (r < 0x18) return input_read(m, r - 0x10);
    if (r < 0x20) return storage_read(m, r - 0x18);
    if (r < 0x40) return vdp_read(m, r - 0x20);
    if (r < 0x60) return blit_read(m, r - 0x40);
    if (r < 0x80) return apu_read(m, r - 0x60);
    if (r < 0xA0) return mxu_read(m, r - 0x80);
    if (r < 0xB0) return kbd_read(m, r - 0xA0);
    if (r < 0xC0) return modem_read(m, r - 0xB0);
    return 0;
}

static void io_write(machine *m, uint8_t r, uint8_t v)
{
    if (r < 0x10) sys_write(m, r, v);
    else if (r < 0x18) input_write(m, r - 0x10, v);
    else if (r < 0x20) storage_write(m, r - 0x18, v);
    else if (r < 0x40) vdp_write(m, r - 0x20, v);
    else if (r < 0x60) blit_write(m, r - 0x40, v);
    else if (r < 0x80) apu_write(m, r - 0x60, v);
    else if (r < 0xA0) mxu_write(m, r - 0x80, v);
    else if (r < 0xB0) kbd_write(m, r - 0xA0, v);
    else if (r < 0xC0) modem_write(m, r - 0xB0, v);
}

void machine_io_write_internal(machine *m, uint8_t reg, uint8_t v) { io_write(m, reg, v); }
uint8_t machine_io_read_internal(machine *m, uint8_t reg) { return io_read(m, reg); }

/* ---- CPU bus -------------------------------------------------------------- */
static uint8_t bus_read(void *ctx, uint16_t a)
{
    machine *m = ctx;
    if (a < 0x9F00) {
        if (a == 0) return m->ram_sel;
        if (a == 1) return m->rom_sel;
        return m->ram[a];
    }
    if (a < 0xA000) return io_read(m, (uint8_t)a);
    if (a < 0xC000) return m->ram_sel < RAM_BANKS ? m->ram_bank[m->ram_sel][a - 0xA000] : 0xFF;
    /* Vector fetches always come from the kernal bank, so an interrupt taken
     * while a cart bank is mapped still reaches the kernal's RAM stubs. */
    int bank = a >= 0xFFFA ? 0 : m->rom_sel;
    if (bank < ROM_BANKS && m->rom_present[bank]) return m->rom[bank][a - 0xC000];
    return 0xFF;
}

static void bus_write(void *ctx, uint16_t a, uint8_t v)
{
    machine *m = ctx;
    if (a < 0x9F00) {
        if (a == 0) m->ram_sel = v;
        else if (a == 1) m->rom_sel = v;
        else m->ram[a] = v;
    } else if (a < 0xA000) {
        io_write(m, (uint8_t)a, v);
    } else if (a < 0xC000) {
        if (m->ram_sel < RAM_BANKS) m->ram_bank[m->ram_sel][a - 0xA000] = v;
    }
    /* ROM writes are ignored */
}

uint8_t machine_cpu_read(machine *m, uint32_t addr24)
{
    uint16_t a = (uint16_t)addr24;
    uint8_t bank = (uint8_t)(addr24 >> 16);
    if (a >= 0xA000 && a < 0xC000) return bank < RAM_BANKS ? m->ram_bank[bank][a - 0xA000] : 0xFF;
    if (a >= 0x9F00 && a < 0xA000) return 0xFF;      /* DMA never touches I/O */
    return bus_read(m, a);
}

void machine_cpu_write(machine *m, uint32_t addr24, uint8_t v)
{
    uint16_t a = (uint16_t)addr24;
    uint8_t bank = (uint8_t)(addr24 >> 16);
    if (a >= 0xA000 && a < 0xC000) { if (bank < RAM_BANKS) m->ram_bank[bank][a - 0xA000] = v; return; }
    if (a >= 0x9F00) return;                         /* no DMA into I/O or ROM */
    bus_write(m, a, v);
}

/* ---- lifecycle ------------------------------------------------------------ */
machine *machine_create(const host_if *host)
{
    machine *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->rom = calloc(ROM_BANKS, sizeof *m->rom);
    if (!m->rom) { free(m); return NULL; }
    if (host) m->host = *host;
    cpu_init(&m->cpu, bus_read, bus_write, m);
    machine_reset(m);
    return m;
}

void machine_destroy(machine *m)
{
    if (!m) return;
    free(m->rom);
    free(m);
}

void machine_load_rom_bank(machine *m, int bank, const uint8_t *data, uint32_t len)
{
    if (bank < 0 || bank >= ROM_BANKS) return;
    memset(m->rom[bank], 0xFF, sizeof m->rom[bank]);
    memcpy(m->rom[bank], data, len > 0x4000 ? 0x4000 : len);
    m->rom_present[bank] = true;
}

void machine_poke(machine *m, uint16_t addr, uint8_t bank, const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        machine_cpu_write(m, addr | ((uint32_t)bank << 16), data[i]);
        st_advance(&addr, &bank);
    }
}

void machine_reset(machine *m)
{
    m->ram_sel = 0;
    m->rom_sel = 0;
    m->irq_status = m->irq_enable = 0;
    m->timer_ctrl = 0;
    m->timer_reload[0] = m->timer_reload[1] = 0;
    m->rng = 0x2545F491u;
    m->stall = 0;
    memset(&m->in.shift, 0, sizeof m->in.shift);
    m->in.joy_ctrl = 0;
    m->in.autoread[0] = m->in.autoread[1] = 0;
    m->in.kcount = m->in.khead = 0;
    m->in.kstatus_flags = 0;
    for (int i = 0; i < 4; i++) {
        if (m->st.h[i].open) {
            if (m->st.h[i].kind == ST_KIND_ASSET && m->host.asset_close)
                m->host.asset_close(m->host.ctx, m->st.h[i].host);
            else if (m->st.h[i].kind >= ST_KIND_FILE_READ && m->host.file_close)
                m->host.file_close(m->host.ctx, m->st.h[i].host);
        }
        m->st.h[i].open = false;
    }
    m->st.status = 0;
    vdp_reset(m);
    blit_reset(m);
    apu_reset(m);
    mxu_reset(m);
    modem_reset(m);
    machine_update_irq(m);
    cpu_reset(&m->cpu);
}

/* ---- frame loop ----------------------------------------------------------- */
static void process_events(machine *m)
{
    timers_update(m);
    blit_update(m);
    mxu_update(m);
}

/* The debugger's checks before an instruction: breakpoints. */
static bool dbg_break_here(machine *m)
{
    if (m->dbg_skip_bp) { m->dbg_skip_bp = false; return false; }
    for (int i = 0; i < m->dbg_nbp; i++)
        if (m->dbg_bp[i] == m->cpu.pc) return true;
    return false;
}

/* Runs the CPU and chips to the target cycle. Returns false if the debugger
 * stopped it first. */
static bool run_until(machine *m, uint64_t target)
{
    while (m->now < target) {
        if ((m->cpu.waiting && !m->cpu.irq_line) || m->cpu.stopped) {
            /* Idle until the next event that could raise an interrupt. */
            uint64_t next = target;
            for (int t = 0; t < 2; t++)
                if ((m->timer_ctrl & (1 << t)) && m->timer_fire[t] < next) next = m->timer_fire[t];
            uint64_t e = blit_next_event(m); if (e < next) next = e;
            e = mxu_next_event(m); if (e < next) next = e;
            uint64_t to = next > m->now ? next : m->now + 1;
            m->prof[PROF_IDLE] += to - m->now;
            m->now = to;
        } else {
            if (m->dbg_active && dbg_break_here(m)) return false;
            m->stall = 0;
            int cycles = cpu_step(&m->cpu);
            m->now += (uint64_t)cycles + m->stall;
            m->prof[PROF_CPU] += (uint64_t)cycles + m->stall;
            if (m->dbg_active && m->dbg_steps && --m->dbg_steps == 0) { process_events(m); return false; }
        }
        process_events(m);
    }
    return true;
}

bool machine_run_frame(machine *m)
{
    if (!m->in_frame) {
        if (m->frame_hook) m->frame_hook(m, m->frame_hook_ctx);
        vdp_begin_frame(m);
        m->in_frame = true;
        m->dvi_line = 0;
        m->line_started = false;
        for (int i = 0; i < 4; i++) m->prof[i] = 0;
    }
    m->dbg_stopped = false;
    for (; m->dvi_line < DVI_LINES; m->dvi_line++) {
        int dl = m->dvi_line;
        if (!m->line_started) {
            m->line_started = true;
            if (!(dl & 1) && dl < VBLANK_DVI_LINE)
                vdp_render_line(m, dl >> 1);
            if (dl == VBLANK_DVI_LINE) {
                m->frame++;
                if (m->in.joy_ctrl & 0x80) {
                    m->in.autoread[0] = m->in.pad[0];
                    m->in.autoread[1] = m->in.pad[1];
                }
                uint8_t irq = IRQ_VSYNC;
                if (m->vdp.collisions) irq |= IRQ_SPRCOL;
                machine_raise_irq(m, irq);
            }
        }
        if (!run_until(m, m->frame_base + (uint64_t)(dl + 1) * CYCLES_PER_DVI_LINE)) {
            m->dbg_stopped = true;
            return false;
        }
        apu_run_to(m, m->now);
        m->line_started = false;
    }
    m->frame_base += CYCLES_PER_FRAME;
    m->in_frame = false;
    for (int i = 0; i < 4; i++) m->prof_last[i] = m->prof[i];
    modem_service(m);
    return true;
}

uint8_t machine_peek(machine *m, uint16_t a)
{
    if (a >= 0x9F00 && a < 0xA000) return 0xFF;
    return bus_read(m, a);
}

uint32_t machine_take_audio(machine *m, int16_t *dst, uint32_t max)
{
    apu *a = &m->apu;
    uint32_t n = a->out_count < max ? a->out_count : max;
    uint32_t tail = (a->out_head + APU_OUT_SIZE - a->out_count) % APU_OUT_SIZE;
    for (uint32_t i = 0; i < n; i++) dst[i] = a->out[(tail + i) % APU_OUT_SIZE];
    a->out_count -= n;
    return n;
}
