/* APU synth: 4 oscillator voices (pulse, triangle, sawtooth, noise; ADSR;
 * sync and ring modulation) and 2 PCM FIFO voices, mixed to mono at 22,050 Hz,
 * any of them through a resonant low/band/high-pass filter.
 *
 * It needs only the apu struct, so the Pico 2 firmware runs this file on its
 * own on core 1; apu.c ties it to the CPU clock and the interrupt line in the
 * emulator. Per sample it uses only table lookups and 32-bit arithmetic with
 * constant divisors, which the M33 does without a division routine. */
#include <string.h>
#include "machine.h"
#include "apu_tables.h"

/* Envelope times in milliseconds for nibble values 0-15 (decay and release
 * use three times these values). */
static const uint16_t attack_ms[16] = {
    2, 8, 16, 24, 38, 56, 68, 80, 100, 250, 500, 800, 1000, 3000, 5000, 8000
};

#define ENV_MAX 0xFFFFFFu

/* envelope increment per sample: [0] attack, [1] decay and release */
static uint32_t env_steps[2][16];

static uint32_t env_step(uint32_t ms)
{
    uint32_t samples = ms * APU_RATE / 1000;
    if (!samples) samples = 1;
    return ENV_MAX / samples;
}

static void tables_init(void)
{
    if (env_steps[0][0]) return;
    for (int n = 0; n < 16; n++) {
        env_steps[0][n] = env_step(attack_ms[n]);
        env_steps[1][n] = env_step((uint32_t)attack_ms[n] * 3);
    }
}

/* The filter: a state-variable filter in its zero-delay-feedback form (Zavalishin, Simper), which
 * stays stable and keeps its tuning right up to the top cutoff. Coefficients change only when the
 * registers do; per sample it takes six 32 x 32 -> 64-bit multiplies. */
static void filt_update(apu *a)
{
    int n = a->filt_cut & 2047;
    int64_t g0 = filt_g[n >> 3], g1 = filt_g[(n >> 3) + 1];
    int64_t g = g0 + (g1 - g0) * (n & 7) / 8;
    int64_t k = filt_k[a->filt_mode >> 4];
    int64_t a1 = ((int64_t)1 << 48) / (((int64_t)1 << 24) + ((g * (g + k)) >> 24));
    int64_t a2 = (g * a1) >> 24;
    a->f_a1 = (int32_t)a1;
    a->f_a2 = (int32_t)a2;
    a->f_a3 = (int32_t)((g * a2) >> 24);
    a->f_k = (int32_t)k;
}

static int32_t filt_sample(apu *a, int32_t v0)
{
    int64_t ic1 = a->f_ic1, ic2 = a->f_ic2;
    int64_t v3 = v0 - ic2;
    int64_t v1 = (a->f_a1 * ic1 + a->f_a2 * v3) >> 24;              /* band-pass */
    int64_t v2 = ic2 + ((a->f_a2 * ic1 + a->f_a3 * v3) >> 24);      /* low-pass */
    a->f_ic1 = (int32_t)(2 * v1 - ic1);
    a->f_ic2 = (int32_t)(2 * v2 - ic2);
    int64_t out = 0;
    if (a->filt_mode & 1) out += v2;
    if (a->filt_mode & 2) out += v1;
    if (a->filt_mode & 4) out += v0 - ((a->f_k * v1) >> 24) - v2;   /* high-pass */
    return (int32_t)out;
}

void apu_synth_reset(apu *a)
{
    uint64_t done = a->samples_done;
    memset(a, 0, sizeof *a);
    a->samples_done = done;         /* keep the sample clock aligned with the CPU */
    a->master_vol = 63;
    for (int i = 0; i < 6; i++) {
        a->v[i].noise = 0x7FFFF8u;
        a->v[i].pw = 8;             /* WAVE 0's width, 1/32 */
    }
    tables_init();
    filt_update(a);
}

