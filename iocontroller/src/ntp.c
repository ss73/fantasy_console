// The time from the network (ntp.h): lwIP's SNTP client, polled like the rest of lwIP from core 0's
// loop. It asks pool.ntp.org once the network has given an address, and again every hour
// (lwipopts.h); each answer sets the clock here, which then runs on time_us_64.

#include "ntp.h"

#include <stdio.h>
#include <time.h>

#include "lwip/apps/sntp.h"
#include "pico/cyw43_arch.h"
#include "pico/time.h"

static bool running, known;
static uint64_t offset_us;                             // UTC in microseconds, less time_us_64
static uint64_t synced_at;                             // time_us_64 at the last answer

void ntp_set(unsigned long sec, unsigned long us) {     // (from sntp.c, SNTP_SET_SYSTEM_TIME_US)
    uint64_t now = time_us_64();
    bool first = !known;
    offset_us = (uint64_t)sec * 1000000u + us - now;
    known = true;
    synced_at = now;
    if (first) {
        time_t t = (time_t)sec;
        struct tm tm;
        gmtime_r(&t, &tm);
        printf("ntp: %04d-%02d-%02d %02d:%02d:%02d UTC\n", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
               tm.tm_min, tm.tm_sec);
    }
}

void ntp_poll(void) {
    if (running || cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP)
        return;
    sntp_setoperatingmode(SNTP_OPMODE_POLL);
    sntp_setservername(0, "pool.ntp.org");
    sntp_init();
    running = true;
}

bool ntp_now_ms(uint64_t *ms) {
    if (!known)
        return false;
    *ms = (offset_us + time_us_64()) / 1000u;
    return true;
}

uint32_t ntp_minutes_since(void) {
    return known ? (uint32_t)((time_us_64() - synced_at) / 60000000u) : 0;
}
