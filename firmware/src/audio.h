#pragma once
#include <stdint.h>

// The APU mixer on core 1, feeding HDMI audio; see audio.c.

void audio_init(void);                          // before core 1 starts
void audio_use_bus(void);                       // before core 1 starts: the APU from bus.c, no jingle
void audio_frame(uint32_t frame);               // core 1, vertical blank: the start-up jingle
void audio_fill(void);                          // core 1, after each line: mix samples ahead
void audio_sample(int16_t *left, int16_t *right);   // core 0, HDMI builder: the next sample
const char *audio_caption(void);                // core 1: what the audio test is playing
uint32_t audio_underruns(void);                 // samples HDMI wanted before they were mixed
uint32_t audio_cycles_per_sample(void);         // mixer cost, averaged over a second
