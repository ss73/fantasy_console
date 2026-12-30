// Updating this controller's own firmware over Wi-Fi (update.c; tools/fwpush io): a TCP server on
// UPDATE_PORT, open only with remote access (push.c). A client sends "RCFW", the image's size and
// its CRC-32 (both 32-bit, little-endian), then the image (the build's iocontroller.bin); the
// controller answers "OK" (or "ERR reason") once it has a partition for it, writes it there and
// answers "DONE" when it has checked it, then restarts into it (common/fwupdate.h). Lines end "\n".
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UPDATE_PORT 6505

void update_allow(bool on);                            // listens or not, as remote access says
void update_poll(void);                                // core 0, every millisecond
void update_keep(void);                                // after start-up: keeps an image being tried

// The same from the console's card, over the link (LINK_CTRL_FW_BEGIN, then LINK_FW bytes as granted):
// answers and grants go out with send
typedef void (*update_send_fn)(uint8_t type, const uint8_t *payload, uint8_t len);
void update_link_begin(const uint8_t *data, uint8_t len, update_send_fn send);   // FW_BEGIN's size and CRC
void update_link_bytes(const uint8_t *data, uint8_t len);
