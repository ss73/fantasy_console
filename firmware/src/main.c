// Pico Retro Console firmware for the main board (Pico 2).
// Milestone 1: 252 MHz clocks, HDMI output with audio, and the emulator's VDP compositor and APU
// mixer on core 1. Core 0 runs the video interrupt, the HDMI data-island builder and the
// housekeeping loop.
//
// CMake options: -DCONSOLE_TESTCARD=1 for the DVI test card instead, -DCONSOLE_STRESS=1 for the VDP
// compositor stress test, -DCONSOLE_TEAPOT=1 for the teapot (a program on core 0 drawing through
// the chips' registers), -DCONSOLE_SID=1 for the SID player (a program on core 0 playing a C64 tune
// through the APU's registers), -DCONSOLE_MACHINE=1 for the 65C02 console (the kernal, BASIC and
// the demo carts, with a launcher; keys over USB serial), and -DCONSOLE_HDMI=0 for plain DVI without
// audio, for monitors that don't take HDMI.

#include <stdio.h>

#include "clocks.h"
#include "audio.h"
#include "blit.h"
#include "bus.h"
#include "dvi.h"
#include "hdmi.h"
#include "hardware/clocks.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "console.h"
#include "fast.h"
#include "cpubench.h"
#include "sidplayer.h"
#include "stress.h"
#include "teapot.h"
#include "testcard.h"
#include "vdpdemo.h"
#if CONSOLE_MACHINE
#include "storage.h"
#endif

#ifndef CONSOLE_TESTCARD
#define CONSOLE_TESTCARD 0
#endif
#ifndef CONSOLE_STRESS
#define CONSOLE_STRESS 0
#endif
#ifndef CONSOLE_TEAPOT
#define CONSOLE_TEAPOT 0
#endif
#ifndef CONSOLE_SID
#define CONSOLE_SID 0
#endif
#ifndef CONSOLE_CPUBENCH
#define CONSOLE_CPUBENCH 0
#endif
#ifndef CONSOLE_MACHINE
#define CONSOLE_MACHINE 0
#endif
#ifndef CONSOLE_HDMI
#define CONSOLE_HDMI 1
#endif

// Core 1 runs the renderer chosen below and, after each line, the APU mixer
static dvi_frame_fn render_frame;
static dvi_line_fn render_line;
// the VDP demo can only be chosen in a build without another scene (then its code isn't linked in:
// the console build's RAM is short)
#define DEMO_BUILD (!CONSOLE_TESTCARD && !CONSOLE_STRESS && !CONSOLE_TEAPOT && !CONSOLE_SID && !CONSOLE_MACHINE)

static void core1_frame(uint32_t frame) {
    if (DEMO_BUILD && render_frame == vdpdemo_frame)
        blit_frame(frame);
    render_frame(frame);
    audio_frame(frame);
    if (DEMO_BUILD && render_frame == vdpdemo_frame)
        vdpdemo_caption(audio_caption());
    audio_fill();
}

static void core1_line(int y, uint32_t *out) {
    if (DEMO_BUILD && render_line == vdpdemo_line)
        blit_line(y);
    render_line(y, out);
    audio_fill();
}

static void core1_main(void) {
    if (CONSOLE_TESTCARD) { render_frame = testcard_frame; render_line = testcard_line; }
    else if (CONSOLE_STRESS) { render_frame = stress_frame; render_line = stress_line; }
#if CONSOLE_TEAPOT
    else if (CONSOLE_TEAPOT) { render_frame = teapot_frame; render_line = teapot_line; }
#endif
#if CONSOLE_SID
    else if (CONSOLE_SID) { render_frame = sidplayer_frame; render_line = sidplayer_line; }
#endif
#if CONSOLE_MACHINE
    else if (CONSOLE_MACHINE) { render_frame = console_frame; render_line = console_line; }
#endif
    else if (DEMO_BUILD) { render_frame = vdpdemo_frame; render_line = vdpdemo_line; }
    dvi_render_loop(core1_frame, core1_line);
}

