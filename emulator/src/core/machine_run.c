/* The emulator's frame loop: runs the CPU and chips one DVI line at a time,
 * renders each logical line as the CPU reaches it, and drains audio. The
 * Pico 2 firmware has its own (firmware/src/machine_pico.c). */
#include "machine.h"

/* ---- frame loop ----------------------------------------------------------- */
static void process_events(machine *m)
{
    machine_timers_update(m);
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
            if (m->line_hook)
                m->line_hook(m, m->frame_hook_ctx, dl, m->frame_base + (uint64_t)(dl + 1) * CYCLES_PER_DVI_LINE);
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

uint32_t machine_take_audio(machine *m, int16_t *dst, uint32_t max)
{
    apu *a = &m->apu;
    uint32_t n = a->out_count < max ? a->out_count : max;
    uint32_t tail = (a->out_head + APU_OUT_SIZE - a->out_count) % APU_OUT_SIZE;
    for (uint32_t i = 0; i < n; i++) dst[i] = a->out[(tail + i) % APU_OUT_SIZE];
    a->out_count -= n;
    return n;
}
