#pragma once
#include <stdint.h>

// The APU mixer on core 1, feeding HDMI audio; see audio.c.

void audio_init(void);                          // before core 1 starts
void audio_use_bus(void);                       // before core 1 starts: the APU from bus.c, no jingle
// core 0: the program's sample 0 is at this CPU cycle; call with the mixer idle (bus_apu_idle)
void audio_bus_start(uint64_t cycle);
#define AUDIO_RESET 0xFF                        // an APU "register" written through bus.c: reset the synth
void audio_frame(uint32_t frame);               // core 1, vertical blank: the start-up jingle
void audio_fill(void);                          // core 1, after each line: mix samples ahead
void audio_sample(int16_t *left, int16_t *right);   // core 0, HDMI builder: the next sample
const char *audio_caption(void);                // core 1: what the audio test is playing
void audio_set_gain(int sixteenths);            // core 0: output volume, 0 (silent) to 16 (as mixed)
uint32_t audio_underruns(void);                 // samples HDMI wanted before they were mixed
uint32_t audio_fill_max(void);                  // the longest fill since the last call, cycles
uint32_t audio_cycles_per_sample(void);         // mixer cost, averaged over a second
