#pragma once
#include <stdint.h>

// A 320x240 test card for the DVI output: colour bars, red/green/blue/grey ramps, fine
// single-pixel patterns, an orange border on the outermost pixels and a moving square.
void testcard_frame(uint32_t frame);
void testcard_line(int y, uint32_t *out);
