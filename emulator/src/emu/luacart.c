/* Lua personality. See luacart.h.
 *
 * Programs drive the chips with peek/poke on the I/O page, exactly like 6502
 * loads and stores, plus helpers that are a few register writes each.
 * Drawing helpers target layer 0, a 320x240 4 bpp bitmap that is double
 * buffered: at the start of every frame the finished buffer is shown and
 * update() and draw() fill the other one. The palette and the sprite table
 * are buffered the same way: Lua changes a copy, shown with the bitmap, so a
 * frame never shows them half changed (the firmware runs Lua while the
 * picture is drawn).
 *
 * Only the safe standard libraries are open (base, string, table, math,
 * utf8, coroutine), the heap is limited to 192 KB, and math.random starts
 * from a fixed seed, so a cart behaves the same on every run. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luacart.h"

/* The firmware (MACHINE_CHIPS_EXTERNAL) keeps VRAM with its video core and gives Lua a heap of its
 * own; the emulator reaches m->vdp directly and uses the C library's. Drawing straight into VRAM
 * first waits for every write and blit before it to land (luacart_vram_sync). */
#ifdef MACHINE_CHIPS_EXTERNAL
uint64_t luacart_now(machine *m);               /* the machine cycle core 1 has reached */
uint8_t *luacart_vram(machine *m);
void luacart_vram_sync(machine *m);
void *luacart_realloc(void *p, size_t n);
void luacart_free(void *p);
#define VRAM(m) luacart_vram(m)
#else
/* The emulator runs Lua in machine time, as the console does: each VM instruction takes
 * LUA_CYCLES / LUA_STEP cycles and an access to the chips IO_CYCLES (fitted to the console's
 * loads), plus any wait for the chips as a 65C02's (m->stall), and update() and draw() start in the vertical blank and go on while
 * the picture is drawn. */
#define VRAM(m) ((m)->vdp.vram)
#define luacart_realloc realloc
#define luacart_free free
#define LUA_STEP     64                      /* VM instructions between clock updates */
#define LUA_CYCLES   80                      /* their machine cycles */
#define IO_CYCLES    8                       /* an access to the chips from Lua */
static void settle(machine *m)               /* the access, its wait for the chips, then what is due */
{
    m->now += IO_CYCLES;
    m->prof[PROF_CPU] += IO_CYCLES;
    m->now += m->stall;
    m->prof[PROF_IDLE] += m->stall;
    m->stall = 0;
    blit_update(m);
}
static void luacart_vram_sync(machine *m) { blit_flush(m); settle(m); }
static void io_write(machine *m, uint8_t a, uint8_t v) { machine_io_write_internal(m, a, v); settle(m); }
static uint8_t io_read(machine *m, uint8_t a) { uint8_t v = machine_io_read_internal(m, a); settle(m); return v; }
#define machine_io_write_internal io_write
#define machine_io_read_internal io_read
#endif

/* layer 0's and the display's registers on the I/O page */
#define IO_DC_CTRL   0x28
#define IO_BORDER    0x29
#define IO_L0_CONFIG 0x34
#define IO_L0_TILES  0x36
#define IO_L0_PAL    0x37

extern const unsigned char font_8x8[1024];
extern const unsigned char palette_rgb565[512];

#define HEAP_LIMIT   (192 * 1024)
#define BUF0         0x00000                 /* two 4 bpp 320x240 bitmaps */
#define BUF1         0x09600
#define ROW_BYTES    160
#define SPRITE_GFX   0x14000                 /* spr() tiles: 16x16, 4 bpp, 128 bytes */
#define SHADOW       0x1FA00                 /* palette and sprite table: Lua writes a copy */
#define SHADOW_SIZE  (VRAM_SIZE - SHADOW)

struct luacart {
    machine *m;
    lua_State *L;
    size_t heap;
    int back;                                /* buffer being drawn: 0 or 1 */
    uint16_t pad_prev;
    uint16_t pad_now;
    bool failed;
    char error[160];
    lua_State *co;                           /* the emulator: runs each frame's update() and draw() */
    bool busy;                               /* ...and has not finished this one */
    int phase;                               /* 1 in update(), 2 in draw() */
    uint64_t line_end;                       /* the coroutine yields here */
    /* raster(line, fn): fn runs as that line comes (the registry holds it at "luacart.raster") */
    int raster_line;                         /* -1: none */
    bool in_raster;                          /* pal, spr and vpoke change what is shown */
    uint64_t raster_last;                    /* the firmware: the trigger time last run */
    uint64_t music_last;                     /* the firmware: the frame's tick last run */
    bool polling;                            /* the firmware: in luacart_poll (it doesn't nest) */
    lua_State *wait_L;                       /* the thread waiting in vram_sync, if one is */
    /* the kernal's music driver (rom/music.s), in C: the 65C02 and its RAM are Lua's */
    const uint8_t *mus, *pcm;
    uint32_t mus_len, pcm_len;
    struct { uint16_t pos, loop; uint8_t wait, on, ctrl; } ch[5];   /* 4 music channels, the effect */
    uint8_t mus_speed, mus_count, sfx_speed, sfx_count;
    bool playing;
    struct { uint16_t pos, left; } smp[2];   /* PCM voices 4 and 5 */
    uint16_t notes[96];                      /* APU FREQ for C0-B7, as rom/notes.bin */
    uint8_t shadow[SHADOW_SIZE];             /* VRAM from SHADOW up, as the next frame shows it */
};

static luacart *cart_of(lua_State *L)
{
    return *(luacart **)lua_getextraspace(L);
}

/* ---- memory limit ----------------------------------------------------------- */
static void *alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    luacart *c = ud;
    if (!ptr) osize = 0;
    if (nsize == 0) {
        c->heap -= osize;
        luacart_free(ptr);
        return NULL;
    }
    if (c->heap - osize + nsize > HEAP_LIMIT) return NULL;     /* Lua raises "not enough memory" */
    void *p = luacart_realloc(ptr, nsize);
    if (p) c->heap = c->heap - osize + nsize;
    return p;
}

/* ---- I/O page ----------------------------------------------------------------- */
static uint8_t io_addr(lua_State *L, int arg)
{
    lua_Integer a = luaL_checkinteger(L, arg);
    luaL_argcheck(L, a >= 0x9F00 && a <= 0x9FFF, arg, "peek/poke reach the I/O page $9F00-$9FFF");
    return (uint8_t)a;
}

