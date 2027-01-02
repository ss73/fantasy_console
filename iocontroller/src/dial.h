// The modem's connection (dial.c): the one outgoing TCP connection a cart opens with ATDT on the
// console's modem (emulator/src/core/modem.c, which runs on the console). The console sends
// LINK_CTRL_NET_OPEN with the host and port; this side looks the name up, connects, and says how it
// went (LINK_CTRL_NET_STATE); the bytes go both ways in LINK_NET packets, each way only as many as
// the other side has granted (LINK_CTRL_NET_MORE towards the console, LINK_CTRL_NET_ROOM back).
#pragma once

#include <stdint.h>

typedef void (*dial_send_fn)(uint8_t type, const uint8_t *payload, uint8_t len);

void dial_open(uint8_t id, const char *host, uint16_t port);
void dial_close(void);
void dial_more(uint32_t n);                            // the console can take n more bytes
void dial_upto(uint8_t conn, uint16_t total);          // ...up to this running total (link.h)
void dial_sent(uint8_t conn, uint16_t total);          // the console's running total: what didn't come was lost
void dial_bytes(const uint8_t *data, uint32_t n);      // from the console, to send
void dial_poll(dial_send_fn send);                     // core 0, every millisecond
void dial_describe(char *buf, int size);               // one line for the serial console
