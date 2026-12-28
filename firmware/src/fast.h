#pragma once
#include "pico.h"

// Hot code and data kept off the main SRAM that core 1 and the DMA keep busy: in the XIP cache
// pinned as 16 KB of SRAM, when the build has that. The 65C02 console doesn't: it needs the cache
// for the cold code it leaves in flash (ld/), so there these are in main SRAM like the rest.
#if PICO_USE_XIP_CACHE_AS_RAM
#define XIP_FAST(group) __in_xip_ram(group)
#else
#define XIP_FAST(group)
#endif

// Code that runs only at start-up or rarely, kept in flash by the console's linker script (ld/) and
// run through the XIP cache; elsewhere it is copied to SRAM with everything else
#define COLD __attribute__((section(".cold_text"), noinline))
