/* VDP in the emulator: the registers and display list (vdp_regs.c) tied to
 * the machine: data-port contention with the blitter, SCANLINE from the CPU
 * clock, the mouse pointer sprite and the LINE interrupt. */
#include <string.h>
#include "machine.h"

#define SPRITE_ADDR   VDP_SPRITE_ADDR

void vdp_reset(machine *m)
{
    vdp_regs_reset(&m->vdp);
}

void vdp_data_write(machine *m, int port, uint8_t value)
{
    vdp_port_write(&m->vdp, port, value);
}

static int current_dvi_line(machine *m)
{
    uint64_t t = m->now - m->frame_base;
    int dl = (int)(t / CYCLES_PER_DVI_LINE);
    return dl >= DVI_LINES ? DVI_LINES - 1 : dl;
}

uint8_t vdp_read(machine *m, uint8_t r)
{
    if (r == 0x3 || r == 0x7) blit_flush(m);         /* never see VRAM half-written */
    return vdp_reg_read(&m->vdp, r, (r == 0xC || r == 0xD) ? current_dvi_line(m) : 0);
}

void vdp_write(machine *m, uint8_t r, uint8_t val)
{
    if (r == 0x3 || r == 0x7) blit_flush(m);
    vdp_reg_write(&m->vdp, r, val);
}

void vdp_begin_frame(machine *m)
{
    vdp *v = &m->vdp;
    vdp_dlist_begin(v);
    v->collisions = 0;
    if (m->in.mouse_ctrl & 2) {             /* sprite 127 follows the pointer */
        uint32_t a = SPRITE_ADDR + 127 * 8;
        v->vram[a + 2] = (uint8_t)m->in.mx;
        v->vram[a + 3] = (uint8_t)((m->in.mx >> 8) & 3);
        v->vram[a + 4] = (uint8_t)m->in.my;
        v->vram[a + 5] = (uint8_t)((m->in.my >> 8) & 3);
    }
}

static void dlist_io(void *ctx, uint8_t reg, uint8_t val)
{
    machine_io_write_internal((machine *)ctx, reg, val);
}

void vdp_render_line(machine *m, int y)
{
    vdp *v = &m->vdp;
    if (v->dc_ctrl & 0x10) vdp_dlist_line(v, y, dlist_io, m);
    if (y == v->line_cmp) machine_raise_irq(m, IRQ_LINE);
    uint32_t line[SCREEN_W];                /* two RGB565 pixels a word, left one low */
    vdp_compose_line_x2(v, y, line);
    memcpy(m->fb[y], line, sizeof line);
}