static void env_tick(apu_voice *v)
{
    uint32_t sustain = (uint32_t)(v->sus_rel >> 4) * 0x111111u;
    switch (v->env_stage) {
    case 1: {
        uint32_t s = env_steps[0][v->atk_dec >> 4];
        if (v->env + s >= ENV_MAX) { v->env = ENV_MAX; v->env_stage = 2; }
        else v->env += s;
        break;
    }
    case 2: {
        uint32_t s = env_steps[1][v->atk_dec & 15];
        if (v->env <= sustain + s) { v->env = sustain; v->env_stage = 3; }
        else v->env -= s;
        break;
    }
    case 3: v->env = sustain; break;
    case 4: {
        uint32_t s = env_steps[1][v->sus_rel & 15];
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
        s = t < (uint32_t)v->pw << 8 ? 32767 : -32768;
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
    /* |s| <= 32768 and env >> 8 <= 0xFFFF, so the product fits in 32 bits */
    return s * (int32_t)(v->env >> 8) / 0xFFFF * v->volume / 63;
}

/* One PCM voice's sample; sets *half when its FIFO drops below half full */
static int32_t pcm_sample(apu_voice *v, bool *half)
{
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
                *half = true;
            }
        }
    }
    return s * v->volume / 63;
}

void apu_synth_pcm_tick(apu *a, bool *half)
{
    pcm_sample(&a->v[4], half);
    pcm_sample(&a->v[5], half);
}

int16_t apu_synth_sample(apu *a, bool *half)
{
    int32_t mix = 0, filt = 0;
    uint8_t route = a->filt_route;
    for (int i = 0; i < 4; i++) {
        apu_voice *v = &a->v[i];
        uint32_t before = v->phase;
        int32_t s = osc_sample(a, i);
        if (route & (1 << i)) filt += s; else mix += s;
        /* hard sync: the next voice restarts when this one wraps */
        apu_voice *nx = &a->v[(i + 1) & 3];
        if ((nx->ctrl & 2) && ((v->phase ^ before) & 0xFFFF0000u)) nx->phase = 0;   /* a new cycle */
    }
    int32_t p4 = pcm_sample(&a->v[4], half), p5 = pcm_sample(&a->v[5], half);
    if (route & 0x10) filt += p4; else mix += p4;
    if (route & 0x20) filt += p5; else mix += p5;
    if (route & 0x3F) mix += filt_sample(a, filt);
    mix = mix / 3 * a->master_vol / 63;
    if (mix > 32767) mix = 32767;
    if (mix < -32768) mix = -32768;
    return (int16_t)mix;
}

uint8_t apu_synth_read(const apu *a, uint8_t r)
{
    const apu_voice *v = &a->v[a->voice_sel % 6];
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
    case 0x0D: return v->pw;
    case 0x0E: return (uint8_t)a->filt_cut;
    case 0x0F: return (uint8_t)(a->filt_cut >> 8);
    case 0x10: return a->filt_mode;
    case 0x11: return a->filt_route;
    default: return 0;
    }
}

void apu_synth_write(apu *a, uint8_t r, uint8_t val)
{
    apu_voice *v = &a->v[a->voice_sel % 6];
    switch (r) {
    case 0x00: a->voice_sel = val; break;
    case 0x01: v->freq = (uint16_t)((v->freq & 0xFF00) | val); break;
    case 0x02: v->freq = (uint16_t)((v->freq & 0x00FF) | (val << 8)); break;
    case 0x03: v->volume = val > 63 ? 63 : val; break;
    case 0x04: v->pan = val; break;
    case 0x05:
        v->wave = val;
        v->pw = (uint8_t)(((val >> 4) + 1) * 8);    /* 8/256 .. 128/256 */
        break;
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
    case 0x0D: v->pw = val; break;
    case 0x0E: a->filt_cut = (uint16_t)((a->filt_cut & 0x700) | val); filt_update(a); break;
    case 0x0F: a->filt_cut = (uint16_t)((a->filt_cut & 0xFF) | ((val & 7) << 8)); filt_update(a); break;
    case 0x10: a->filt_mode = val & 0xF7; filt_update(a); break;
    case 0x11: a->filt_route = val & 0x3F; break;
    default: break;
    }
}
