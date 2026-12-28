// Pico Retro Console firmware for the main board (Pico 2).
// Milestone 1, first step: 252 MHz clocks and DVI output of a test card. Core 0 runs the video
// interrupt and the housekeeping loop; core 1 renders the picture.

#include <stdio.h>

#include "clocks.h"
#include "dvi.h"
#include "hardware/clocks.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "testcard.h"

static void core1_main(void) {
    dvi_render_loop(testcard_frame, testcard_line);
}

int main(void) {
    console_clocks_init();
    stdio_init_all();

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    multicore_launch_core1(core1_main);
    dvi_start(DVI_PINS_PICO_DVI_SOCK);

    uint32_t last = 0;
    for (;;) {
        sleep_ms(1000);
        uint32_t f = dvi_frame_count();
        gpio_xor_mask(1u << PICO_DEFAULT_LED_PIN);     // heartbeat
        printf("clk_sys %lu Hz, clk_hstx %lu Hz, %lu frames/s\n",
               (unsigned long)clock_get_hz(clk_sys), (unsigned long)clock_get_hz(clk_hstx),
               (unsigned long)(f - last));
        last = f;
    }
}