static int l_peek(lua_State *L) { lua_pushinteger(L, machine_io_read_internal(cart_of(L)->m, io_addr(L, 1))); return 1; }
static int l_poke(lua_State *L)
{
    machine_io_write_internal(cart_of(L)->m, io_addr(L, 1), (uint8_t)luaL_checkinteger(L, 2));
    return 0;
}
static int l_peek16(lua_State *L)
{
    machine *m = cart_of(L)->m;
    uint8_t a = io_addr(L, 1);
    uint8_t lo = machine_io_read_internal(m, a);
    lua_pushinteger(L, lo | (machine_io_read_internal(m, (uint8_t)(a + 1)) << 8));
    return 1;
}
static int l_poke16(lua_State *L)
{
    machine *m = cart_of(L)->m;
    uint8_t a = io_addr(L, 1);
    lua_Integer v = luaL_checkinteger(L, 2);
    machine_io_write_internal(m, a, (uint8_t)v);
    machine_io_write_internal(m, (uint8_t)(a + 1), (uint8_t)(v >> 8));
    return 0;
}

/* ---- VRAM ---------------------------------------------------------------------- */
static uint32_t vaddr(lua_State *L, int arg)
{
    lua_Integer a = luaL_checkinteger(L, arg);
    luaL_argcheck(L, a >= 0 && a < VRAM_SIZE, arg, "VRAM address out of range");
    return (uint32_t)a;
}

static uint8_t *vbyte(luacart *c, uint32_t a)    /* the byte Lua sees at VRAM address a */
{
    return a >= SHADOW ? &c->shadow[a - SHADOW] : &VRAM(c->m)[a];
}

/* In a raster callback, the palette and the sprite table change as shown, from that line on, through
 * VRAM port 1 (its address kept), rather than in the copy the next frame shows */
static void live_write(luacart *c, uint32_t a, const uint8_t *p, int n)
{
    machine *m = c->m;
    uint8_t keep[3];
    for (int i = 0; i < 3; i++) keep[i] = machine_io_read_internal(m, (uint8_t)(0x24 + i));
    machine_io_write_internal(m, 0x24, (uint8_t)a);
    machine_io_write_internal(m, 0x25, (uint8_t)(a >> 8));
    machine_io_write_internal(m, 0x26, (uint8_t)(0x10 | ((a >> 16) & 1)));   /* step 1 */
    for (int i = 0; i < n; i++) machine_io_write_internal(m, 0x27, p[i]);
    for (int i = 0; i < 3; i++) machine_io_write_internal(m, (uint8_t)(0x24 + i), keep[i]);
}

/* Blits are queued, not waited for (cls, rect, line, tri): vpoke, vcopy, vload and text wait for
 * them before they write, but vpeek reads VRAM as it stands, so reading back what a blit draws
 * needs wait() first (waiting in every vpeek would hold up carts reading fonts between blits) */
/* Waits for the blits before (luacart_vram_sync), on thread L: the firmware runs the music's tick and
 * the raster callback meanwhile, on L */
static void vram_sync(luacart *c, lua_State *L)
{
    lua_State *was = c->wait_L;
    c->wait_L = L;
    luacart_vram_sync(c->m);
    c->wait_L = was;
}

static int l_vpeek(lua_State *L) { lua_pushinteger(L, *vbyte(cart_of(L), vaddr(L, 1))); return 1; }

/* wait(): until the blits before it have finished */
static int l_wait(lua_State *L) { vram_sync(cart_of(L), L); return 0; }
static int l_vpoke(lua_State *L)
{
    luacart *c = cart_of(L);
    uint32_t a = vaddr(L, 1);
    uint8_t v = (uint8_t)luaL_checkinteger(L, 2);
    if (a < SHADOW)
        vram_sync(c, L);                            /* never write under a running blit */
    else if (c->in_raster) {
        live_write(c, a, &v, 1);
        return 0;
    }
    *vbyte(c, a) = v;
    return 0;
}
static int l_vcopy(lua_State *L)
{
    luacart *c = cart_of(L);
    uint32_t dst = vaddr(L, 1), src = vaddr(L, 2);
    lua_Integer n = luaL_checkinteger(L, 3);
    luaL_argcheck(L, n >= 0 && dst + n <= VRAM_SIZE && src + n <= VRAM_SIZE, 3, "VRAM range out of bounds");
    vram_sync(c, L);
    if (dst + n <= SHADOW && src + n <= SHADOW)
        memmove(&VRAM(c->m)[dst], &VRAM(c->m)[src], (size_t)n);
    else if (dst <= src)                            /* the shadowed part, a byte at a time */
        for (lua_Integer i = 0; i < n; i++) *vbyte(c, dst + (uint32_t)i) = *vbyte(c, src + (uint32_t)i);
    else
        for (lua_Integer i = n; i-- > 0;) *vbyte(c, dst + (uint32_t)i) = *vbyte(c, src + (uint32_t)i);
    return 0;
}

/* vload(asset, vram_address): loads a cart asset into VRAM; returns its size */
static int l_vload(lua_State *L)
{
    luacart *c = cart_of(L);
    machine *m = c->m;
    const char *name = luaL_checkstring(L, 1);
    uint32_t dst = vaddr(L, 2);
    uint32_t size = 0;
    int h = m->host.asset_open ? m->host.asset_open(m->host.ctx, name, &size) : -1;
    if (h < 0) return luaL_error(L, "asset %s not found", name);
    vram_sync(c, L);
    uint32_t n = size > VRAM_SIZE - dst ? VRAM_SIZE - dst : size;
    n = m->host.asset_read(m->host.ctx, h, 0, &VRAM(m)[dst], n);
    if (m->host.asset_close) m->host.asset_close(m->host.ctx, h);
    if (dst + n > SHADOW) {                         /* into the palette or sprite table */
        uint32_t a = dst > SHADOW ? dst : SHADOW;
        memcpy(&c->shadow[a - SHADOW], &VRAM(m)[a], dst + n - a);
    }
    lua_pushinteger(L, n);
    return 1;
}

/* ---- saves ------------------------------------------------------------------------- */
#define SAVE_MAX 8192

/* save(string): keeps the cart's save, up to 8 KB (on the console in /saves on the card); returns
 * whether it was kept */
static int l_save(lua_State *L)
{
    machine *m = cart_of(L)->m;
    size_t n;
    const char *s = luaL_checklstring(L, 1, &n);
    luaL_argcheck(L, n <= SAVE_MAX, 1, "a save holds 8 KB at most");
    lua_pushboolean(L, m->host.save_store && m->host.save_store(m->host.ctx, (const uint8_t *)s, (uint32_t)n) == 0);
    return 1;
}

/* saved(): the cart's save as a string, or nil if it has none */
static int l_saved(lua_State *L)
{
    machine *m = cart_of(L)->m;
    luaL_Buffer b;
    uint8_t *p = (uint8_t *)luaL_buffinitsize(L, &b, SAVE_MAX);
    uint32_t n = m->host.save_load ? m->host.save_load(m->host.ctx, p, SAVE_MAX) : 0;
    if (n == 0) {
        lua_pushnil(L);
        return 1;
    }
    luaL_pushresultsize(&b, n);
    return 1;
}

/* ---- drawing with the blitter --------------------------------------------------- */
static void breg(machine *m, int r, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++) machine_io_write_internal(m, (uint8_t)(0x40 + r + i), (uint8_t)(v >> (8 * i)));
}

