#pragma once
#include <stdint.h>

// The teapot's geometry: tessellated once, then each frame rotated, culled, lit and sorted back to
// front. Plain C with no chip access; teapot.c draws the result through the blitter's registers.

#define GEOM_N        4                                  // segments per patch side
#define GEOM_PATCHES  32
#define GEOM_TRIS     (GEOM_PATCHES * GEOM_N * GEOM_N * 2)

typedef struct {
    int16_t x[3], y[3];                                  // screen pixels, 320x240
    uint8_t shade;                                       // 1 (dark) .. 15 (highlight)
} geom_tri;

void geom_init(void);
// One frame's visible triangles, farthest first; returns how many
int geom_frame(float yaw, float pitch, geom_tri *out);
