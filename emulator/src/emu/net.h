/* Host network for the modem. See net.c. */
#ifndef EMU_NET_H
#define EMU_NET_H

#include "../core/machine.h"

/* Fills the host_if network callbacks. */
void emu_net_install(host_if *hi);

#endif
