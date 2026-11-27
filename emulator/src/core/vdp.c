/* VDP: 128 KB VRAM behind two data ports, two tile/bitmap layers, 128
 * sprites, a 256-colour RGB565 palette and a copper-style display list.
 *
 * VRAM layout at boot: $1F000 font, $1F800 display list, $1FA00 palette
 * (256 x RGB565, little-endian), $1FC00 sprite attributes (128 x 8 bytes). */
#include <string.h>
#include "machine.h"

#define PALETTE_ADDR  0x1FA00
#define SPRITE_ADDR   0x1FC00

static const uint16_t step_table[16] = {
    0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 320, 640, 40, 80, 160, 512
};

void vdp_reset(machine *m)
{
    vdp *v = &m->vdp;
    v->addr[0] = v->addr[1] = 0;
    v->addr_hi[0] = v->addr_hi[1] = 0;
    v->dc_ctrl = 0;
    v->border = 0;
    v->line_cmp = 0xFFFF;
    v->dlist_base = 0x1F800 / 4;
    memset(v->layer, 0, sizeof v->layer);
    v->collisions = 0;
    v->dlist_done = true;
}

static void port_step(vdp *v, int port)
{
    uint32_t step = step_table[v->addr_hi[port] >> 4];
    if (v->addr_hi[port] & 0x08) v->addr[port] -= step;
    else v->addr[port] += step;
    v->addr[port] &= VRAM_SIZE - 1;
    v->addr_hi[port] = (uint8_t)((v->addr_hi[port] & 0xFE) | (v->addr[port] >> 16));
}

void vdp_data_write(machine *m, int port, uint8_t value)
{
    vdp *v = &m->vdp;
    v->vram[v->addr[port]] = value;
    port_step(v, port);
}

static int current_dvi_line(machine *m)
{
    uint64_t t = m->now - m->frame_base;
    int dl = (int)(t / CYCLES_PER_DVI_LINE);
    return dl >= DVI_LINES ? DVI_LINES - 1 : dl;
}

uint8_t vdp_read(machine *m, uint8_t r)
{
    vdp *v = &m->vdp;
    if (r >= 0x10) {
        vdp_layer *l = &v->layer[(r - 0x10) >> 3];
        switch (r & 7) {
        case 0: return (uint8_t)l->scroll_x;
        case 1: return (uint8_t)(l->scroll_x >> 8);
        case 2: return (uint8_t)l->scroll_y;
        case 3: return (uint8_t)(l->scroll_y >> 8);
        case 4: return l->config;
        case 5: return l->map_base;
        case 6: return l->tile_base;
        default: return l->pal_ofs;
        }
    }
    switch (r) {
    case 0x0: return (uint8_t)v->addr[0];
    case 0x1: return (uint8_t)(v->addr[0] >> 8);
    case 0x2: return v->addr_hi[0];
    case 0x4: return (uint8_t)v->addr[1];
    case 0x5: return (uint8_t)(v->addr[1] >> 8);
    case 0x6: return v->addr_hi[1];
    case 0x3: case 0x7: {
        int port = r >> 2;
        blit_flush(m);                      /* never see VRAM half-written */
        uint8_t val = v->vram[v->addr[port]];
        port_step(v, port);
        return val;
    }
    case 0x8: return v->dc_ctrl;
    case 0x9: return v->border;
    case 0xA: return (uint8_t)v->line_cmp;
    case 0xB: return (uint8_t)(v->line_cmp >> 8);
    case 0xC: return (uint8_t)(current_dvi_line(m) >> 1);
    case 0xD: {
        int dl = current_dvi_line(m);
        return (uint8_t)(((dl >> 1) >> 8) | (dl >= VBLANK_DVI_LINE ? 0x80 : 0));
    }
    case 0xE: return (uint8_t)v->dlist_base;
    case 0xF: return (uint8_t)(v->dlist_base >> 8);
    default: return 0;
    }
}

