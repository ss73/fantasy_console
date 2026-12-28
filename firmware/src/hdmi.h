#pragma once
#include <stdbool.h>
#include <stdint.h>

// HDMI audio: data islands in each line's horizontal blanking, sent through HSTX as raw TERC4
// symbols between the TMDS-encoded picture. Each line's island holds two packets: an Audio Sample
// packet with that line's 1 or 2 samples (44.1 kHz stereo LPCM; at the exact 31,500 Hz line rate
// that is 7 samples every 5 lines), and in turn the AVI InfoFrame, the Audio InfoFrame, Audio
// Clock Regeneration (N = 6272, CTS = 28000) or a null packet.
//
// Line command lists are built 16 lines ahead by an interrupt on core 0 (below the video one), which the
// video interrupt kicks every line.

// Called at 22,050 Hz for the next stereo sample; each one is sent twice (HDMI has no 22,050 Hz
// rate, so the stream is 44,100 Hz).
typedef void (*hdmi_sample_fn)(int16_t *left, int16_t *right);

void hdmi_init(hdmi_sample_fn source);

// For the video interrupt: the command list for line `line` (counted from start-up), or NULL if it
// isn't ready, in which case a plain DVI line is sent.
const uint32_t *hdmi_line(uint32_t line, uint32_t *words);

// For the video interrupt: asks for lines up to `line` + the look-ahead to be built.
void hdmi_kick(uint32_t line);

// Average cycles spent building a line since the last call (out of 8,000 per line at 252 MHz)
uint32_t hdmi_build_cycles(void);

// Lines sent without their island because the builder fell behind
uint32_t hdmi_missed_lines(void);
