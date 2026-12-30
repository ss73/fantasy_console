// The time from the network (ntp.c): SNTP once Wi-Fi is up, UTC kept here and sent to the console
// (LINK_CTRL_TIME), which shows it and dates files on the card with it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

void ntp_poll(void);                                   // core 0, every millisecond: starts SNTP once connected
bool ntp_now_ms(uint64_t *ms);                         // UTC, milliseconds since 1970; false: not known yet
uint32_t ntp_minutes_since(void);                      // since the network last gave the time