void vdp_write(machine *m, uint8_t r, uint8_t val)
{
    vdp *v = &m->vdp;
    if (r >= 0x10) {
        vdp_layer *l = &v->layer[(r - 0x10) >> 3];
        switch (r & 7) {
        case 0: l->scroll_x = (uint16_t)((l->scroll_x & 0x0F00) | val); break;
        case 1: l->scroll_x = (uint16_t)((l->scroll_x & 0x00FF) | ((val & 0x0F) << 8)); break;
        case 2: l->scroll_y = (uint16_t)((l->scroll_y & 0x0F00) | val); break;
        case 3: l->scroll_y = (uint16_t)((l->scroll_y & 0x00FF) | ((val & 0x0F) << 8)); break;
        case 4: l->config = val; break;
        case 5: l->map_base = val; break;
        case 6: l->tile_base = val; break;
        default: l->pal_ofs = val; break;
        }
        return;
    }
    switch (r) {
    case 0x0: v->addr[0] = (v->addr[0] & 0x1FF00) | val; break;
    case 0x1: v->addr[0] = (v->addr[0] & 0x100FF) | ((uint32_t)val << 8); break;
    case 0x2: v->addr_hi[0] = val; v->addr[0] = (v->addr[0] & 0xFFFF) | ((uint32_t)(val & 1) << 16); break;
    case 0x4: v->addr[1] = (v->addr[1] & 0x1FF00) | val; break;
    case 0x5: v->addr[1] = (v->addr[1] & 0x100FF) | ((uint32_t)val << 8); break;
    case 0x6: v->addr_hi[1] = val; v->addr[1] = (v->addr[1] & 0xFFFF) | ((uint32_t)(val & 1) << 16); break;
    case 0x3: case 0x7:
        blit_flush(m);
        vdp_data_write(m, r >> 2, val);
        break;
    case 0x8: v->dc_ctrl = val & 0x1F; break;
    case 0x9: v->border = val; break;
    case 0xA: v->line_cmp = (uint16_t)((v->line_cmp & 0xFF00) | val); break;
    case 0xB: v->line_cmp = (uint16_t)((v->line_cmp & 0x00FF) | (val << 8)); break;
    case 0xE: v->dlist_base = (uint16_t)((v->dlist_base & 0xFF00) | val); break;
    case 0xF: v->dlist_base = (uint16_t)((v->dlist_base & 0x00FF) | (val << 8)); break;
    default: break;
    }
}

void vdp_begin_frame(machine *m)
{
    vdp *v = &m->vdp;
    v->dlist_ptr = ((uint32_t)v->dlist_base * 4) & (VRAM_SIZE - 1);
    v->dlist_done = false;
    v->collisions = 0;
    if (m->in.mouse_ctrl & 2) {             /* sprite 127 follows the pointer */
        uint32_t a = SPRITE_ADDR + 127 * 8;
        v->vram[a + 2] = (uint8_t)m->in.mx;
        v->vram[a + 3] = (uint8_t)((m->in.mx >> 8) & 3);
        v->vram[a + 4] = (uint8_t)m->in.my;
        v->vram[a + 5] = (uint8_t)((m->in.my >> 8) & 3);
    }
}

/* Applies display-list entries for line y: (line16, I/O register, value),
 * sorted by line, terminated by line $FFFF. */
static void run_display_list(machine *m, int y)
{
    vdp *v = &m->vdp;
    for (int guard = 0; guard < 4096 && !v->dlist_done; guard++) {
        const uint8_t *e = &v->vram[v->dlist_ptr];
        uint16_t line = (uint16_t)(e[0] | (e[1] << 8));
        if (line == 0xFFFF) { v->dlist_done = true; break; }
        if (line > y) break;
        v->dlist_ptr = (v->dlist_ptr + 4) & (VRAM_SIZE - 1);
        if (line == y) machine_io_write_internal(m, e[2], e[3]);
    }
}

static inline uint8_t tile_pixel(const uint8_t *vram, uint32_t base, int bpp, int index)
{
    uint32_t bit = (uint32_t)index * (uint32_t)bpp;
    uint8_t b = vram[(base + (bit >> 3)) & (VRAM_SIZE - 1)];
    int shift = 8 - bpp - (int)(bit & 7);
    return (uint8_t)((b >> shift) & ((1 << bpp) - 1));
}

