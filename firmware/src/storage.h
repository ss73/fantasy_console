// The microSD card's file system (FatFs over sd.c): mounting, and what the console reads from it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Mounts the card if one is in and it isn't mounted; true when it is. A card that stops answering
// is mounted again on the next call.
bool storage_mount(void);
bool storage_mounted(void);
// One line on the card for the status output: its size, type and how many carts /carts holds
const char *storage_status(void);
