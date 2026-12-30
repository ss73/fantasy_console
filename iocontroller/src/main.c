// The I/O controller (Pico 2 W): reads the two SNES ports and the USB-A port (keyboards, mice,
// pads, through a hub too) and sends what it sees to the console over the link (common/link.h).
// Bluetooth and Wi-Fi are still to come.
//
// Pins (SPEC.md, I/O controller): link UART1 TX on GPIO 4 and RX on GPIO 5, crossed over to the
// console's GPIO 5 and 4; SNES CLOCK on GPIO 10, LATCH on GPIO 11, DATA of port 1 and 2 on GPIO 12
// and 13, all through the level shifter to the pads' 5 V; USB D+ and D- on GPIO 16 and 17. Its own
// USB serial port prints what it sees, for checking the wiring.
//
// Core 0 reads the SNES ports, gives pads their slots and talks on the link; core 1 runs the USB
// host (usbhost.c). The system clock is 120 MHz, since PIO-USB needs a multiple of 12 MHz.

#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "hardware/uart.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include "link.h"
#include "snes.pio.h"
#include "usbhost.h"

#define LINK_UART uart1
#define LINK_TX 4
#define LINK_RX 5
#define SNES_CLOCK 10
#define SNES_LATCH 11
#define SNES_DATA 12                                   // and 13 for port 2

#define PAD_REFRESH_US 8000                            // pads sent at least this often
#define HELLO_US 500000
#define FW_VERSION 2

static void send(uint8_t type, const uint8_t *payload, uint8_t len) {
    uint8_t buf[LINK_MAX + 4];
    int n = link_encode(buf, type, payload, len);
    uart_write_blocking(LINK_UART, buf, (size_t)n);
}

// Pad slots (SPEC.md, Input): SNES port 1 and 2 take slot 1 and 2 when free; any other pad takes
// the first free slot when it connects; a pad that goes frees its slot.
#define SOURCES (2 + USB_PADS)                         // SNES port 1, 2, then the USB pads
static int8_t slot_of[SOURCES] = { -1, -1, -1, -1, -1, -1 };
static int8_t source_in[2] = { -1, -1 };

static void assign(const bool *here) {
    for (int s = 0; s < SOURCES; s++) {
        if (!here[s] && slot_of[s] >= 0) {
            printf("slot %d free (%s %d gone)\n", slot_of[s] + 1, s < 2 ? "SNES port" : "USB pad",
                   s < 2 ? s + 1 : s - 1);
            source_in[slot_of[s]] = -1;
            slot_of[s] = -1;
        }
    }
    for (int s = 0; s < SOURCES; s++) {
        if (!here[s] || slot_of[s] >= 0)
            continue;
        int slot = s < 2 && source_in[s] < 0 ? s : source_in[0] < 0 ? 0 : source_in[1] < 0 ? 1 : -1;
        if (slot < 0)
            continue;
        slot_of[s] = (int8_t)slot;
        source_in[slot] = (int8_t)s;
        printf("slot %d: %s %d\n", slot + 1, s < 2 ? "SNES port" : "USB pad", s < 2 ? s + 1 : s - 1);
    }
}

int main(void) {
    set_sys_clock_khz(120000, true);
    stdio_init_all();
    usbhost_start();
    uart_init(LINK_UART, LINK_BAUD);
    gpio_set_function(LINK_TX, GPIO_FUNC_UART);
    gpio_set_function(LINK_RX, GPIO_FUNC_UART);

    PIO pio = pio0;
    uint sm = (uint)pio_claim_unused_sm(pio, true);
    uint offset = pio_add_program(pio, &snes_program);
    snes_program_init(pio, sm, offset, SNES_CLOCK, SNES_LATCH, SNES_DATA);

    uint16_t snes[2] = { 0, 0 }, pads[2] = { 0, 0 }, last_sent[2] = { 0xFFFF, 0xFFFF };
    uint8_t present = 0, last_present = 0xFF, snes_here = 0;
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
                snes[p] = here ? b : 0;                // an empty port reads as nothing pressed
                snes_here = (uint8_t)(here ? snes_here | (1u << p) : snes_here & ~(1u << p));
            }
        }
        bool here[SOURCES];
        uint16_t buttons[SOURCES];
        for (int s = 0; s < SOURCES; s++) {
            buttons[s] = 0;
            here[s] = s < 2 ? (snes_here >> s) & 1 : usbhost_pad(s - 2, &buttons[s]);
            if (s < 2)
                buttons[s] = snes[s];
        }
        assign(here);
        present = 0;
        for (int slot = 0; slot < 2; slot++) {
            pads[slot] = source_in[slot] >= 0 ? buttons[source_in[slot]] : 0;
            if (source_in[slot] >= 0)
                present |= (uint8_t)(1u << slot);
        }
        char line[USB_NOTE];
        while (stdio_usb_connected() && usbhost_note(line))   // (kept until a terminal is open)
            printf("usb: %s\n", line);
        usb_event e;
        while (usbhost_event(&e))                      // keys and mouse movement, as they come
            send(e.type, e.data, e.len);
        bool changed = pads[0] != last_sent[0] || pads[1] != last_sent[1] || present != last_present;
        if (changed || now - last_pads >= PAD_REFRESH_US) {
            uint8_t p[5] = { (uint8_t)pads[0], (uint8_t)(pads[0] >> 8), (uint8_t)pads[1],
                             (uint8_t)(pads[1] >> 8), present };
            send(LINK_PADS, p, sizeof p);
            if (changed)
                printf("pads %03x %03x, slots with a pad: %s%s\n", pads[0], pads[1],
                       present & 1 ? "1 " : "", present & 2 ? "2" : present & 1 ? "" : "none");
            last_sent[0] = pads[0];
            last_sent[1] = pads[1];
            last_present = present;
            last_pads = now;
        }
        static uint64_t last_lines;
        if (now - last_lines >= 2000000) {             // for checking the USB-A wiring
            char what[64 + USB_NOTE];
            usbhost_describe(what, sizeof what);
            // (PIO-USB inverts both inputs: gpio_get is 1 for a low line)
            printf("usb: %s; D+ %s D- %s; RP2350 A%d\n", what, gpio_get(16) ? "low" : "high",
                   gpio_get(17) ? "low" : "high", rp2350_chip_version());
            last_lines = now;
        }
        if (now - last_hello >= HELLO_US) {
            uint8_t h[3] = { LINK_CTRL_HELLO, LINK_VERSION, FW_VERSION };
            send(LINK_CTRL, h, sizeof h);
            last_hello = now;
        }
    }
}
