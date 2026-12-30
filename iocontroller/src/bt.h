// Bluetooth (bt.c): Bluepad32 on BTstack over the Pico 2 W's CYW43 radio. Bluetooth pads become
// button states in SNES order, like the USB pads (usbhost.h).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "usbhost.h"                               // (usb_event)

#define BT_PADS 2                                      // Bluetooth pads tracked at once

// Starts the radio and Bluepad32; call once core 1's USB host is up (both claim DMA channels)
bool bt_start(void);
// Runs BTstack's loop, calling tick every millisecond from it; doesn't return
void bt_run(void (*tick)(void));
// Pad i's buttons; false when no pad is there
bool bt_pad(int i, uint16_t *buttons);
bool bt_pad_name(int i, char *buf, int size);
// Keyboards and mice: their key and mouse events for the link, in order, and how many are connected
bool bt_event(usb_event *e);
int bt_keyboards(void);
int bt_mice(void);          // "DUALSHOCK 4"
// Pairing: for this many seconds new pads in pairing mode are taken (0 stops); paired pads always
// connect. bt_pairing gives the seconds left.
void bt_pair(int seconds);
void bt_poll(void);                                    // core 0, every millisecond: ends pairing on time
int bt_pairing(void);
// Stops looking for Bluetooth devices meanwhile (true) and starts again (false): a Wi-Fi scan
// shares the radio. Paired classic pads still connect.
void bt_quiet(bool quiet);
void bt_forget(void);                                  // disconnects and forgets every paired device
// one line on the radio for the serial console: "98:FE:..., 1 pad" or "not started"
void bt_describe(char *buf, int size);

// The radio's Bluetooth address once it is up, for pairing a DualShock 3 over USB (usbhost.c), which
// is then told to connect to this address. Read from core 1.
extern volatile bool bt_addr_ready;
extern volatile uint8_t bt_addr[6];
