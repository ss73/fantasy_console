// The link to the I/O controller (common/link.h): UART1, TX on GPIO 4 and RX on GPIO 5, received
// by DMA into a ring that core 0 drains, so link traffic never reaches core 1.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t pad[2];                                   // slot 1 and 2, SNES order, 1 = pressed
    uint8_t present;                                   // bit 0 slot 1 has a pad, bit 1 slot 2
    bool alive;                                        // the I/O controller is talking
    uint8_t version;                                   // its firmware version (from HELLO)
} link_state;

void link_init(void);
// Reads what has arrived; key(usage, released) for each key event, mouse(dx, dy, wheel, buttons)
// for each mouse report. Pads read as released once the I/O controller has been silent for a while.
typedef void (*link_key_fn)(uint8_t usage, bool released);
typedef void (*link_mouse_fn)(int dx, int dy, int wheel, uint8_t buttons);
const link_state *link_poll(link_key_fn key, link_mouse_fn mouse);
uint32_t link_bad_packets(void);