static uint32_t back_addr(luacart *c) { return c->back ? BUF1 : BUF0; }

static void blit_setup(luacart *c, int op, int colour)
{
    machine *m = c->m;
    breg(m, 0x03, back_addr(c), 3);                 /* DST: back buffer */
    breg(m, 0x0C, ROW_BYTES, 2);                    /* DST_STRIDE */
    breg(m, 0x0E, (uint32_t)colour & 15, 1);         /* COLOUR */
    breg(m, 0x11, (uint32_t)op, 1);                  /* OP */
}

static void blit_go(machine *m) { machine_io_write_internal(m, 0x52, 1); }

static int colour_arg(lua_State *L, int arg) { return (int)(luaL_checkinteger(L, arg) & 15); }

/* cls([colour]) */
static int l_cls(lua_State *L)
{
    luacart *c = cart_of(L);
    blit_setup(c, 1, (int)(luaL_optinteger(L, 1, 0) & 15));
    breg(c->m, 0x06, 320, 2);
    breg(c->m, 0x08, 240, 2);
    breg(c->m, 0x10, 0x08, 1);                       /* pixel mode, 4 bpp */
    breg(c->m, 0x14, 0, 4);                          /* X0, Y0 */
    breg(c->m, 0x1C, 320, 2);
    breg(c->m, 0x1E, 240, 2);                        /* clip X2, Y2 */
    blit_go(c->m);
    return 0;
}

/* rect(x, y, w, h, colour): filled rectangle, clipped to the screen */
static int l_rect(lua_State *L)
{
    luacart *c = cart_of(L);
    blit_setup(c, 1, colour_arg(L, 5));
    breg(c->m, 0x06, (uint32_t)luaL_checkinteger(L, 3), 2);
    breg(c->m, 0x08, (uint32_t)luaL_checkinteger(L, 4), 2);
    breg(c->m, 0x10, 0x08, 1);
    breg(c->m, 0x14, (uint32_t)luaL_checkinteger(L, 1), 2);
    breg(c->m, 0x16, (uint32_t)luaL_checkinteger(L, 2), 2);
    breg(c->m, 0x1C, 320, 2);
    breg(c->m, 0x1E, 240, 2);
    blit_go(c->m);
    return 0;
}

static void clip_screen(luacart *c)
{
    breg(c->m, 0x06, 320, 2);                        /* WIDTH/HEIGHT clip LINE and TRI */
    breg(c->m, 0x08, 240, 2);
    breg(c->m, 0x10, 0, 1);
}

/* line(x0, y0, x1, y1, colour) */
static int l_line(lua_State *L)
{
    luacart *c = cart_of(L);
    blit_setup(c, 4, colour_arg(L, 5));
    clip_screen(c);
    for (int i = 0; i < 4; i++) breg(c->m, 0x14 + i * 2, (uint32_t)luaL_checkinteger(L, i + 1), 2);
    blit_go(c->m);
    return 0;
}

/* tri(x0, y0, x1, y1, x2, y2, colour): filled triangle */
static int l_tri(lua_State *L)
{
    luacart *c = cart_of(L);
    blit_setup(c, 5, colour_arg(L, 7));
    clip_screen(c);
    for (int i = 0; i < 6; i++) breg(c->m, 0x14 + i * 2, (uint32_t)luaL_checkinteger(L, i + 1), 2);
    blit_go(c->m);
    return 0;
}

/* text(string, x, y, colour): the console font, drawn into the back buffer */
static int l_text(lua_State *L)
{
    luacart *c = cart_of(L);
    size_t len;
    const char *s = luaL_checklstring(L, 1, &len);
    int x0 = (int)luaL_checkinteger(L, 2), y = (int)luaL_checkinteger(L, 3), col = colour_arg(L, 4);
    vram_sync(c, L);                                /* blits issued before the text land first */
    uint8_t *vram = VRAM(c->m);
    uint32_t base = back_addr(c);
    for (size_t i = 0; i < len; i++) {
        unsigned ch = (unsigned char)s[i];
        if (ch >= 128) ch = '?';
        for (int gy = 0; gy < 8; gy++) {
            int py = y + gy;
            if (py < 0 || py >= 240) continue;
            uint8_t bits = font_8x8[ch * 8 + gy];
            for (int gx = 0; gx < 8; gx++) {
                int px = x0 + (int)i * 8 + gx;
                if (!(bits & (0x80 >> gx)) || px < 0 || px >= 320) continue;
                uint8_t *b = &vram[base + (uint32_t)py * ROW_BYTES + (uint32_t)px / 2];
                *b = (px & 1) ? (uint8_t)((*b & 0xF0) | col) : (uint8_t)((*b & 0x0F) | (col << 4));
            }
        }
    }
    return 0;
}

/* pal(i, r, g, b): set palette entry i from 8-bit components */
static int l_pal(lua_State *L)
{
    luacart *c = cart_of(L);
    lua_Integer i = luaL_checkinteger(L, 1);
    luaL_argcheck(L, i >= 0 && i < 256, 1, "palette index is 0-255");
    int r = (int)luaL_checkinteger(L, 2), g = (int)luaL_checkinteger(L, 3), b = (int)luaL_checkinteger(L, 4);
    uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3));
    uint8_t e[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    if (c->in_raster) live_write(c, 0x1FA00 + (uint32_t)i * 2, e, 2);
    else memcpy(&c->shadow[0x1FA00 - SHADOW + i * 2], e, 2);
    return 0;
}

/* ---- sprites -------------------------------------------------------------------- */
/* spr(n, tile, x, y [, flags]): sprite n shows 16x16 tile `tile` (graphics at
 * $14000 + tile * 128) in front of the layers; flags 1 = flip X, 2 = flip Y.
 * spr(n) hides sprite n. */
static int l_spr(lua_State *L)
{
    luacart *c = cart_of(L);
    lua_Integer n = luaL_checkinteger(L, 1);
    luaL_argcheck(L, n >= 0 && n < 128, 1, "sprite is 0-127");
    uint8_t live[8], *a = c->in_raster ? live : &c->shadow[0x1FC00 - SHADOW + n * 8];
    if (lua_isnoneornil(L, 2)) {
        if (c->in_raster) { uint8_t z = 0; live_write(c, 0x1FC00 + (uint32_t)n * 8 + 6, &z, 1); }
        else a[6] = 0;
        return 0;
    }
    uint32_t gfx = (SPRITE_GFX + (uint32_t)luaL_checkinteger(L, 2) * 128) / 32;
    int x = (int)luaL_checkinteger(L, 3), y = (int)luaL_checkinteger(L, 4);
    int flags = (int)luaL_optinteger(L, 5, 0);
    a[0] = (uint8_t)gfx; a[1] = (uint8_t)((gfx >> 8) & 0x0F);
    a[2] = (uint8_t)x; a[3] = (uint8_t)((x >> 8) & 3);
    a[4] = (uint8_t)y; a[5] = (uint8_t)((y >> 8) & 3);
    a[6] = (uint8_t)(0x0C | 0x10 | (flags & 3));     /* front, collision mask 1 */
    a[7] = 0x05;                                     /* 16x16, palette offset 0 */
    if (c->in_raster) live_write(c, 0x1FC00 + (uint32_t)n * 8, live, 8);
    return 0;
}

