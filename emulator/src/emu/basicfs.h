/* BASIC support on the desktop: the built-in BASIC ROM (bank 2) and the
 * folder that stands in for the console's /basic on the SD card. */
#ifndef EMU_BASICFS_H
#define EMU_BASICFS_H

#include <stddef.h>
#include "../core/machine.h"

/* Loads the built-in BASIC into ROM bank 2. */
void emu_load_basic(machine *m);

/* Adds the BASIC file callbacks to hi (ctx must be the emu_host). */
void emu_basicfs_init(host_if *hi);

/* Overrides the BASIC folder. By default it is "basic" next to the loaded
 * program, or "./basic" when nothing is loaded. */
void emu_set_basic_dir(const char *dir);

/* After a frame: if BASIC asked to start a cart or program (CART"name"),
 * copies its path and returns 1. */
int emu_take_program_request(char *path, size_t n);

#endif
