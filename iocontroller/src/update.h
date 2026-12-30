// Updating this controller's own firmware over Wi-Fi (update.c; tools/fwpush io): a TCP server on
// UPDATE_PORT, open only with remote access (push.c). A client sends "RCFW", the image's size and
// its CRC-32 (both 32-bit, little-endian), then the image (the build's iocontroller.bin); the
// controller answers "OK" (or "ERR reason") once it has a partition for it, writes it there and
// answers "DONE" when it has checked it, then restarts into it (common/fwupdate.h). Lines end "\n".
#pragma once

#include <stdbool.h>

#define UPDATE_PORT 6505

void update_allow(bool on);                            // listens or not, as remote access says
void update_poll(void);                                // core 0, every millisecond
void update_keep(void);                                // after start-up: keeps an image being tried
