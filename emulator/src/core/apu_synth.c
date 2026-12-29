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

/* The envelopes are the SID's envelope generator, as reSID describes it (Dag Lem): an 8-bit
 * counter stepped once every "rate period" of a 1 MHz clock, the period picked by the nibble.
 * Attack counts up in a straight line, 2 ms to 8 s from 0 to 255. Decay and release count down
 * with the same periods, but skip steps as the level falls (every 2nd below 94, 4th below 55, 8th
 * below 27, 16th below 15, 30th below 7), a rough exponential: a note drops away quickly, then
 * lingers in a long quiet tail. Their nominal times, to the bottom, come out at about three times
 * the attack's (6 ms to 24 s). The rate counter is the SID's 15-bit one, which steps the envelope
 * when it reaches the period exactly: lower the period below where the counter already is and it
 * runs on round to 32,768 first, up to 33 ms with the envelope standing still. That is the SID's
 * "ADSR bug", which C64 music leans on (a drum's tail, held, then cut). */
static const uint16_t rate_period[16] = {
    9, 32, 63, 95, 149, 220, 267, 313, 392, 977, 1954, 3126, 3907, 11720, 19532, 31251
};
#define ENV_CYCLES ((uint32_t)(1000000.0 * 65536 / APU_RATE))   /* 1 MHz cycles a sample, 16.16 */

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
    filt_update(a);
}

static void env_tick(apu_voice *v)
{
    /* the counter runs all the time, as the SID's does; holding at the sustain level, or released
     * all the way, its steps change nothing */
    uint8_t nib = v->env_stage == 1 ? v->atk_dec >> 4 : (v->env_stage == 2 || v->env_stage == 3) ? v->atk_dec & 15
                                                                                               : v->sus_rel & 15;
    uint32_t period = (uint32_t)rate_period[nib] << 16;
    uint32_t before = v->env_acc;
    v->env_acc += ENV_CYCLES;
    for (;;) {                                      /* at most 5 steps a sample (attack 0) */
        if (before >= period || v->env_acc < period) {   /* not reaching the period from below */
            if (v->env_acc < (32768u << 16)) return;
            v->env_acc -= 32768u << 16;             /* round past the top */
            before = 0;
            continue;
        }
        v->env_acc -= period;
        before = 0;
        if (v->env_stage == 0 || v->env_stage == 3) continue;
        if (v->env_stage == 1) {
            if (++v->env >= 255) { v->env = 255; v->env_stage = 2; v->env_exp = 0; return; }
            continue;
        }
        uint32_t e = v->env;
        uint8_t skip = e > 93 ? 1 : e > 54 ? 2 : e > 26 ? 4 : e > 14 ? 8 : e > 6 ? 16 : 30;
        if (++v->env_exp < skip) continue;
        v->env_exp = 0;
        if (v->env_stage == 2 && e <= (uint32_t)(v->sus_rel >> 4) * 17) { v->env_stage = 3; return; }
        if (e == 0) { v->env_stage = 0; return; }   /* released all the way */
        v->env = e - 1;
    }
}

/* Band-limited steps (PolyBLEP, Valimaki and others): a pulse or sawtooth made of bare jumps at
 * 22,050 Hz folds every harmonic above 11 kHz back down as inharmonic fizz. Near a jump (within a
 * sample's travel, dt, of it) this returns the correction that rounds the step off over two
 * samples, for a jump from -32768 to +32768: t and dt in 65536ths of a cycle. Away from the jumps,
 * which is nearly always, it costs two comparisons; at them, one division. */
static __attribute__((noinline)) int32_t blep(uint32_t t, uint32_t dt)
{
    if (t < dt) {                                   /* just after the jump */
        uint32_t x = (t << 16) / dt;                /* 0..65535 */
        return (int32_t)(2 * x - (x * x >> 16)) / 2 - 32768;
    }
    if (65536 - t < dt) {                           /* just before it */
        uint32_t x = ((65536 - t) << 16) / dt;
        return 32768 - (int32_t)(2 * x - (x * x >> 16)) / 2;
    }
    return 0;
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
    case 0: {                                       /* up at 0, down at the width */
        uint32_t w = (uint32_t)v->pw << 8;
        s = t < w ? 32767 : -32768;
        if (v->freq && w) s += blep(t, v->freq) - blep((t - w) & 0xFFFF, v->freq);
        break;
    }
    case 1: {
        int32_t tri = t < 32768 ? (int32_t)t * 2 - 32768 : (int32_t)(65535 - t) * 2 - 32768;
        if ((v->ctrl & 4) && (prev->phase & 0x8000)) tri = -tri - 1;   /* ring modulation */
        s = tri;
        break;
    }
    case 2: s = (int32_t)t - 32768 - (v->freq ? blep(t, v->freq) : 0); break;
    default: s = (int32_t)((v->noise >> 7) & 0xFFFF) - 32768; break;
    }
    if (s > 32767) s = 32767;                       /* (a narrow pulse's two corrections can meet) */
    if (s < -32768) s = -32768;
    env_tick(v);
    /* |s| <= 32768 and env <= 255, so the product fits in 32 bits */
    return s * (int32_t)v->env / 255 * v->volume / 63;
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
    /* the C64's output capacitor, as a first-order high-pass at about 14 Hz: a pulse wave's DC,
     * which shifts as notes start and stop, would otherwise thump */
    a->dc_y += (mix - a->dc_x) * 256 - (a->dc_y >> 8);
    a->dc_x = mix;
    mix = a->dc_y >> 8;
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
