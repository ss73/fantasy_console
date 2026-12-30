// The date and time (datetime.h): calendar arithmetic on days since 1970 (Howard Hinnant's
// algorithms) and the EU's and the US's summer time rules.

#include "datetime.h"

#include "link.h"

static int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)((int64_t)yoe + era * 400 + (*m <= 2));
}

static int weekday(int64_t days) {                     // 0 Sunday (1 January 1970 was a Thursday)
    return (int)(((days % 7) + 11) % 7);
}

static int64_t sunday_on_or_after(int64_t days) {
    return days + (7 - weekday(days)) % 7;
}

static int64_t last_sunday(int y, unsigned m) {        // of the month
    int64_t next = m == 12 ? days_from_civil(y + 1, 1, 1) : days_from_civil(y, m + 1, 1);
    return sunday_on_or_after(next - 7);
}

static int64_t floor_div(int64_t a, int64_t b) {
    return a / b - (a % b != 0 && (a < 0) != (b < 0));
}

static bool summer(int64_t utc, int zone, int dst) {   // utc: seconds
    int y;
    unsigned m, d;
    if (dst == LINK_DST_EU) {                          // last Sunday in March to last in October, 01:00 UTC
        civil_from_days(floor_div(utc, 86400), &y, &m, &d);
        return utc >= last_sunday(y, 3) * 86400 + 3600 && utc < last_sunday(y, 10) * 86400 + 3600;
    }
    if (dst == LINK_DST_US) {                          // second Sunday in March to first in November, 02:00 local
        int64_t std = utc + zone * 900;                // (standard time: 02:00 summer time is 01:00)
        civil_from_days(floor_div(std, 86400), &y, &m, &d);
        int64_t start = (sunday_on_or_after(days_from_civil(y, 3, 1)) + 7) * 86400 + 7200;
        int64_t end = sunday_on_or_after(days_from_civil(y, 11, 1)) * 86400 + 3600;
        return std >= start && std < end;
    }
    return false;
}

void datetime_local(uint64_t utc_ms, int zone, int dst, datetime *out) {
    int64_t utc = (int64_t)(utc_ms / 1000);
    out->summer = summer(utc, zone, dst);
    int64_t t = utc + zone * 900 + (out->summer ? 3600 : 0);
    int64_t days = floor_div(t, 86400), secs = t - days * 86400;
    int y;
    unsigned m, d;
    civil_from_days(days, &y, &m, &d);
    out->year = (int16_t)y, out->month = (uint8_t)m, out->day = (uint8_t)d;
    out->hour = (uint8_t)(secs / 3600), out->min = (uint8_t)(secs / 60 % 60), out->sec = (uint8_t)(secs % 60);
    out->wday = (uint8_t)weekday(days);
}

bool datetime_now(datetime *out) {
    uint64_t ms;
    int8_t zone;
    uint8_t dst;
    if (!link_clock(&ms, &zone, &dst))
        return false;
    datetime_local(ms, zone, dst, out);
    return true;
}