static void render_layer(machine *m, int n, int y, uint8_t *out)
{
    const vdp *v = &m->vdp;
    const vdp_layer *l = &v->layer[n];
    int bpp = 1 << ((l->config >> 1) & 3);
    uint8_t pal = (uint8_t)(l->pal_ofs << 4);

    if (l->config & 1) {                    /* bitmap, 320 wide */
        uint32_t row = (uint32_t)SCREEN_W * (uint32_t)bpp / 8;
        uint32_t base = (uint32_t)l->tile_base * 512 + (uint32_t)y * row;
        for (int x = 0; x < SCREEN_W; x++) {
            uint8_t p = tile_pixel(v->vram, base, bpp, x);
            out[x] = p ? (bpp == 8 ? p : bpp == 1 ? l->pal_ofs : (uint8_t)(pal + p)) : 0;
        }
        return;
    }

    int tw = (l->config & 8) ? 16 : 8;
    int tshift = (l->config & 8) ? 4 : 3;
    int mapw = 32 << ((l->config >> 4) & 3);
    int maph = 32 << ((l->config >> 6) & 3);
    uint32_t map = (uint32_t)l->map_base * 512;
    uint32_t tiles = (uint32_t)l->tile_base * 512;
    uint32_t tile_bytes = (uint32_t)(tw * tw * bpp / 8);
    int py = (y + l->scroll_y) & ((maph << tshift) - 1);
    int ty = py & (tw - 1);
    uint32_t map_row = map + (uint32_t)((py >> tshift) * mapw) * 2;

    for (int x = 0; x < SCREEN_W; x++) {
        int px = (x + l->scroll_x) & ((mapw << tshift) - 1);
        uint32_t ca = (map_row + (uint32_t)(px >> tshift) * 2) & (VRAM_SIZE - 1);
        uint16_t cell = (uint16_t)(v->vram[ca] | (v->vram[(ca + 1) & (VRAM_SIZE - 1)] << 8));
        int tx = px & (tw - 1);
        int ry = ty;
        if (cell & 0x0400) tx = tw - 1 - tx;
        if (cell & 0x0800) ry = tw - 1 - ry;
        uint8_t p = tile_pixel(v->vram, tiles + (cell & 0x3FF) * tile_bytes, bpp, ry * tw + tx);
        if (!p) out[x] = 0;
        else if (bpp == 1) out[x] = (uint8_t)(cell >> 12);      /* 1 bpp: nibble = colour 0-15 */
        else if (bpp == 8) out[x] = p;
        else out[x] = (uint8_t)(((cell >> 12) << 4) + p);
    }
}

static void render_sprites(machine *m, int y, uint8_t *col, uint8_t *depth)
{
    vdp *v = &m->vdp;
    uint8_t mask[SCREEN_W];
    memset(mask, 0, sizeof mask);
    int count = 0, pixels = 0;

    for (int i = 0; i < 128; i++) {
        const uint8_t *a = &v->vram[SPRITE_ADDR + i * 8];
        int d = (a[6] >> 2) & 3;
        if (!d) continue;
        int w = 8 << (a[7] & 3), h = 8 << ((a[7] >> 2) & 3);
        int sx = (a[2] | (a[3] << 8)) & 0x3FF; if (sx & 0x200) sx -= 0x400;
        int sy = (a[4] | (a[5] << 8)) & 0x3FF; if (sy & 0x200) sy -= 0x400;
        if (y < sy || y >= sy + h) continue;
        if (++count > 64 || (pixels += w) > 512) break;   /* per-line limits */

        int row = y - sy;
        if (a[6] & 2) row = h - 1 - row;
        uint32_t gfx = (uint32_t)((a[0] | (a[1] << 8)) & 0x0FFF) * 32;
        int bpp = (a[1] & 0x80) ? 8 : 4;
        uint8_t pal = (uint8_t)(a[7] & 0xF0);
        uint8_t cmask = (uint8_t)(a[6] >> 4);

        for (int c = 0; c < w; c++) {
            int x = sx + c;
            if (x < 0 || x >= SCREEN_W) continue;
            int tx = (a[6] & 1) ? w - 1 - c : c;
            uint8_t p = tile_pixel(v->vram, gfx, bpp, row * w + tx);
            if (!p) continue;
            if (depth[x]) {                 /* lower index already drawn here */
                v->collisions |= (uint8_t)(mask[x] & cmask);
                continue;
            }
            col[x] = bpp == 8 ? p : (uint8_t)(pal + p);
            depth[x] = (uint8_t)d;
            mask[x] = cmask;
        }
    }
}

void vdp_render_line(machine *m, int y)
{
    vdp *v = &m->vdp;
    if (v->dc_ctrl & 0x10) run_display_list(m, y);
    if (y == v->line_cmp) machine_raise_irq(m, IRQ_LINE);

    uint16_t *dst = m->fb[y];
    if (!(v->dc_ctrl & 1)) {
        memset(dst, 0, SCREEN_W * sizeof *dst);
        return;
    }

    uint8_t l0[SCREEN_W], l1[SCREEN_W], sc[SCREEN_W], sd[SCREEN_W];
    if (v->dc_ctrl & 2) render_layer(m, 0, y, l0); else memset(l0, 0, sizeof l0);
    if (v->dc_ctrl & 4) render_layer(m, 1, y, l1); else memset(l1, 0, sizeof l1);
    memset(sd, 0, sizeof sd);
    if (v->dc_ctrl & 8) render_sprites(m, y, sc, sd);

    const uint8_t *pal = &v->vram[PALETTE_ADDR];
    for (int x = 0; x < SCREEN_W; x++) {
        uint8_t c = v->border;              /* backdrop */
        if (sd[x] == 1) c = sc[x];
        if (l0[x]) c = l0[x];
        if (sd[x] == 2) c = sc[x];
        if (l1[x]) c = l1[x];
        if (sd[x] == 3) c = sc[x];
        dst[x] = (uint16_t)(pal[c * 2] | (pal[c * 2 + 1] << 8));
    }
}
