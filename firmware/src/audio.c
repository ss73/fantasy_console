// The APU on core 1: the emulator's synth (apu_synth.c) fills a ring of 22,050 Hz samples a little
// ahead of the HDMI output, which core 0's data-island builder drains.
//
// With a program on core 0 (audio_use_bus), its APU writes come through bus.c. Sample k is CPU
// cycle origin + k x 2,540 / 7 (22,050 a second at 254 cycles a line, 31,500 lines a second), the
// origin set by the program (audio_bus_start), and a write applies before the first sample whose
// cycle is past it, the emulator's rule. Sample 0 is placed in the ring a frame later than its CPU
// cycle is shown on screen, so the program has a frame's slack before a sample waits for it. Otherwise a short jingle written straight into the APU's
// registers checks every kind of voice: a pulse lead, a triangle bass, noise hi-hats and a PCM kick
// drum through a FIFO. It plays once in full, then each part on its own, with a caption.

#include "audio.h"

#include <math.h>
#include <string.h>

#include "bus.h"
#include "fast.h"
#include "hardware/structs/m33.h"
#include "hardware/sync.h"
#include "machine.h"
#include "pico.h"

#define RING 512                                       // samples; a power of two
#define AHEAD 160                                      // keep this many ready (7 ms)

static apu a;
static int16_t ring[RING];
static volatile uint32_t head, tail;                   // head written by core 1, tail by core 0
static int16_t last;
static volatile uint8_t gain = 16;                     // output volume in 16ths (the system menu's)
static volatile uint32_t underruns;
static uint32_t cyc_sum, cyc_n;
static volatile uint32_t fill_max;                     // the longest single fill, for audio_fill_max
static volatile uint32_t cyc_avg;
static const char *caption = "";
static bool use_bus;
static volatile bool reanchor;                         // core 0 set a new origin
static bool anchored;
static uint64_t origin;                                // CPU cycle of sample 0
static int64_t kofs;                                   // ring position of sample 0, once anchored

void audio_use_bus(void) {
    use_bus = true;
}

void audio_bus_start(uint64_t cycle) {
    bus_audio_origin(cycle);
    origin = cycle;
    __dmb();
    reanchor = true;
    while (reanchor)                                   // core 1 takes it at its next frame
        tight_loop_contents();
}

// ---- register writes, as a CPU would make them

enum { VOICE_SEL, FREQ_LO, FREQ_HI, VOLUME, PAN, WAVE, ATK_DEC, SUS_REL, CTRL, PCM_RATE, PCM_DATA,
       PCM_CTRL, MASTER_VOL };

static void reg(uint8_t r, uint8_t v) {
    apu_synth_write(&a, r, v);
}

static void voice(int n, uint8_t wave, uint8_t vol, uint8_t ad, uint8_t sr) {
    reg(VOICE_SEL, (uint8_t)n);
    reg(WAVE, wave); reg(VOLUME, vol); reg(ATK_DEC, ad); reg(SUS_REL, sr);
}

static uint16_t note_freq[128];                        // MIDI note to FREQ (value x 22,050 / 65,536 Hz)

static void note(int n, int midi) {
    reg(VOICE_SEL, (uint8_t)n);
    reg(FREQ_LO, (uint8_t)note_freq[midi]); reg(FREQ_HI, (uint8_t)(note_freq[midi] >> 8));
    reg(CTRL, 0); reg(CTRL, 1);                        // restart the envelope
}

static void release(int n) {
    reg(VOICE_SEL, (uint8_t)n);
    reg(CTRL, 0);
}

// ---- the jingle: 4 bars of 8 steps, 7 frames a step (about 3.7 s)

#define STEP_FRAMES 7
static const int8_t lead[32] = {                       // MIDI notes, 0 = hold, -1 = rest
    72, 76, 79, 84,  0, 79, 76, 79,
    77, 81, 84, 89,  0, 84, 81, 84,
    79, 83, 86, 91,  0, 86, 83, 79,
    84,  0,  0,  0,  0,  0, -1, -1,
};
static const int8_t bass[32] = {
    48,  0, 48,  0, 55,  0, 48,  0,
    53,  0, 53,  0, 60,  0, 53,  0,
    55,  0, 55,  0, 62,  0, 55,  0,
    48,  0,  0,  0,  0,  0, -1, -1,
};
#if CONSOLE_MACHINE                                    // the console has no jingle, and no RAM to spare
#define KICK_LEN 1
#else
#define KICK_LEN 1400
#endif
static int8_t kick[KICK_LEN];                          // 8-bit signed at 11,025 Hz

enum { LEAD = 1, BASS = 2, HATS = 4, KICK = 8, ALL = 15 };

static void jingle_step(int s, int parts) {
    if (parts & LEAD) { if (lead[s] > 0) note(0, lead[s]); else if (lead[s] < 0) release(0); }
    if (parts & BASS) { if (bass[s] > 0) note(1, bass[s]); else if (bass[s] < 0) release(1); }
    if ((parts & HATS) && s < 28) note(2, s & 1 ? 100 : 108);       // hi-hat on every step
    if ((parts & KICK) && s < 28 && (s & 3) == 0) {    // kick on the beat, through PCM voice 4
        reg(VOICE_SEL, 4);
        reg(PCM_CTRL, 1);                              // empty the FIFO, no loop
        for (int i = 0; i < KICK_LEN; i++) reg(PCM_DATA, (uint8_t)kick[i]);
    }
}

