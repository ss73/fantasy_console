/* APU: 4 oscillator voices (pulse, triangle, sawtooth, noise; ADSR; sync and
 * ring modulation) and 2 PCM FIFO voices, mixed to mono at 22,050 Hz.
 *
 * The synth runs in lockstep with the CPU clock: every register access first
 * generates samples up to the current cycle, so note timing and FIFO levels
 * are exact and identical on every host. */
#include <string.h>
#include "machine.h"

/* Envelope times in milliseconds for nibble values 0-15 (decay and release
 * use three times these values). */
static const uint16_t attack_ms[16] = {
    2, 8, 16, 24, 38, 56, 68, 80, 100, 250, 500, 800, 1000, 3000, 5000, 8000
};

#define ENV_MAX 0xFFFFFFu

void apu_reset(machine *m)
{
    apu *a = &m->apu;
    uint64_t done = a->samples_done;
    memset(a, 0, sizeof *a);
    a->samples_done = done;         /* keep the sample clock aligned with the CPU */
    a->master_vol = 63;
    for (int i = 0; i < 6; i++) a->v[i].noise = 0x7FFFF8u;
}

static uint32_t env_step(uint16_t ms)
{
    uint32_t samples = (uint32_t)ms * APU_RATE / 1000;
    if (!samples) samples = 1;
    return ENV_MAX / samples;
}

static void env_tick(apu_voice *v)
{
    uint32_t sustain = (uint32_t)(v->sus_rel >> 4) * 0x111111u;
    switch (v->env_stage) {
    case 1: {
        uint32_t s = env_step(attack_ms[v->atk_dec >> 4]);
        if (v->env + s >= ENV_MAX) { v->env = ENV_MAX; v->env_stage = 2; }
        else v->env += s;
        break;
    }
    case 2: {
        uint32_t s = env_step((uint16_t)(attack_ms[v->atk_dec & 15] * 3));
        if (v->env <= sustain + s) { v->env = sustain; v->env_stage = 3; }
        else v->env -= s;
        break;
    }
    case 3: v->env = sustain; break;
    case 4: {
        uint32_t s = env_step((uint16_t)(attack_ms[v->sus_rel & 15] * 3));
        if (v->env <= s) { v->env = 0; v->env_stage = 0; }
        else v->env -= s;
        break;
    }
    default: break;
    }
}

static int32_t osc_sample(apu *a, int i)
{
    apu_voice *v = &a->v[i];
    apu_voice *prev = &a->v[(i + 3) & 3];
    uint32_t old = v->phase;
    v->phase += v->freq;
    uint32_t t = v->phase & 0xFFFF;

    if ((v->phase >> 12) != (old >> 12)) {          /* noise clock: 16 per cycle */
        uint32_t n = v->noise;
        uint32_t bit = ((n >> 22) ^ (n >> 17)) & 1;
        v->noise = ((n << 1) | bit) & 0x7FFFFF;
    }

    int32_t s;
    switch (v->wave & 3) {
    case 0: {
        uint32_t duty = ((uint32_t)(v->wave >> 4) + 1) * 2048;  /* 1/32 .. 16/32 */
        s = t < duty ? 32767 : -32768;
        break;
    }
    case 1: {
        int32_t tri = t < 32768 ? (int32_t)t * 2 - 32768 : (int32_t)(65535 - t) * 2 - 32768;
        if ((v->ctrl & 4) && (prev->phase & 0x8000)) tri = -tri - 1;   /* ring modulation */
        s = tri;
        break;
    }
    case 2: s = (int32_t)t - 32768; break;
    default: s = (int32_t)((v->noise >> 7) & 0xFFFF) - 32768; break;
    }
    env_tick(v);
    return (int32_t)(((int64_t)s * (v->env >> 8) / 0xFFFF) * v->volume / 63);
}

static int32_t pcm_sample(machine *m, int i)
{
    apu_voice *v = &m->apu.v[i];
    if (!v->fifo_count || !v->pcm_rate) return 0;
    bool loop = v->pcm_ctrl & 2;
    uint16_t idx = loop ? v->fifo_play : (uint16_t)((v->fifo_head + APU_PCM_FIFO - v->fifo_count) % APU_PCM_FIFO);
    int32_t s = (int32_t)v->fifo[idx] * 256;
    v->pcm_phase += v->pcm_rate;
    while (v->pcm_phase >= 256 && v->fifo_count) {
        v->pcm_phase -= 256;
        if (loop) {
            uint16_t first = (uint16_t)((v->fifo_head + APU_PCM_FIFO - v->fifo_count) % APU_PCM_FIFO);
            uint16_t off = (uint16_t)((v->fifo_play + APU_PCM_FIFO - first) % APU_PCM_FIFO);
            v->fifo_play = (uint16_t)(off + 1 >= v->fifo_count ? first : (v->fifo_play + 1) % APU_PCM_FIFO);
        } else {
            v->fifo_count--;
            if (v->fifo_count < APU_PCM_FIFO / 2 && !v->half_flag) {
                v->half_flag = true;
                machine_raise_irq(m, IRQ_APU);
            }
        }
    }
    return s * v->volume / 63;
}

