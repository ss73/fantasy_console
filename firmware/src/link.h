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
// Reads what has arrived; key(usage, released) for each key event. Pads read as released once
// the I/O controller has been silent for a while.
const link_state *link_poll(void (*key)(uint8_t usage, bool released));
uint32_t link_bad_packets(void);
