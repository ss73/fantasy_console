// Pico Retro Console firmware for the main board (Pico 2).
// Milestone 1: 252 MHz clocks, DVI output, and the emulator's VDP compositor drawing each line on
// core 1. Core 0 runs the video interrupt and the housekeeping loop.
//
// CMake options: -DCONSOLE_TESTCARD=1 for the DVI test card instead, -DCONSOLE_STRESS=1 for the VDP
// compositor stress test, and -DCONSOLE_HDMI=0 for plain DVI without audio, for monitors that
// don't take HDMI.

#include <math.h>
#include <stdio.h>

#include "clocks.h"
#include "dvi.h"
#include "hdmi.h"
#include "hardware/clocks.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "stress.h"
#include "testcard.h"
#include "vdpdemo.h"

#ifndef CONSOLE_TESTCARD
#define CONSOLE_TESTCARD 0
#endif
#ifndef CONSOLE_STRESS
#define CONSOLE_STRESS 0
#endif
#ifndef CONSOLE_HDMI
#define CONSOLE_HDMI 1
#endif

// Test tone at 22,050 Hz: a 440 Hz beep, a second on the left, a second on the right, a second on
// both, each beep half a second long; played three times after start-up, then silence
#define TONE_RATE 22050
static int16_t sine[256];

static void tone_init(void) {
    for (int i = 0; i < 256; i++)
        sine[i] = (int16_t)lrintf(6000.0f * sinf((float)i * 6.2831853f / 256.0f));
}

static void tone_sample(int16_t *left, int16_t *right) {
    static uint32_t t, phase;
    phase += (uint32_t)(440.0 * 4294967296.0 / TONE_RATE);
    if (t >= 9 * TONE_RATE) {
        *left = *right = 0;
        return;
    }
    uint32_t sec = t / TONE_RATE % 3, in_sec = t % TONE_RATE;
    t++;
    int16_t v = in_sec < TONE_RATE / 2 ? sine[phase >> 24] : 0;
    *left = sec != 1 ? v : 0;
    *right = sec != 0 ? v : 0;
}

static void core1_main(void) {
    if (CONSOLE_TESTCARD)
        dvi_render_loop(testcard_frame, testcard_line);
    else if (CONSOLE_STRESS)
        dvi_render_loop(stress_frame, stress_line);
    else
        dvi_render_loop(vdpdemo_frame, vdpdemo_line);
}

int main(void) {
    console_clocks_init();
    stdio_init_all();

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    vdpdemo_init();
    stress_init();
    tone_init();
    if (CONSOLE_HDMI)
        hdmi_init(tone_sample);
    uint32_t bench[7];
    vdpdemo_benchmark(bench);
    if (CONSOLE_STRESS)                                // results go to serial: wait for a listener
        while (!stdio_usb_connected())
            sleep_ms(100);
    if (CONSOLE_STRESS) {
        uint32_t t[STRESS_SCENES];
        stress_bench(t);
        printf("one line alone on core 0:");
        for (int i = 0; i < STRESS_SCENES; i++) printf(" %lu", (unsigned long)t[i]);
        printf("\n");
    }
    multicore_launch_core1(core1_main);
    dvi_start(DVI_PINS_PICO_DVI_SOCK, CONSOLE_HDMI);

    uint32_t last = 0;
    int reported = 0;
    for (;;) {
        sleep_ms(1000);
        if (CONSOLE_STRESS) {                          // each scene's result as it finishes
            stress_result_t r;
            while (reported < STRESS_SCENES && stress_result(reported, &r)) {
                printf("%-50s max %6lu  avg %6lu  late %lu\n", r.name, (unsigned long)r.line_max,
                       (unsigned long)r.line_avg, (unsigned long)r.late);
                reported++;
            }
            continue;
        }
        uint32_t f = dvi_frame_count();
        gpio_xor_mask(1u << PICO_DEFAULT_LED_PIN);     // heartbeat
        vdpdemo_stats_t s = vdpdemo_stats();
        printf("clk_sys %lu Hz, %lu frames/s; line render max %lu, avg %lu of %lu cycles; %lu late lines; "
               "%lu lines without audio, %lu cycles a line to build\n",
               (unsigned long)clock_get_hz(clk_sys), (unsigned long)(f - last),
               (unsigned long)s.line_max, (unsigned long)s.line_avg, (unsigned long)s.budget,
               (unsigned long)dvi_late_lines(), (unsigned long)hdmi_missed_lines(),
               (unsigned long)hdmi_build_cycles());
        last = f;
        printf("one line, cycles: off %lu, on %lu, +L0 %lu, +L1 %lu, +sprites %lu, all %lu\n",
               (unsigned long)bench[0], (unsigned long)bench[1], (unsigned long)bench[2], (unsigned long)bench[3],
               (unsigned long)bench[4], (unsigned long)bench[5]);
    }
}
