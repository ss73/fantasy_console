/* VDP registers $9F20-$9F3F and the display list, as a function of the VDP
 * state alone. The emulator wraps this in vdp.c (blitter contention, the
 * CPU's position for SCANLINE, the LINE interrupt); the Pico 2 firmware calls
 * it on core 1 with the CPU's writes, so both see the same registers.
 *
 * VRAM layout at boot: $1F000 font, $1F800 display list, $1FA00 palette
 * (256 x RGB565, little-endian), $1FC00 sprite attributes (128 x 8 bytes). */
#include <string.h>
#include "machine.h"

static const uint16_t step_table[16] = {
    0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 320, 640, 40, 80, 160, 512
};

void vdp_regs_reset(vdp *v)
{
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

void vdp_port_write(vdp *v, int port, uint8_t value)
{
    v->vram[v->addr[port]] = value;
    port_step(v, port);
}

uint8_t vdp_reg_read(vdp *v, uint8_t r, int dvi_line)
{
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
        uint8_t val = v->vram[v->addr[port]];
        port_step(v, port);
        return val;
    }
    case 0x8: return v->dc_ctrl;
    case 0x9: return v->border;
    case 0xA: return (uint8_t)v->line_cmp;
    case 0xB: return (uint8_t)(v->line_cmp >> 8);
    case 0xC: return (uint8_t)(dvi_line >> 1);
    case 0xD: return (uint8_t)(((dvi_line >> 1) >> 8) | (dvi_line >= VBLANK_DVI_LINE ? 0x80 : 0));
    case 0xE: return (uint8_t)v->dlist_base;
    case 0xF: return (uint8_t)(v->dlist_base >> 8);
    default: return 0;
    }
}

void vdp_reg_write(vdp *v, uint8_t r, uint8_t val)
{
    if (r >= 0x10) {
        vdp_layer *l = &v->layer[(r - 0x10) >> 3];
        switch (r & 7) {
        case 0: l->scroll_x = (uint16_t)((l->scroll_x & 0x8F00) | val); break;
        case 1: l->scroll_x = (uint16_t)((l->scroll_x & 0x00FF) | ((val & (r & 8 ? 0x8F : 0x0F)) << 8)); break;   /* L1 bit 7: hi-res */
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
    case 0x3: case 0x7: vdp_port_write(v, r >> 2, val); break;
    case 0x8: v->dc_ctrl = val; break;
    case 0x9: v->border = val; break;
    case 0xA: v->line_cmp = (uint16_t)((v->line_cmp & 0xFF00) | val); break;
    case 0xB: v->line_cmp = (uint16_t)((v->line_cmp & 0x00FF) | (val << 8)); break;
    case 0xE: v->dlist_base = (uint16_t)((v->dlist_base & 0xFF00) | val); break;
    case 0xF: v->dlist_base = (uint16_t)((v->dlist_base & 0x00FF) | (val << 8)); break;
    default: break;
    }
}

void vdp_dlist_begin(vdp *v)
{
    v->dlist_ptr = ((uint32_t)v->dlist_base * 4) & (VRAM_SIZE - 1);
    v->dlist_done = false;
}

/* Applies display-list entries for line y: (line16, I/O register, value),
 * sorted by line, terminated by line $FFFF. Each write goes to io_write as a
 * low byte of $9Fxx, since an entry can reach any chip. */
void vdp_dlist_line(vdp *v, int y, void (*io_write)(void *ctx, uint8_t reg, uint8_t val), void *ctx)
{
    for (int guard = 0; guard < 4096 && !v->dlist_done; guard++) {
        const uint8_t *e = &v->vram[v->dlist_ptr];
        uint16_t line = (uint16_t)(e[0] | (e[1] << 8));
        if (line == 0xFFFF) { v->dlist_done = true; break; }
        if (line > y) break;
        v->dlist_ptr = (v->dlist_ptr + 4) & (VRAM_SIZE - 1);
        if (line == y) io_write(ctx, e[2], e[3]);
    }
}
