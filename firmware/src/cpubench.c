// Benchmarks the emulator's 65C02 core on core 0 with Klaus Dormann's 6502 functional test (96.5
// million cycles), while the demo runs on core 1 as usual, and prints host cycles per emulated cycle.
// The spec's budget for 8 MHz at 252 MHz is about 18 with the chips' work on top.

#include "cpubench.h"

#include <stdio.h>

#include "cpu65c02.h"
#include "hardware/structs/m33.h"
#include "pico/stdlib.h"

extern uint8_t cpubench_mem[65536];

static uint8_t rd(void *ctx, uint16_t a) { (void)ctx; return cpubench_mem[a]; }
static void wr(void *ctx, uint16_t a, uint8_t v) { (void)ctx; cpubench_mem[a] = v; }

void cpubench_run(void) {
    while (!stdio_usb_connected())
        sleep_ms(100);
    sleep_ms(500);
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    static cpu65c02 c;
    cpu_init(&c, rd, wr, NULL);
    for (int i = 0; i < 256; i++) {                    // all of memory direct, as RAM is on the console
        c.rpage[i] = &cpubench_mem[i << 8];
        c.wpage[i] = &cpubench_mem[i << 8];
    }
    c.pc = 0x0400;
    uint64_t cycles = 0, host = 0;
    uint32_t t0 = m33_hw->dwt_cyccnt;
    for (;;) {
        cycles += (unsigned)cpu_run(&c, 2000);         // a run, then one step to look for the trap
        uint16_t pc = c.pc;
        cycles += (unsigned)cpu_step(&c);
        uint32_t t = m33_hw->dwt_cyccnt;               // the counter wraps every 17 s
        host += t - t0;
        t0 = t;
        if (c.pc == pc)
            break;
    }
    host += m33_hw->dwt_cyccnt - t0;
    for (;;) {
        printf("cpubench: %s at $%04X, %llu cycles in %llu host cycles: %llu.%02llu host "
               "cycles per cycle, %llu.%02llu MHz\n", c.pc == 0x3469 ? "PASS" : "FAIL", c.pc, cycles, host, host / cycles, host * 100 / cycles % 100,
               cycles * 252 / host, cycles * 25200 / host % 100);
        sleep_ms(2000);
    }
}