/* sprdef(tile, rows): defines a 16x16 tile from 16 strings of 16 hex digits
 * (one colour per pixel, 0 = transparent) */
static int l_sprdef(lua_State *L)
{
    luacart *c = cart_of(L);
    lua_Integer t = luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    uint32_t base = SPRITE_GFX + (uint32_t)t * 128;
    luaL_argcheck(L, t >= 0 && base + 128 <= 0x1E000, 1, "tile out of range");
    for (int y = 0; y < 16; y++) {
        lua_geti(L, 2, y + 1);
        const char *row = lua_tostring(L, -1);
        for (int x = 0; x < 16; x += 2) {
            int hi = 0, lo = 0;
            if (row && (int)strlen(row) > x) { char ch = row[x]; hi = ch >= 'a' ? ch - 'a' + 10 : ch >= 'A' ? ch - 'A' + 10 : ch == '.' ? 0 : ch - '0'; }
            if (row && (int)strlen(row) > x + 1) { char ch = row[x + 1]; lo = ch >= 'a' ? ch - 'a' + 10 : ch >= 'A' ? ch - 'A' + 10 : ch == '.' ? 0 : ch - '0'; }
            VRAM(c->m)[base + (uint32_t)y * 8 + (uint32_t)x / 2] = (uint8_t)(((hi & 15) << 4) | (lo & 15));
        }
        lua_pop(L, 1);
    }
    return 0;
}

/* ---- input and sound ----------------------------------------------------------------- */
/* btn(button [, pad]) / btnp(button [, pad]): held / pressed this frame */
static int l_btn(lua_State *L)
{
    luacart *c = cart_of(L);
    lua_Integer b = luaL_checkinteger(L, 1);
    int pad = (int)luaL_optinteger(L, 2, 1);
    uint16_t state = pad == 2 ? c->m->in.pad[1] : c->pad_now;
    lua_pushboolean(L, (state & b) != 0);
    return 1;
}

static int l_btnp(lua_State *L)
{
    luacart *c = cart_of(L);
    lua_Integer b = luaL_checkinteger(L, 1);
    lua_pushboolean(L, (c->pad_now & ~c->pad_prev & b) != 0);
    return 1;
}

/* sound(voice, hz, wave [, volume [, attack_decay [, sustain_release]]]):
 * starts a note on oscillator voice 0-3; wave is "pulse", "triangle", "saw"
 * or "noise". quiet(voice) releases it. */
static int l_sound(lua_State *L)
{
    machine *m = cart_of(L)->m;
    lua_Integer v = luaL_checkinteger(L, 1);
    luaL_argcheck(L, v >= 0 && v < 4, 1, "voice is 0-3");
    double hz = luaL_checknumber(L, 2);
    const char *w = luaL_checkstring(L, 3);
    int wave = !strcmp(w, "triangle") ? 1 : !strcmp(w, "saw") ? 2 : !strcmp(w, "noise") ? 3 : 0 | (7 << 4);
    lua_Integer freq = (lua_Integer)(hz * 65536.0 / 22050.0 + 0.5);
    if (freq > 65535) freq = 65535;
    machine_io_write_internal(m, 0x60, (uint8_t)v);
    machine_io_write_internal(m, 0x61, (uint8_t)freq);
    machine_io_write_internal(m, 0x62, (uint8_t)(freq >> 8));
    machine_io_write_internal(m, 0x63, (uint8_t)luaL_optinteger(L, 4, 48));
    machine_io_write_internal(m, 0x65, (uint8_t)wave);
    machine_io_write_internal(m, 0x66, (uint8_t)luaL_optinteger(L, 5, 0x05));
    machine_io_write_internal(m, 0x67, (uint8_t)luaL_optinteger(L, 6, 0x84));
    machine_io_write_internal(m, 0x68, 0);              /* gate off then on: restart */
    machine_io_write_internal(m, 0x68, 1);
    return 0;
}

static int l_quiet(lua_State *L)
{
    machine *m = cart_of(L)->m;
    lua_Integer v = luaL_checkinteger(L, 1);
    luaL_argcheck(L, v >= 0 && v < 4, 1, "voice is 0-3");
    machine_io_write_internal(m, 0x60, (uint8_t)v);
    machine_io_write_internal(m, 0x68, 0);
    return 0;
}

static int l_frame(lua_State *L) { lua_pushinteger(L, cart_of(L)->m->frame); return 1; }


/* ---- the music driver ------------------------------------------------------------------- */
/* The kernal's (rom/music.s), line for line in C, on the cart's MUS and PCM chunks (see SPEC.md,
 * "Music driver"): Lua carts can't run it, as the 65C02 and its RAM are Lua's. It ticks once a
 * frame, in the vertical blank, whether or not the frame's update() and draw() are done. */
#define APU_VOICE    0x60
#define APU_FREQ     0x61
#define APU_VOLUME   0x63
#define APU_WAVE     0x65
#define APU_ATK_DEC  0x66
#define APU_SUS_REL  0x67
#define APU_CTRL     0x68
#define APU_PCM_RATE 0x69
#define APU_PCM_DATA 0x6A
#define APU_PCM_CTRL 0x6B

static void apu_w(luacart *c, uint8_t r, uint8_t v) { machine_io_write_internal(c->m, r, v); }
static uint8_t mus_at(luacart *c, uint32_t o) { return o < c->mus_len ? c->mus[o] : 0x65; }   /* (past the end: end) */
static uint8_t ch_read(luacart *c, int x) { return mus_at(c, c->ch[x].pos++); }
static uint32_t song_entry(int n) { return 2 + (uint32_t)n * 9; }

static void music_play(luacart *c, int song)
{
    uint32_t e = song_entry(song);
    c->mus_speed = mus_at(c, e);
    c->mus_count = 1;
    for (int x = 0; x < 4; x++) {
        uint16_t o = (uint16_t)(mus_at(c, e + 1 + x * 2) | mus_at(c, e + 2 + x * 2) << 8);
        c->ch[x].pos = c->ch[x].loop = o;
        c->ch[x].on = o != 0;                       /* offset 0: an unused channel */
        c->ch[x].wait = 1;
        c->ch[x].ctrl = 0;
    }
    c->playing = true;
}

static void music_stop(luacart *c)
{
    c->playing = false;
    uint8_t voice = machine_io_read_internal(c->m, APU_VOICE);
    for (int x = 3; x >= 0; x--) {
        c->ch[x].on = 0;
        apu_w(c, APU_VOICE, (uint8_t)x);
        apu_w(c, APU_CTRL, 0);
    }
    apu_w(c, APU_VOICE, voice);
}