void apu_run_to(machine *m, uint64_t cycle)
{
    apu *a = &m->apu;
    uint64_t target = cycle * APU_RATE / CPU_HZ;
    while (a->samples_done < target) {
        int32_t mix = 0;
        for (int i = 0; i < 4; i++) {
            apu_voice *v = &a->v[i];
            uint32_t before = v->phase;
            mix += osc_sample(a, i);
            /* hard sync: the next voice restarts when this one wraps */
            apu_voice *nx = &a->v[(i + 1) & 3];
            if ((nx->ctrl & 2) && v->phase < before) nx->phase = 0;
        }
        mix += pcm_sample(m, 4);
        mix += pcm_sample(m, 5);
        mix = mix / 3 * a->master_vol / 63;
        if (mix > 32767) mix = 32767;
        if (mix < -32768) mix = -32768;
        a->out[a->out_head] = (int16_t)mix;
        a->out_head = (a->out_head + 1) % APU_OUT_SIZE;
        if (a->out_count < APU_OUT_SIZE) a->out_count++;
        a->samples_done++;
    }
}

uint8_t apu_read(machine *m, uint8_t r)
{
    apu *a = &m->apu;
    apu_run_to(m, m->now);
    apu_voice *v = &a->v[a->voice_sel % 6];
    switch (r) {
    case 0x00: return a->voice_sel;
    case 0x01: return (uint8_t)v->freq;
    case 0x02: return (uint8_t)(v->freq >> 8);
    case 0x03: return v->volume;
    case 0x04: return v->pan;
    case 0x05: return v->wave;
    case 0x06: return v->atk_dec;
    case 0x07: return v->sus_rel;
    case 0x08: return v->ctrl;
    case 0x09: return v->pcm_rate;
    case 0x0B: return (uint8_t)((v->pcm_ctrl & 2) | (v->fifo_count < APU_PCM_FIFO / 2 ? 0x40 : 0) |
                                (v->fifo_count == 0 ? 0x80 : 0));
    case 0x0C: return a->master_vol;
    default: return 0;
    }
}

void apu_write(machine *m, uint8_t r, uint8_t val)
{
    apu *a = &m->apu;
    apu_run_to(m, m->now);
    apu_voice *v = &a->v[a->voice_sel % 6];
    switch (r) {
    case 0x00: a->voice_sel = val; break;
    case 0x01: v->freq = (uint16_t)((v->freq & 0xFF00) | val); break;
    case 0x02: v->freq = (uint16_t)((v->freq & 0x00FF) | (val << 8)); break;
    case 0x03: v->volume = val > 63 ? 63 : val; break;
    case 0x04: v->pan = val; break;
    case 0x05: v->wave = val; break;
    case 0x06: v->atk_dec = val; break;
    case 0x07: v->sus_rel = val; break;
    case 0x08:
        if ((val & 1) && !(v->ctrl & 1)) v->env_stage = 1;
        if (!(val & 1) && (v->ctrl & 1)) v->env_stage = 4;
        v->ctrl = val & 7;
        break;
    case 0x09: v->pcm_rate = val; break;
    case 0x0A:
        if (v->fifo_count < APU_PCM_FIFO) {
            v->fifo[v->fifo_head] = (int8_t)val;
            v->fifo_head = (uint16_t)((v->fifo_head + 1) % APU_PCM_FIFO);
            v->fifo_count++;
            if (v->fifo_count == 1) v->fifo_play = (uint16_t)((v->fifo_head + APU_PCM_FIFO - 1) % APU_PCM_FIFO);
            if (v->fifo_count >= APU_PCM_FIFO / 2) v->half_flag = false;
        }
        break;
    case 0x0B:
        if (val & 1) { v->fifo_count = 0; v->pcm_phase = 0; v->half_flag = false; }
        v->pcm_ctrl = val & 2;
        break;
    case 0x0C: a->master_vol = val > 63 ? 63 : val; break;
    default: break;
    }
}
