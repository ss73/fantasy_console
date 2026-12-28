/* VDP: 128 KB VRAM behind two data ports, two tile/bitmap layers, 128
 * sprites, a 256-colour RGB565 palette and a copper-style display list.
 *
 * VRAM layout at boot: $1F000 font, $1F800 display list, $1FA00 palette
 * (256 x RGB565, little-endian), $1FC00 sprite attributes (128 x 8 bytes). */
#include <string.h>
#include "machine.h"

#define SPRITE_ADDR   VDP_SPRITE_ADDR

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

void vdp_render_line(machine *m, int y)
{
    vdp *v = &m->vdp;
    if (v->dc_ctrl & 0x10) run_display_list(m, y);
    if (y == v->line_cmp) machine_raise_irq(m, IRQ_LINE);
    vdp_compose_line(v, y, m->fb[y]);
}