static void sfx_play(luacart *c, int song)
{
    uint32_t e = song_entry(song);
    c->sfx_speed = mus_at(c, e);
    c->sfx_count = 1;
    c->ch[4].pos = c->ch[4].loop = (uint16_t)(mus_at(c, e + 1) | mus_at(c, e + 2) << 8);
    c->ch[4].on = 1;
    c->ch[4].wait = 1;
    c->ch[4].ctrl = 0;
}

static void pcm_fill(luacart *c, int slot, int bytes)    /* up to bytes of the sample into its FIFO */
{
    uint32_t n = c->smp[slot].left < bytes ? c->smp[slot].left : (uint32_t)bytes;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t o = (uint16_t)(c->smp[slot].pos + i);
        apu_w(c, APU_PCM_DATA, o < c->pcm_len ? c->pcm[o] : 0);
    }
    c->smp[slot].pos = (uint16_t)(c->smp[slot].pos + n);
    c->smp[slot].left = (uint16_t)(c->smp[slot].left - n);
}

static void pcm_play(luacart *c, int n, int voice)       /* selects the voice */
{
    if (voice < 4 || voice > 5 || !c->pcm_len || n >= c->pcm[0]) return;
    uint32_t e = 1 + (uint32_t)n * 5;
    if (e + 5 > c->pcm_len) return;
    const uint8_t *d = c->pcm + e;
    int slot = voice & 1;
    apu_w(c, APU_VOICE, (uint8_t)voice);
    c->smp[slot].pos = (uint16_t)(d[0] | d[1] << 8);
    c->smp[slot].left = (uint16_t)(d[2] | d[3] << 8);
    apu_w(c, APU_PCM_RATE, d[4]);
    apu_w(c, APU_PCM_CTRL, 1);                        /* reset the FIFO, no loop */
    apu_w(c, APU_VOLUME, 63);
    pcm_fill(c, slot, 2048);                        /* the whole FIFO */
}

static void pcm_stop(luacart *c, int voice)
{
    if (voice < 4 || voice > 5) return;
    uint8_t keep = machine_io_read_internal(c->m, APU_VOICE);
    apu_w(c, APU_VOICE, (uint8_t)voice);
    apu_w(c, APU_PCM_CTRL, 1);                        /* empty the FIFO */
    apu_w(c, APU_VOICE, keep);
    c->smp[voice & 1].left = 0;
}

/* Runs channel x until it reaches a note, a rest or its end; mute: the stream moves on, the APU is
 * left alone (voice 3 while an effect has it) */
static void run_channel(luacart *c, int x, uint8_t voice, bool mute)
{
    for (int guard = 63; guard > 0; guard--) {      /* against loops that take no time */
        uint8_t b = ch_read(c, x);
        if (b < 0x60) {                             /* a note and its length */
            c->ch[x].wait = ch_read(c, x);
            if (mute) return;
            uint16_t f = c->notes[b < 96 ? b : 95];
            apu_w(c, APU_VOICE, voice);
            apu_w(c, APU_FREQ, (uint8_t)f);
            apu_w(c, APU_FREQ + 1, (uint8_t)(f >> 8));
            apu_w(c, APU_CTRL, c->ch[x].ctrl);        /* gate off then on restarts the envelope */
            apu_w(c, APU_CTRL, c->ch[x].ctrl | 1);
            return;
        }
        if (b == 0x60) {                            /* a rest */
            c->ch[x].wait = ch_read(c, x);
            if (mute) return;
            apu_w(c, APU_VOICE, voice);
            apu_w(c, APU_CTRL, c->ch[x].ctrl);
            return;
        }
        if (b == 0x61) {                            /* an instrument: 2 + songs * 9 + n * 6 */
            uint32_t o = song_entry(mus_at(c, 0)) + ch_read(c, x) * 6u;
            if (mute) continue;
            apu_w(c, APU_VOICE, voice);
            apu_w(c, APU_WAVE, mus_at(c, o));
            apu_w(c, APU_ATK_DEC, mus_at(c, o + 1));
            apu_w(c, APU_SUS_REL, mus_at(c, o + 2));
            apu_w(c, APU_VOLUME, mus_at(c, o + 3));
            c->ch[x].ctrl = mus_at(c, o + 4) & 0x06;
        } else if (b == 0x62) {                     /* volume */
            uint8_t v = ch_read(c, x);
            if (!mute) { apu_w(c, APU_VOICE, voice); apu_w(c, APU_VOLUME, v); }
        } else if (b == 0x63) {
            c->ch[x].loop = c->ch[x].pos;
        } else if (b == 0x64) {
            c->ch[x].pos = c->ch[x].loop;
        } else if (b == 0x66) {                     /* a sample on voice 4, muted or not */
            pcm_play(c, ch_read(c, x), 4);
        } else {
            break;                                  /* $65, or anything unknown */
        }
    }
    c->ch[x].on = 0;                                /* the end (or a loop that took no time) */
    if (!mute) { apu_w(c, APU_VOICE, voice); apu_w(c, APU_CTRL, 0); }
}

static void music_tick(luacart *c)
{
    if (!c->mus_len && !c->pcm_len) return;
    uint8_t keep = machine_io_read_internal(c->m, APU_VOICE);   /* Lua may be between APU writes */
    if (c->playing && --c->mus_count == 0) {
        c->mus_count = c->mus_speed;
        for (int x = 0; x < 4; x++)
            if (c->ch[x].on && --c->ch[x].wait == 0)
                run_channel(c, x, (uint8_t)x, x == 3 && c->ch[4].on);   /* voice 3: an effect's */
    }
    if (c->ch[4].on && --c->sfx_count == 0) {
        c->sfx_count = c->sfx_speed;
        if (--c->ch[4].wait == 0) run_channel(c, 4, 3, false);
    }
    for (int s = 0; s < 2; s++) {                   /* FIFOs below half full get 1 KB */
        if (!c->smp[s].left) continue;
        apu_w(c, APU_VOICE, (uint8_t)(4 + s));
        if (machine_io_read_internal(c->m, APU_PCM_CTRL) & 0x40) pcm_fill(c, s, 1024);
    }
    apu_w(c, APU_VOICE, keep);
}

static int song_arg(lua_State *L, luacart *c)
{
    lua_Integer n = luaL_checkinteger(L, 1);
    luaL_argcheck(L, n >= 0 && n < mus_at(c, 0) && c->mus_len, 1, "no such song in the cart's music");
    return (int)n;
}

/* music(song): plays a song of the cart's music (its MUS chunk, numbered from 0); music() stops it */
static int l_music(lua_State *L)
{
    luacart *c = cart_of(L);
    if (lua_isnoneornil(L, 1)) music_stop(c);
    else music_play(c, song_arg(L, c));
    return 0;
}

