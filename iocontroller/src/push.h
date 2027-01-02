// Remote access (push.c): TCP servers on the I/O controller, open only while the console's Wi-Fi page
// allows remote access, one client each:
//   PUSH_PORT  cart push (tools/cartpush): to the console in LINK_FILE packets, as tools/sdput over USB
//   TERM_PORT  the console's terminal (tools/console): its USB serial console, in LINK_TERM packets
//   LOG_PORT   this controller's own serial output (tools/console --io), read only
// Towards the console, bytes go only as it grants them (LINK_CTRL_FILE_MORE, LINK_CTRL_TERM_MORE):
// its link buffer is small.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PUSH_PORT 6502
#define TERM_PORT 6503
#define LOG_PORT 6504

typedef void (*push_send_fn)(uint8_t type, const uint8_t *payload, uint8_t len);

void push_init(void);                                  // at start-up: this controller's printf also goes to LOG_PORT
// Listens (true) or not (false, and clients are dropped): off unless the console's Wi-Fi page turns
// it on, as a client can write, start and remove carts and type into the console
void push_allow(bool on);
void push_poll(push_send_fn send);                     // core 0, every millisecond: forwards what it can
void push_more(uint8_t link_type, uint32_t n);         // the console can take n more bytes (LINK_FILE or LINK_TERM)
void push_upto(uint8_t link_type, uint8_t session, uint16_t total);   // ...up to this running total (link.h)
void push_reply(uint8_t link_type, const uint8_t *data, int len);   // from the console, to the client
void push_close(uint8_t link_type);                    // the console is done with the client
void push_describe(char *buf, int size);               // one line for the log: each port's client
