// The link to the I/O controller (common/link.h): UART1, TX on GPIO 4 and RX on GPIO 5, received
// by DMA into a ring that core 0 drains, so link traffic never reaches core 1.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "../../common/link.h"

typedef struct {
    uint8_t source;                                    // for link_send's LINK_CTRL_SLOT; 0xFF not a pad
    uint8_t kind;                                      // LINK_DEV_*
    uint8_t slot;                                      // 0 none, 1, 2
    char name[LINK_NAME + 1];
} link_device;

typedef struct {
    char ssid[33];
    int8_t rssi;                                       // dBm
    bool secured;
} link_net;

typedef struct {
    uint16_t pad[2];                                   // slot 1 and 2, SNES order, 1 = pressed
    uint8_t present;                                   // bit 0 slot 1 has a pad, bit 1 slot 2
    bool alive;                                        // the I/O controller is talking
    uint8_t version;                                   // its firmware version (from HELLO)
    uint8_t devices;                                   // what is connected to it (LINK_CTRL_DEVICES)
    uint8_t pairing;                                   // seconds of Bluetooth pairing left
    uint8_t devices_seq;                               // counts device lists received
    link_device device[LINK_DEVICES];
    uint8_t wifi;                                      // LINK_WIFI_*, with LINK_WIFI_SCANNING
    int8_t wifi_rssi;
    uint8_t wifi_ip[4];
    char wifi_ssid[33];                                // the network chosen
    uint8_t nets;                                      // what the last scan found
    link_net net[LINK_NETS];
    uint8_t wifi_seq;                                  // counts Wi-Fi messages received
    uint8_t nets_seq;                                  // counts scan results received
} link_state;

void link_init(void);
// Reads what has arrived; key(usage, released) for each key event, mouse(dx, dy, wheel, buttons)
// for each mouse report. Pads read as released once the I/O controller has been silent for a while.
typedef void (*link_key_fn)(uint8_t usage, bool released);
typedef void (*link_mouse_fn)(int dx, int dy, int wheel, uint8_t buttons);
const link_state *link_poll(link_key_fn key, link_mouse_fn mouse);
uint32_t link_bad_packets(void);
void link_send(uint8_t type, const uint8_t *payload, uint8_t len);   // to the I/O controller