/* sfx(song): plays the song's first channel as a sound effect, on voice 3 until it ends */
static int l_sfx(lua_State *L)
{
    luacart *c = cart_of(L);
    sfx_play(c, song_arg(L, c));
    return 0;
}

/* sample(n [, voice]): plays sample n of the cart's PCM chunk on PCM voice 4 (or 5);
 * sample(nil [, voice]) stops that voice */
static int l_sample(lua_State *L)
{
    luacart *c = cart_of(L);
    lua_Integer v = luaL_optinteger(L, 2, 4);
    luaL_argcheck(L, v == 4 || v == 5, 2, "PCM voice is 4 or 5");
    if (lua_isnoneornil(L, 1)) {
        pcm_stop(c, (int)v);
        return 0;
    }
    lua_Integer n = luaL_checkinteger(L, 1);
    luaL_argcheck(L, n >= 0 && c->pcm_len && n < c->pcm[0], 1, "no such sample in the cart");
    uint8_t keep = machine_io_read_internal(c->m, APU_VOICE);
    pcm_play(c, (int)n, (int)v);
    apu_w(c, APU_VOICE, keep);
    return 0;
}

/* ---- raster callback ----------------------------------------------------------------- */
/* raster(line, fn): fn(line) runs as each frame's picture reaches that line (0-239), between two
 * of Lua's instructions; pal, spr and vpoke above $1FA00 in it change what is shown from that line
 * on (each frame starts again from what Lua set outside it), and pokes land there too. Calling
 * raster from fn moves it on to another line further down (or to the next frame). raster() stops it. */
static int l_raster(lua_State *L)
{
    luacart *c = cart_of(L);
    if (lua_isnoneornil(L, 1)) {
        c->raster_line = -1;
        lua_pushnil(L);
        lua_setfield(L, LUA_REGISTRYINDEX, "luacart.raster");
        return 0;
    }
    lua_Integer line = luaL_checkinteger(L, 1);
    luaL_argcheck(L, line >= 0 && line < 240, 1, "raster line is 0-239");
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    lua_setfield(L, LUA_REGISTRYINDEX, "luacart.raster");
#ifdef MACHINE_CHIPS_EXTERNAL
    if (!c->in_raster && c->raster_line < 0)
        c->raster_last = luacart_now(c->m);         /* from now on, not a line already gone */
#endif
    c->raster_line = (int)line;
    return 0;
}


/* Runs the callback on L (the running thread): LUA_OK, or an error with its message on L's stack */
static int raster_call(luacart *c, lua_State *L)
{
    int line = c->raster_line;
    if (!lua_checkstack(L, 4)) return LUA_OK;
    lua_getfield(L, LUA_REGISTRYINDEX, "luacart.raster");
    lua_pushinteger(L, line);
    uint8_t voice = machine_io_read_internal(c->m, APU_VOICE);
    c->in_raster = true;
    int st = lua_pcall(L, 1, 0, 0);
    c->in_raster = false;
    if (machine_io_read_internal(c->m, APU_VOICE) != voice) apu_w(c, APU_VOICE, voice);
    return st;
}

static void fail_in(luacart *c, lua_State *L, const char *fn);

/* ---- running -------------------------------------------------------------------------- */
static void show_error(luacart *c)
{
    /* red text on the front buffer, so the message stays on screen */
    machine *m = c->m;
    luacart_vram_sync(m);
    uint8_t *vram = VRAM(m);
    uint32_t front = c->back ? BUF0 : BUF1;
    memset(&vram[front], 0x00, 38400);
    memcpy(&vram[SHADOW], c->shadow, SHADOW_SIZE);  /* frames stop here: show what Lua set */
    vram[0x1FA00 + 2 * 2] = 0x00; vram[0x1FA00 + 2 * 2 + 1] = 0xF8;     /* colour 2: red */
    const char *s = c->error;
    int col = 0, row = 0;
    for (; *s && row < 28; s++) {
        if (*s == '\n' || col == 39) { row++; col = 0; if (*s == '\n') continue; }
        unsigned ch = (unsigned char)*s >= 128 ? '?' : (unsigned char)*s;
        for (int gy = 0; gy < 8; gy++)
            for (int gx = 0; gx < 8; gx++)
                if (font_8x8[ch * 8 + gy] & (0x80 >> gx)) {
                    int px = 4 + col * 8 + gx, py = 4 + row * 8 + gy;
                    uint8_t *b = &vram[front + (uint32_t)py * ROW_BYTES + (uint32_t)px / 2];
                    *b = (px & 1) ? (uint8_t)((*b & 0xF0) | 2) : (uint8_t)((*b & 0x0F) | 0x20);
                }
        col++;
    }
    machine_io_write_internal(m, IO_L0_TILES, (uint8_t)(front / 512));
}

static void fail_in(luacart *c, lua_State *L, const char *fn)   /* the error on L's stack */
{
    snprintf(c->error, sizeof c->error, "LUA ERROR IN %s():\n%s", fn, lua_tostring(L, -1));
    fprintf(stderr, "lua: %s\n", c->error);
    lua_pop(L, 1);
    c->failed = true;
    show_error(c);
}

static bool call(luacart *c, const char *fn)
{
    lua_State *L = c->L;
    if (lua_getglobal(L, fn) != LUA_TFUNCTION) { lua_pop(L, 1); return true; }
    if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        fail_in(c, L, fn);
        return false;
    }
    return true;
}

static void begin_frame(luacart *c)
{
    machine *m = c->m;
#ifdef MACHINE_CHIPS_EXTERNAL
    blit_flush(m);                              /* the finished frame is complete (core 1 keeps the order) */
#else
    luacart_vram_sync(m);                       /* the finished frame is complete */
#endif
    machine_io_write_internal(m, IO_L0_TILES, (uint8_t)((c->back ? BUF1 : BUF0) / 512));   /* show it */
    memcpy(&VRAM(m)[SHADOW], c->shadow, SHADOW_SIZE);   /* with its palette and sprites */
    c->back ^= 1;
    c->pad_prev = c->pad_now;
    c->pad_now = m->in.pad[0];
}

#ifdef MACHINE_CHIPS_EXTERNAL
/* The firmware starts a frame in two steps: the finished buffer shown, with its palette and sprites,
 * once core 1 has drawn the last frame's last line (luacart_begin_frame), then update() and draw()
 * once it has started the next (frame_hook) */
void luacart_begin_frame(luacart *c) { if (!c->failed) begin_frame(c); }

static void frame_hook(machine *m, void *ctx)
{
    luacart *c = ctx;
    if (c->failed) return;
    if (call(c, "update")) call(c, "draw");
}

