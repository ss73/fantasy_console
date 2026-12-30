// Bluetooth (bt.c): Bluepad32 on BTstack over the Pico 2 W's CYW43 radio. Bluetooth pads become
// button states in SNES order, like the USB pads (usbhost.h).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BT_PADS 2                                      // Bluetooth pads tracked at once

// Starts the radio and Bluepad32; call once core 1's USB host is up (both claim DMA channels)
bool bt_start(void);
// Runs BTstack's loop, calling tick every millisecond from it; doesn't return
void bt_run(void (*tick)(void));
// Pad i's buttons; false when no pad is there
bool bt_pad(int i, uint16_t *buttons);
bool bt_pad_name(int i, char *buf, int size);          // "DUALSHOCK 4"
// Pairing: for this many seconds new pads in pairing mode are taken (0 stops); paired pads always
// connect. bt_pairing gives the seconds left.
void bt_pair(int seconds);
int bt_pairing(void);
void bt_forget(void);                                  // disconnects and forgets every paired pad
// one line on the radio for the serial console: "98:FE:..., 1 pad" or "not started"
void bt_describe(char *buf, int size);

// The radio's Bluetooth address once it is up, for pairing a DualShock 3 over USB (usbhost.c), which
// is then told to connect to this address. Read from core 1.
extern volatile bool bt_addr_ready;
extern volatile uint8_t bt_addr[6];