void audio_init(void) {
    apu_synth_reset(&a);
    for (int m = 0; m < 128; m++) {
        float hz = 440.0f * powf(2.0f, (float)(m - 69) / 12.0f);
        float v = hz * 65536.0f / 22050.0f + 0.5f;
        note_freq[m] = (uint16_t)(v > 65535.0f ? 65535.0f : v);
    }
    // the kick: a sine falling from 320 to 60 Hz, fading, and overdriven so it has harmonics small
    // TV speakers can carry (a plain low sine measured 8 dB quieter than the lead above 150 Hz)
    for (int i = 0; i < KICK_LEN; i++) {
        float t = (float)i / 11025.0f;
        // phase: the integral of 60 + 260 e^(-20t) Hz
        float ph = 6.2831853f * (60.0f * t + 260.0f * (1.0f - expf(-t * 20.0f)) / 20.0f);
        kick[i] = (int8_t)lrintf(127.0f * tanhf(2.5f * expf(-t * 5.0f) * sinf(ph)) / tanhf(2.5f));
    }
    reg(MASTER_VOL, 63);
    voice(0, 0x80, 34, 0x14, 0x84);                    // pulse, half width: lead
    voice(1, 0x01, 44, 0x03, 0xA5);                    // triangle: bass
    voice(2, 0x03, 12, 0x01, 0x01);                    // noise: hi-hat, short
    reg(VOICE_SEL, 4);
    reg(VOLUME, 63); reg(PCM_RATE, 128);               // 128 x 86.13 = 11,025 Hz
}

void audio_frame(uint32_t frame) {
    if (use_bus) {
        if (!(m33_hw->dwt_ctrl & M33_DWT_CTRL_CYCCNTENA_BITS)) {   // core 1's cycle counter
            m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
            m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
        }
        if (reanchor) {                                // now is about vertical blank before frame;
            // the next sample mixed is heard after the ring and the HDMI builder's 16 lines ahead
            reanchor = false;
            __dmb();
            int64_t heard = (int64_t)bus_vblank_cycle(frame) + (int64_t)(head - tail) * 2540 / 7 +
                            16 * CYCLES_PER_DVI_LINE;
            kofs = (int64_t)head + ((int64_t)origin + CYCLES_PER_FRAME - heard) * 7 / 2540;
            apu_synth_reset(&a);
            anchored = true;
        }
        return;
    }
    static uint32_t start;
    if (!start) {                                      // first call, on core 1: its cycle counter
        m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
        m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
        start = frame + 30;                            // half a second after video starts
    }
    if (frame < start) return;
    // the full jingle, then each part alone, a second apart
    static const struct { int parts; const char *caption; } sections[] = {
        { ALL,  "AUDIO TEST: ALL PARTS" },
        { LEAD, "AUDIO TEST: LEAD, PULSE WAVE" },
        { BASS, "AUDIO TEST: BASS, TRIANGLE WAVE" },
        { HATS, "AUDIO TEST: HI-HAT, NOISE" },
        { KICK, "AUDIO TEST: KICK DRUM, PCM SAMPLE" },
    };
    const uint32_t section_frames = 32 * STEP_FRAMES + 60;
    uint32_t t = frame - start, n = t / section_frames, f = t % section_frames;
    if (n >= sizeof sections / sizeof sections[0]) {
        caption = "AUDIO TEST DONE";
        return;
    }
    caption = sections[n].caption;
    if (f % STEP_FRAMES == 0 && f / STEP_FRAMES < 32)
        jingle_step((int)(f / STEP_FRAMES), sections[n].parts);
}

void audio_fill(void) {
    uint32_t t0 = m33_hw->dwt_cyccnt, n = 0;
    while (head - tail < AHEAD) {
        if (use_bus && anchored) {                     // the program's writes up to this sample
            int64_t k = (int64_t)head - kofs;
            if (k >= 0) {                              // (before sample 0: silence)
                // every write that reaches sample k is queued once the CPU is at sample k + 1
                if (!bus_apu_ready(origin + ((uint64_t)(k + 1) * 2540 + 6) / 7))
                    break;                             // it isn't there yet
                uint8_t r, v;
                while (bus_apu_next((uint32_t)k, &r, &v)) {
                    if (r == AUDIO_RESET)
                        apu_synth_reset(&a);
                    else
                        apu_synth_write(&a, r, v);
                }
            }
        }
        bool half = false;                             // the PCM half-empty IRQ goes to the CPU later
        ring[head & (RING - 1)] = (int16_t)(apu_synth_sample(&a, &half) * gain >> 4);
        __dmb();
        head++;
        n++;
    }
    if (n) {
        uint32_t t = m33_hw->dwt_cyccnt - t0;
        if (t > fill_max)
            fill_max = t;
        cyc_sum += t;
        cyc_n += n;
        if (cyc_n >= 22050) {
            cyc_avg = cyc_sum / cyc_n;
            cyc_sum = cyc_n = 0;
        }
    }
}

void XIP_FAST("audio_text") audio_sample(int16_t *left, int16_t *right) {
    if (tail != head) {
        last = ring[tail & (RING - 1)];
        __dmb();
        tail++;
    } else if (head) {
        underruns++;
    }
    *left = *right = last;                             // mono on both channels
}

void audio_set_gain(int g) {
    gain = (uint8_t)(g < 0 ? 0 : g > 16 ? 16 : g);
}

const char *audio_caption(void) {
    return caption;
}

uint32_t audio_underruns(void) {
    return underruns;
}

uint32_t audio_fill_max(void) {
    uint32_t m = fill_max;
    fill_max = 0;
    return m;
}

uint32_t audio_cycles_per_sample(void) {
    return cyc_avg;
}
