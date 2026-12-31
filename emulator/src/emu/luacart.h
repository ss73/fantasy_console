/* Lua personality: runs a Lua cart on the same chips as the 6502. */
#ifndef EMU_LUACART_H
#define EMU_LUACART_H

#include <stddef.h>
#include "../core/machine.h"

typedef struct luacart luacart;

/* The cart's MUS and PCM chunks, for music(), sfx() and sample() (NULL: none) */
typedef struct {
    const uint8_t *mus, *pcm;
    uint32_t mus_len, pcm_len;
} luacart_sound;

/* Starts a Lua program: sets up the display, runs the chunk and init().
 * The 6502 is halted; update() and draw() then run at the start of every
 * frame through the machine's frame hook. Returns NULL with a message in
 * err if the source does not load. */
luacart *luacart_start(machine *m, const char *source, size_t len, const char *name, const luacart_sound *snd,
                       char *err, size_t errlen);
void luacart_stop(luacart *c);

#ifdef MACHINE_CHIPS_EXTERNAL
/* The firmware runs Lua in real time: the music's ticks and the raster callback are due when
 * luacart_due says so (core 1's position from luacart_now); luacart_poll runs them while Lua is idle
 * (on Lua's stack), and
 * luacart_interrupt (safe in an interrupt handler) has Lua run them at its next instruction */
void luacart_begin_frame(luacart *c);   /* shows the finished frame; frame_hook then runs the next */
bool luacart_due(luacart *c);
void luacart_poll(luacart *c);
void luacart_interrupt(luacart *c);
#endif

#endif
