#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "machine.h"

// The blitter on core 1; see blit.c.

typedef struct {
    uint32_t jobs;          // jobs finished, per second
    uint32_t modelled;      // their modelled cost, CPU cycles per frame
    uint32_t host;          // what running them cost core 1, its cycles per frame
    uint32_t burst;         // the longest single job, core 1 cycles
    uint32_t op_host[6];    // core 1 cycles per frame by operation: COPY FILL KEY DMA LINE TRI
} blit_stats_t;

void blit_init(uint8_t *vram);
bool blit_go(const blit_job *j, uint64_t cycle);    // the CPU's GO at that cycle; false if full
uint32_t blit_cost(const blit_job *j);              // producer: the cost of the job pushed next
bool blit_push(const blit_job *j);                  // a job whose end is already set; false if full
bool blit_next_end(uint64_t *end);                  // core 1: when the oldest job completes
uint32_t blit_pending(void);                        // jobs pushed and not yet run
void blit_run_next(void);                           // core 1: run the oldest job
void blit_stats_frame(void);                        // core 1, once a frame, when not using blit_frame
uint64_t blit_vblank_cycle(uint32_t frame);         // the CPU cycle vertical blank starts before a frame
void blit_frame(uint32_t frame);                    // core 1, vertical blank
void blit_line(int y);                              // core 1, before drawing line y
blit_stats_t blit_stats(void);
