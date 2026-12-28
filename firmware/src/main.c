// Pico Retro Console firmware for the main board (Pico 2).
// Milestone 1: 252 MHz clocks, DVI output, and the emulator's VDP compositor drawing each line on
// core 1. Core 0 runs the video interrupt and the housekeeping loop.
//
// Build with -DCONSOLE_TESTCARD=1 for the plain DVI test card instead.

#include <stdio.h>

#include "clocks.h"
#include "dvi.h"
#include "hardware/clocks.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "testcard.h"
#include "vdpdemo.h"

#ifndef CONSOLE_TESTCARD
#define CONSOLE_TESTCARD 0
#endif

static void core1_main(void) {
    if (CONSOLE_TESTCARD)
        dvi_render_loop(testcard_frame, testcard_line);
    else
        dvi_render_loop(vdpdemo_frame, vdpdemo_line);
}

int main(void) {
    console_clocks_init();
    stdio_init_all();

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    vdpdemo_init();
    uint32_t bench[7];
    vdpdemo_benchmark(bench);
    multicore_launch_core1(core1_main);
    dvi_start(DVI_PINS_PICO_DVI_SOCK);

    uint32_t last = 0;
    for (;;) {
        sleep_ms(1000);
        uint32_t f = dvi_frame_count();
        gpio_xor_mask(1u << PICO_DEFAULT_LED_PIN);     // heartbeat
        vdpdemo_stats_t s = vdpdemo_stats();
        printf("clk_sys %lu Hz, %lu frames/s; line render max %lu, avg %lu of %lu cycles; %lu late lines\n",
               (unsigned long)clock_get_hz(clk_sys), (unsigned long)(f - last),
               (unsigned long)s.line_max, (unsigned long)s.line_avg, (unsigned long)s.budget,
               (unsigned long)dvi_late_lines());
        last = f;
        printf("one line, cycles: off %lu, on %lu, +L0 %lu, +L1 %lu, +sprites %lu, all %lu\n",
               (unsigned long)bench[0], (unsigned long)bench[1], (unsigned long)bench[2], (unsigned long)bench[3],
               (unsigned long)bench[4], (unsigned long)bench[5]);
    }
}
