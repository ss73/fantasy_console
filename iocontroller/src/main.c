// The I/O controller (Pico 2 W): reads the two SNES ports and sends the pads to the console over
// the link (common/link.h). USB host, Bluetooth and Wi-Fi are still to come.
//
// Pins (SPEC.md, I/O controller): link UART1 TX on GPIO 4 and RX on GPIO 5, crossed over to the
// console's GPIO 5 and 4; SNES CLOCK on GPIO 10, LATCH on GPIO 11, DATA of port 1 and 2 on GPIO 12
// and 13, all through the level shifter to the pads' 5 V. Its own USB serial port prints what it
// sees, for checking the wiring.

#include <stdio.h>

#include "hardware/pio.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"

#include "link.h"
#include "snes.pio.h"

#define LINK_UART uart1
#define LINK_TX 4
#define LINK_RX 5
#define SNES_CLOCK 10
#define SNES_LATCH 11
#define SNES_DATA 12                                   // and 13 for port 2

#define PAD_REFRESH_US 8000                            // pads sent at least this often
#define HELLO_US 500000
#define FW_VERSION 1

static void send(uint8_t type, const uint8_t *payload, uint8_t len) {
    uint8_t buf[LINK_MAX + 4];
    int n = link_encode(buf, type, payload, len);
    uart_write_blocking(LINK_UART, buf, (size_t)n);
}

int main(void) {
    stdio_init_all();
    uart_init(LINK_UART, LINK_BAUD);
    gpio_set_function(LINK_TX, GPIO_FUNC_UART);
    gpio_set_function(LINK_RX, GPIO_FUNC_UART);

    PIO pio = pio0;
    uint sm = (uint)pio_claim_unused_sm(pio, true);
    uint offset = pio_add_program(pio, &snes_program);
    snes_program_init(pio, sm, offset, SNES_CLOCK, SNES_LATCH, SNES_DATA);

    uint16_t pads[2] = { 0, 0 }, last_sent[2] = { 0xFFFF, 0xFFFF };
    uint8_t present = 0, last_present = 0xFF;
    uint64_t next_read = time_us_64(), last_pads = 0, last_hello = 0;
    bool reading = false;
    for (;;) {
        uint64_t now = time_us_64();
        if (!reading && now >= next_read) {            // start a read of both ports, every 1 ms
            pio_sm_put(pio, sm, 0);
            reading = true;
            next_read += 1000;
            if (next_read < now)
                next_read = now + 1000;
        }
        if (reading && pio_sm_get_rx_fifo_level(pio, sm) >= 2) {
            uint32_t w = pio_sm_get(pio, sm), last = pio_sm_get(pio, sm);
            reading = false;
            for (int p = 0; p < 2; p++) {
                uint16_t b = 0;
                for (int i = 0; i < 12; i++)           // buttons: low is pressed
                    if (!((w >> (2 * i + p)) & 1))
                        b |= (uint16_t)(1u << i);
                bool here = !((last >> (30 + p)) & 1); // the 17th bit: low with a pad
                pads[p] = here ? b : 0;                // an empty port reads as nothing pressed
                present = (uint8_t)(here ? present | (1u << p) : present & ~(1u << p));
            }
        }
        bool changed = pads[0] != last_sent[0] || pads[1] != last_sent[1] || present != last_present;
        if (changed || now - last_pads >= PAD_REFRESH_US) {
            uint8_t p[5] = { (uint8_t)pads[0], (uint8_t)(pads[0] >> 8), (uint8_t)pads[1],
                             (uint8_t)(pads[1] >> 8), present };
            send(LINK_PADS, p, sizeof p);
            if (changed)
                printf("pads %03x %03x, ports with a pad: %s%s\n", pads[0], pads[1],
                       present & 1 ? "1 " : "", present & 2 ? "2" : present & 1 ? "" : "none");
            last_sent[0] = pads[0];
            last_sent[1] = pads[1];
            last_present = present;
            last_pads = now;
        }
        if (now - last_hello >= HELLO_US) {
            uint8_t h[3] = { LINK_CTRL_HELLO, LINK_VERSION, FW_VERSION };
            send(LINK_CTRL, h, sizeof h);
            last_hello = now;
        }
    }
}
