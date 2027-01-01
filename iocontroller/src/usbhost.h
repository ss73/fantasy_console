// The USB-A port: a USB host on PIO-USB (D+ on GPIO 16, D- on GPIO 17), run by core 1. Keyboards
// and mice (boot protocol) become events for the link; HID pads become button states in SNES order.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define USB_PADS 4                                     // pads tracked at once
#define USB_NOTE 160                                   // a line for the serial console

typedef struct {
    uint8_t type;                                      // LINK_KEY or LINK_MOUSE
    uint8_t len;
    uint8_t data[6];                                   // the link packet's payload
} usb_event;

void usbhost_start(void);                              // on core 0: starts core 1 with the host
bool usbhost_ready(void);
uint32_t usbhost_disconnects(void);                    // devices gone so far (core 1 counts)                              // the host is up (it has claimed its DMA channel)
bool usbhost_event(usb_event *e);                      // core 0: the next keyboard or mouse event
int usbhost_devices(void);                             // devices connected now
// one line on what is connected, for the serial console: "2 devices: 1 keyboard, 1 mouse, 0 pads"
void usbhost_describe(char *buf, int size);
bool usbhost_note(char line[USB_NOTE]);                // core 0: the next line from the host to print
// core 0: pad i's buttons (SNES order, 1 = pressed); false when no pad is there
bool usbhost_pad(int i, uint16_t *buttons);
bool usbhost_pad_name(int i, char *buf, int size);     // "DUALSHOCK 3", or "PAD 1234:ABCD"
int usbhost_keyboards(void);                           // keyboards connected now
int usbhost_mice(void);

extern volatile uint32_t usbhost_beat;                 // counts core 1's loops (for the watchdog)
