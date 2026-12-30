// The date and time on the console (datetime.c): UTC from the I/O controller, which has it from the
// network (LINK_CTRL_TIME), shown in the time zone and with the summer time chosen in the system
// menu's Clock page. Files written to the card are dated with it (get_fattime in storage.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int16_t year;
    uint8_t month, day;                                // 1-12, 1-31
    uint8_t hour, min, sec;
    uint8_t wday;                                      // 0 Sunday
    bool summer;                                       // summer time is on
} datetime;

// utc_ms: milliseconds since 1970; zone: quarter hours east of UTC; dst: LINK_DST_*
void datetime_local(uint64_t utc_ms, int zone, int dst, datetime *out);
bool datetime_now(datetime *out);                      // local; false: no time from the network yet
