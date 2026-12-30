// Cart push (push.c): a TCP server on the I/O controller (port PUSH_PORT) whose client talks to the
// console as tools/sdput does over USB serial. The bytes go both ways in LINK_FILE packets, the
// console's way at the pace it grants (LINK_CTRL_FILE_MORE), as its link buffer is small.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PUSH_PORT 6502

typedef void (*push_send_fn)(uint8_t type, const uint8_t *payload, uint8_t len);

// Listens (true) or not (false, and a client is dropped): cart push is off unless the console's
// Wi-Fi page turns it on, as a client can write, start and remove carts
void push_allow(bool on);
void push_poll(push_send_fn send);                     // core 0, every millisecond: forwards what it can
void push_more(uint32_t n);                            // the console can take n more bytes
void push_reply(const uint8_t *data, int len);         // the console's answer, to the client
void push_close(void);                                 // the console is done with the client
