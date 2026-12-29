/* SID personality: plays a PSID tune (a .sid file run as a cart) on the console's chips. */
#ifndef EMU_SIDCART_H
#define EMU_SIDCART_H

#include <stddef.h>
#include <stdint.h>
#include "../core/machine.h"

typedef struct sidcart sidcart;

/* The memory a player takes (the C64's 64 KB and a little more); the caller provides it. */
size_t sidcart_size(void);

/* Starts playing the tune in psid (kept, not copied: it must stay until sidcart_stop) with the
 * player's screen, in mem (sidcart_size() bytes). The 65C02 is halted; the tune runs through the
 * machine's line hook, its writes to the APU stamped with their moment on the C64's clock. A tune
 * that can't play (an RSID, say) shows why on the screen. */
sidcart *sidcart_start(machine *m, void *mem, const uint8_t *psid, uint32_t len);
void sidcart_stop(sidcart *c);
/* The machine went on for this many cycles without the line hook (the system menu was open):
 * the tune carries on from where it stopped instead of catching up */
void sidcart_paused(sidcart *c, uint64_t cycles);

/* The title in a PSID or RSID file's header, or NULL if data isn't one */
const char *sidcart_title(const uint8_t *data, uint32_t len, char out[33]);

#endif
