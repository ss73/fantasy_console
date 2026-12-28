/* APU in the emulator: the synth in apu_synth.c run in lockstep with the CPU
 * clock. Every register access first generates samples up to the current
 * cycle, so note timing and FIFO levels are exact and identical on every
 * host; a PCM FIFO dropping below half full raises the APU interrupt. */
#include "machine.h"

void apu_reset(machine *m)
{
    apu_synth_reset(&m->apu);
}

void apu_run_to(machine *m, uint64_t cycle)
{
    apu *a = &m->apu;
    uint64_t target = cycle * APU_RATE / CYCLES_PER_SECOND;
    while (a->samples_done < target) {
        bool half = false;
        int16_t s = apu_synth_sample(a, &half);
        if (half) machine_raise_irq(m, IRQ_APU);
        a->out[a->out_head] = s;
        a->out_head = (a->out_head + 1) % APU_OUT_SIZE;
        if (a->out_count < APU_OUT_SIZE) a->out_count++;
        a->samples_done++;
    }
}

uint8_t apu_read(machine *m, uint8_t r)
{
    apu_run_to(m, m->now);
    return apu_synth_read(&m->apu, r);
}

void apu_write(machine *m, uint8_t r, uint8_t val)
{
    apu_run_to(m, m->now);
    apu_synth_write(&m->apu, r, val);
}
