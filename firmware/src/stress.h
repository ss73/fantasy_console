#pragma once
#include <stdbool.h>
#include <stdint.h>

// Worst-case scenes for the VDP compositor (build with -DCONSOLE_STRESS=1); see stress.c.

#define STRESS_SCENES 11

typedef struct {
    const char *name;
    uint32_t line_max;      // worst line, cycles
    uint32_t line_avg;      // average line, cycles
    uint32_t late;          // lines the output reached before they were ready
} stress_result_t;

void stress_init(void);
void stress_frame(uint32_t frame);             // core 1, vertical blank
void stress_line(int y, uint32_t *out);        // core 1, each line
bool stress_result(int i, stress_result_t *r); // false until scene i has run once
void stress_bench(uint32_t *out);              // STRESS_SCENES timings of one line, no contention