/* The firmware runs Lua in real time, while core 1 draws, so the music's ticks and the raster
 * callback run ahead of core 1, their chip writes stamped with their own time (core 1 applies them
 * there): from luacart_poll, which the firmware calls while Lua is idle, and from a hook it sets
 * (luacart_interrupt, from a timer interrupt) while Lua runs. Core 1 draws a frame's first 16 lines at
 * once as the vertical blank starts, so the callbacks for those run from line 228 of the frame before
 * (TOP_FIRE: after every other line's, so a callback moving itself on runs in order); the others run
 * LEAD before their line. Line 0's writes land at the frame's very start (core 1 applies those after
 * the frame's palette and sprites are copied in, bus_frame) */
#define LEAD     (24 * CYCLES_PER_DVI_LINE)
#define TOP      (32 * CYCLES_PER_DVI_LINE)
#define TOP_FIRE ((int64_t)(456 - DVI_LINES) * CYCLES_PER_DVI_LINE)

static uint64_t next_music(luacart *c)          /* the next vertical blank after the last tick */
{
    uint64_t vb = (uint64_t)VBLANK_DVI_LINE * CYCLES_PER_DVI_LINE;
    uint64_t t = c->music_last + CYCLES_PER_FRAME - vb;
    return t / CYCLES_PER_FRAME * CYCLES_PER_FRAME + vb;
}

/* The callback's next run after the last (raster_last: the time its writes were stamped with): its
 * stamp (from a frame's start: line 0 at it, line n at the start of the DVI line before) and when it
 * runs */
static void next_raster(luacart *c, uint64_t *stamp_at, uint64_t *fire_at)
{
    int n = c->raster_line;
    int64_t so = n ? (int64_t)(2 * n - 1) * CYCLES_PER_DVI_LINE : 0;
    int64_t fo = so < TOP ? TOP_FIRE : so - LEAD;
    uint64_t k = (uint64_t)((int64_t)c->raster_last - so + CYCLES_PER_FRAME) / CYCLES_PER_FRAME;   /* first stamp after */
    *stamp_at = k * CYCLES_PER_FRAME + (uint64_t)so;
    *fire_at = (uint64_t)((int64_t)(k * CYCLES_PER_FRAME) + fo);
}

static bool raster_due(luacart *c, uint64_t now)
{
    if (c->raster_line < 0) return false;
    uint64_t st, fire;
    next_raster(c, &st, &fire);
    return now >= fire;
}

bool luacart_due(luacart *c)
{
    if (c->failed) return false;
    uint64_t now = luacart_now(c->m);
    return now + LEAD >= next_music(c) || raster_due(c, now);
}

static void stamp(luacart *c, uint64_t t) { if (c->m->now < t) c->m->now = t; }

/* L: the running thread (the hook's, or one waiting in vram_sync), or the main one while Lua is idle.
 * Errors in the callback end the cart: raised in the code L runs (raise), or shown */
static void poll(luacart *c, lua_State *L, bool raise)
{
    if (c->polling || c->failed) return;
    c->polling = true;
    uint64_t now = luacart_now(c->m);
    for (int n = 0; n < 4 && now + LEAD >= next_music(c); n++) {   /* a late frame catches up */
        c->music_last = next_music(c);
        stamp(c, c->music_last);
        music_tick(c);
    }
    if (now + LEAD >= next_music(c)) c->music_last = now;   /* too far behind: from here on */
    if (c->raster_last + CYCLES_PER_FRAME < now) c->raster_last = now;   /* (Lua stood still) */
    for (int n = 0; n < 32 && !c->failed && raster_due(c, now); n++) {   /* (it can move itself on) */
        uint64_t st, fire;
        next_raster(c, &st, &fire);
        c->raster_last = st;
        stamp(c, st);
        if (raster_call(c, L) != LUA_OK) {
            c->polling = false;
            if (raise) {                            /* (out of vram_sync too, if it was waiting) */
                c->wait_L = NULL;
                lua_pushfstring(L, "raster(): %s", lua_tostring(L, -1));
                lua_error(L);
            }
            fail_in(c, L, "raster");
            return;
        }
    }
    c->polling = false;
}

void luacart_poll(luacart *c) { poll(c, c->wait_L ? c->wait_L : c->L, c->wait_L != NULL); }

static void interrupt_hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    lua_sethook(L, NULL, 0, 0);
    poll(cart_of(L), L, true);
}

void luacart_interrupt(luacart *c) { lua_sethook(c->L, interrupt_hook, LUA_MASKCOUNT, 1); }
#else
static void clock_hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    luacart *c = cart_of(L);
    machine *m = c->m;
    m->now += LUA_CYCLES;
    m->prof[PROF_CPU] += LUA_CYCLES;
    blit_update(m);
    if (m->now >= c->line_end && lua_isyieldable(L))
        lua_yield(L, 0);
}

static int l_phase(lua_State *L) { cart_of(L)->phase = (int)lua_tointeger(L, 1); return 0; }

/* The emulator runs the raster callback for line n at the start of the DVI line before it (the one
 * before line 0 is the last of the frame before), as the picture shows a line as the chips stood when
 * it started */
static int raster_dvi_line(int n) { return (2 * n - 1 + DVI_LINES) % DVI_LINES; }

/* The frame's update() and draw() start in the vertical blank once the last frame's are done,
 * and run a line's worth of machine time at a time */
static void line_hook(machine *m, void *ctx, int dvi_line, uint64_t line_end)
{
    luacart *c = ctx;
    lua_State *L = c->L;
    if (c->failed) return;
    if (dvi_line == VBLANK_DVI_LINE) music_tick(c);
    if (c->raster_line >= 0
        && dvi_line == raster_dvi_line(c->raster_line)) {
        lua_sethook(L, clock_hook, LUA_MASKCOUNT, LUA_STEP);   /* its time counts, as Lua's */
        int st = raster_call(c, L);
        lua_sethook(L, NULL, 0, 0);
        if (st != LUA_OK) { fail_in(c, L, "raster"); return; }
    }
    if (!c->busy) {
        if (dvi_line != VBLANK_DVI_LINE) return;
        begin_frame(c);
        lua_settop(c->co, 0);                   /* a thread that finished takes a new function */
        lua_getfield(L, LUA_REGISTRYINDEX, "luacart.frame");
        lua_xmove(L, c->co, 1);
        c->busy = true;
    }
    if (m->now >= line_end) return;
    c->line_end = line_end;
    int n;
    int st = lua_resume(c->co, L, 0, &n);
    if (st == LUA_YIELD) { lua_pop(c->co, n); return; }
    if (st != LUA_OK) {
        snprintf(c->error, sizeof c->error, "LUA ERROR IN %s():\n%s", c->phase == 1 ? "update" : "draw",
                 lua_tostring(c->co, -1));
        fprintf(stderr, "lua: %s\n", c->error);
        c->failed = true;
        show_error(c);
    }
    c->busy = false;
}
#endif

