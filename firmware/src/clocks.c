#include "clocks.h"

#include "hardware/clocks.h"
#include "hardware/structs/qmi.h"
#include "hardware/vreg.h"
#include "pico/stdlib.h"

// The flash is read through the QMI at clk_sys / CLKDIV. At 252 MHz a divider of 2 would run it at
// 126 MHz, at the edge of what the Pico 2's flash allows, so use 3 (84 MHz). This runs from RAM
// because it changes the timing of the interface the code is otherwise fetched through.
static void __no_inline_not_in_flash_func(set_flash_divider)(uint32_t div) {
    uint32_t t = qmi_hw->m[0].timing;
    t = (t & ~QMI_M0_TIMING_CLKDIV_BITS) | (div << QMI_M0_TIMING_CLKDIV_LSB);
    qmi_hw->m[0].timing = t;
    __compiler_memory_barrier();
}

void __no_inline_not_in_flash_func(console_flash_divider)(void) {
    set_flash_divider(3);
}

void console_clocks_init(void) {
    set_flash_divider(3);
    // 252 MHz is above the RP2350's rated 150 MHz; one regulator step (1.15 V) gives it margin
    vreg_set_voltage(VREG_VOLTAGE_1_15);
    busy_wait_us(1000);
    set_sys_clock_khz(CONSOLE_SYS_HZ / 1000, true);         // 12 MHz x 126 = 1512 MHz / 6 / 1
    clock_configure_int_divider(clk_hstx, 0, CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS,
                                CONSOLE_SYS_HZ, 2);
}
