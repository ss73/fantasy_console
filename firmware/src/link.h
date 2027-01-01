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
    char stamp[17];                                    // its build time (HELLO; "" before version 11)
    uint8_t chip;                                      // its RP2350 stepping (2 = A2; 0 not told)
    uint16_t usb_gone;                                 // USB devices it has seen go
    uint16_t usb_se0_gone;                             // ...of those, taken for unplugged by its line check
    uint8_t usb_se0_longest;                           // the longest SE0 run (frames) not taken for that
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
    int8_t zone;                                       // the time zone (LINK_CTRL_TIME): quarter hours east of UTC
    uint8_t dst;                                       // its summer time rule, LINK_DST_*
    uint16_t time_minutes;                             // since the network last gave the I/O controller the time
    uint8_t time_seq;                                  // counts time messages received
} link_state;

void link_init(void);
// Reads what has arrived; key(usage, released) for each key event, mouse(dx, dy, wheel, buttons)
// for each mouse report. Pads read as released once the I/O controller has been silent for a while.
typedef void (*link_key_fn)(uint8_t usage, bool released);
typedef void (*link_mouse_fn)(int dx, int dy, int wheel, uint8_t buttons);
const link_state *link_poll(link_key_fn key, link_mouse_fn mouse);
uint32_t link_bad_packets(void);
uint32_t link_key_events(void);                       // keys received so far
// UTC in milliseconds since 1970, with the time zone and summer time rule; false: no time from the
// network yet. It keeps running if the I/O controller goes quiet or restarts.
bool link_clock(uint64_t *utc_ms, int8_t *zone, uint8_t *dst);

// The modem's connection over the I/O controller's Wi-Fi, as the machine's host_if net_* hooks
// (emulator/src/core/machine.h): open returns -1 at once without a connected network
int link_net_open(void *ctx, const char *host, int port);
int link_net_state(void *ctx);                         // LINK_NET_*
uint32_t link_net_send(void *ctx, const uint8_t *src, uint32_t len);
uint32_t link_net_recv(void *ctx, uint8_t *dst, uint32_t max);
void link_net_close(void *ctx);
void link_net_describe(char *buf, int size);          // for the status line
void link_file_describe(char *buf, int size);         // the cart push client, for the status line
void link_send(uint8_t type, const uint8_t *payload, uint8_t len);   // to the I/O controller

// A firmware image for the I/O controller (LINK_FW, from the card): begin with its size and CRC-32,
// then send what it has granted as it grants it (link_poll takes the grants and the answer), until
// it answers LINK_FW_DONE (it restarts into the image) or LINK_FW_ERR (why says why); -1 before any
void link_fw_begin(uint32_t size, uint32_t crc);
uint32_t link_fw_granted(void);
void link_fw_send(const uint8_t *data, uint32_t n);
int link_fw_answer(const char **why);

// A cart push session (LINK_FILE): what a client on the network sends, as over USB serial. Bytes
// come only as granted: link_file_grant asks for n more (as many as fit the 512-byte buffer), and
// link_poll must then run often enough to take them as they come (the ring holds 1 KB).
bool link_file_open(void);                             // a client is connected
int link_file_getc(void);                              // the next byte, or -1
int link_file_pending(void);                           // bytes buffered or granted and still to come
void link_file_grant(int n);
void link_file_write(const uint8_t *data, int len);    // to the client
void link_file_close(void);                            // ends the session
