/* Lua personality: runs a Lua cart on the same chips as the 6502. */
#ifndef EMU_LUACART_H
#define EMU_LUACART_H

#include <stddef.h>
#include "../core/machine.h"

typedef struct luacart luacart;

/* Starts a Lua program: sets up the display, runs the chunk and init().
 * The 6502 is halted; update() and draw() then run at the start of every
 * frame through the machine's frame hook. Returns NULL with a message in
 * err if the source does not load. */
luacart *luacart_start(machine *m, const char *source, size_t len, const char *name, char *err, size_t errlen);
void luacart_stop(luacart *c);

#endif