static void setup_display(luacart *c)
{
    machine *m = c->m;
    luacart_vram_sync(m);
    uint8_t *vram = VRAM(m);
    memcpy(&c->shadow[0x1FA00 - SHADOW], palette_rgb565, 512);
    memset(&c->shadow[0x1FC00 - SHADOW], 0, 1024);   /* no sprites */
    memcpy(&vram[SHADOW], c->shadow, SHADOW_SIZE);
    memset(vram, 0, 2 * 38400);                 /* both bitmaps */
    machine_io_write_internal(m, IO_L0_CONFIG, 0x05);   /* bitmap, 4 bpp */
    machine_io_write_internal(m, IO_L0_TILES, 0);
    machine_io_write_internal(m, IO_L0_PAL, 0);
    machine_io_write_internal(m, IO_BORDER, 0);
    machine_io_write_internal(m, IO_DC_CTRL, 0x01 | 0x02 | 0x08);   /* display, layer 0, sprites */
}

luacart *luacart_start(machine *m, const char *source, size_t len, const char *name, const luacart_sound *snd,
                       char *err, size_t errlen)
{
    luacart *c = luacart_realloc(NULL, sizeof *c);
    if (!c) { snprintf(err, errlen, "out of memory"); return NULL; }
    memset(c, 0, sizeof *c);
    c->m = m;
    c->raster_line = -1;
    if (snd) {
        c->mus = snd->mus, c->mus_len = snd->mus ? snd->mus_len : 0;
        c->pcm = snd->pcm, c->pcm_len = snd->pcm ? snd->pcm_len : 0;
    }
    for (int i = 0; i < 96; i++) {                  /* as rom/gen_assets.py */
        double v = floor(440.0 * pow(2.0, (12 + i - 69) / 12.0) * 65536.0 / 22050.0 + 0.5);
        c->notes[i] = (uint16_t)(v > 65535 ? 65535 : v);
    }
#ifdef MACHINE_CHIPS_EXTERNAL
    c->music_last = luacart_now(m);
#endif
    c->L = lua_newstate(alloc, c);
    if (!c->L) { luacart_free(c); snprintf(err, errlen, "cannot create the Lua state"); return NULL; }
    lua_State *L = c->L;
    *(luacart **)lua_getextraspace(L) = c;

    static const luaL_Reg libs[] = {
        { LUA_GNAME, luaopen_base }, { LUA_STRLIBNAME, luaopen_string }, { LUA_TABLIBNAME, luaopen_table },
        { LUA_MATHLIBNAME, luaopen_math }, { LUA_UTF8LIBNAME, luaopen_utf8 }, { LUA_COLIBNAME, luaopen_coroutine },
    };
    for (size_t i = 0; i < sizeof libs / sizeof libs[0]; i++) {
        luaL_requiref(L, libs[i].name, libs[i].func, 1);
        lua_pop(L, 1);
    }
    /* the collector starts a cycle when the heap has grown by a quarter rather than doubled, so it
     * keeps below HEAP_LIMIT instead of running into it and collecting in an emergency (a cart
     * with over 96 KB live otherwise always would, and on the console a fragmented heap can then
     * fail); and works through a cycle at twice the default pace */
    lua_gc(L, LUA_GCINC, 125, 200, 0);
    /* base functions that reach outside the console */
    static const char *remove[] = { "dofile", "loadfile", "require", NULL };
    for (int i = 0; remove[i]; i++) { lua_pushnil(L); lua_setglobal(L, remove[i]); }
    (void)luaL_dostring(L, "math.randomseed(1)");     /* deterministic random numbers */

    static const luaL_Reg api[] = {
        { "peek", l_peek }, { "poke", l_poke }, { "peek16", l_peek16 }, { "poke16", l_poke16 },
        { "vpeek", l_vpeek }, { "vpoke", l_vpoke }, { "vcopy", l_vcopy }, { "vload", l_vload }, { "wait", l_wait },
        { "save", l_save }, { "saved", l_saved },
        { "cls", l_cls }, { "rect", l_rect }, { "line", l_line }, { "tri", l_tri }, { "text", l_text },
        { "pal", l_pal }, { "spr", l_spr }, { "sprdef", l_sprdef },
        { "btn", l_btn }, { "btnp", l_btnp }, { "sound", l_sound }, { "quiet", l_quiet }, { "frame", l_frame },
        { "music", l_music }, { "sfx", l_sfx }, { "sample", l_sample }, { "raster", l_raster },
        { NULL, NULL }
    };
    lua_pushglobaltable(L);
    luaL_setfuncs(L, api, 0);
    lua_pop(L, 1);
    static const struct { const char *name; int value; } consts[] = {
        { "B", PAD_B }, { "Y", PAD_Y }, { "SELECT", PAD_SELECT }, { "START", PAD_START }, { "UP", PAD_UP },
        { "DOWN", PAD_DOWN }, { "LEFT", PAD_LEFT }, { "RIGHT", PAD_RIGHT }, { "A", PAD_A }, { "X", PAD_X },
        { "L", PAD_L }, { "R", PAD_R },
    };
    for (size_t i = 0; i < sizeof consts / sizeof consts[0]; i++) {
        lua_pushinteger(L, consts[i].value);
        lua_setglobal(L, consts[i].name);
    }

    m->cpu.stopped = true;                      /* no 6502 in this personality */
    setup_display(c);
#ifdef MACHINE_CHIPS_EXTERNAL
    m->frame_hook = frame_hook;
#else
    lua_pushcfunction(L, l_phase);              /* a frame's work, run as a coroutine */
    luaL_loadstring(L, "local phase = ...\n"
                       "return function()\n"
                       "  if update then phase(1); update() end\n"
                       "  if draw then phase(2); draw() end\n"
                       "end");
    lua_insert(L, -2);
    lua_call(L, 1, 1);
    lua_setfield(L, LUA_REGISTRYINDEX, "luacart.frame");
    c->co = lua_newthread(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "luacart.thread");   /* kept from the collector */
    lua_sethook(c->co, clock_hook, LUA_MASKCOUNT, LUA_STEP);
    m->line_hook = line_hook;
#endif
    m->frame_hook_ctx = c;
    c->back = 1;                                /* buffer 0 is shown first */

    char chunk[48];
    snprintf(chunk, sizeof chunk, "=%s", name);  /* errors read "Title:4: ..." */
    if (luaL_loadbuffer(L, source, len, chunk) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
        snprintf(c->error, sizeof c->error, "LUA ERROR:\n%s", lua_tostring(L, -1));
        fprintf(stderr, "lua: %s\n", c->error);
        c->failed = true;
        show_error(c);
        return c;                               /* keep it: the error stays on screen */
    }
    call(c, "init");
    return c;
}

void luacart_stop(luacart *c)
{
    if (!c) return;
    if (c->m->frame_hook_ctx == c) { c->m->frame_hook = NULL; c->m->line_hook = NULL; c->m->frame_hook_ctx = NULL; }
    lua_close(c->L);
    luacart_free(c);
}