static void print_blit(const char *name, uint32_t host, uint32_t model) {
    printf("%-28s %8lu host cycles, modelled %7lu CPU cycles: %lu.%lu host cycles per CPU cycle\n", name,
           (unsigned long)host, (unsigned long)model, (unsigned long)(host / model),
           (unsigned long)(host * 10 / model % 10));
}

#define IO_RUN 2                                       // the I/O controller's RUN pin (10k pull-up)

int COLD main(void) {
    console_clocks_init();
#if CONSOLE_MACHINE
    storage_map_flash();                               // (before anything reads the cart slot)
#endif
    stdio_init_all();

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    gpio_init(IO_RUN);                                 // the I/O controller's RUN: let go (its pull-up holds
    gpio_disable_pulls(IO_RUN);                        // it high; the pad resets with its pull-down on)

    // the scenes share the VDP's state: set up only the one that runs
    bool demo = !CONSOLE_TESTCARD && !CONSOLE_STRESS && !CONSOLE_TEAPOT && !CONSOLE_SID && !CONSOLE_MACHINE;
    if (CONSOLE_STRESS)
        stress_init();
    else if (CONSOLE_TEAPOT || CONSOLE_SID || CONSOLE_MACHINE)
        bus_init();
    else
        vdpdemo_init();
    audio_init();
    if (CONSOLE_SID || CONSOLE_MACHINE)
        audio_use_bus();
#if CONSOLE_MACHINE
    console_init();
#endif
    if (CONSOLE_HDMI)
        hdmi_init(audio_sample);
    uint32_t bench[7] = { 0 };
    if (demo)
        vdpdemo_benchmark(bench);
    if (CONSOLE_STRESS)                                // results go to serial: wait for a listener
        while (!stdio_usb_connected())
            sleep_ms(100);
    if (CONSOLE_STRESS) {
        uint32_t t[STRESS_SCENES];
        stress_bench(t);
        stress_blit_bench(print_blit);
        printf("one line alone on core 0:");
        for (int i = 0; i < STRESS_SCENES; i++) printf(" %lu", (unsigned long)t[i]);
        printf("\n");
    }
    multicore_launch_core1(core1_main);
    dvi_start(DVI_PINS_PICO_DVI_SOCK, CONSOLE_HDMI);
#if CONSOLE_TEAPOT
    teapot_run();                                      // the program on core 0; prints its own status
#endif
#if CONSOLE_SID
    sidplayer_run();
#endif
#if CONSOLE_CPUBENCH
    cpubench_run();
#endif
#if CONSOLE_MACHINE
    console_run();
#endif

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
               "%lu lines without audio, %lu cycles a line to build; mixer %lu cycles a sample, %lu underruns\n",
               (unsigned long)clock_get_hz(clk_sys), (unsigned long)(f - last),
               (unsigned long)s.line_max, (unsigned long)s.line_avg, (unsigned long)s.budget,
               (unsigned long)dvi_late_lines(), (unsigned long)hdmi_missed_lines(),
               (unsigned long)hdmi_build_cycles(), (unsigned long)audio_cycles_per_sample(),
               (unsigned long)audio_underruns());
        last = f;
        blit_stats_t b = blit_stats();
        printf("blitter: %lu jobs/s, %lu CPU cycles a frame modelled, %lu core 1 cycles a frame, "
               "longest job %lu\n", (unsigned long)b.jobs, (unsigned long)b.modelled, (unsigned long)b.host,
               (unsigned long)b.burst);
        printf("  by op, core 1 cycles a frame: copy %lu fill %lu key %lu dma %lu line %lu tri %lu\n",
               (unsigned long)b.op_host[0], (unsigned long)b.op_host[1], (unsigned long)b.op_host[2],
               (unsigned long)b.op_host[3], (unsigned long)b.op_host[4], (unsigned long)b.op_host[5]);
        printf("one line, cycles: off %lu, on %lu, +L0 %lu, +L1 %lu, +sprites %lu, all %lu\n",
               (unsigned long)bench[0], (unsigned long)bench[1], (unsigned long)bench[2], (unsigned long)bench[3],
               (unsigned long)bench[4], (unsigned long)bench[5]);
    }
}
