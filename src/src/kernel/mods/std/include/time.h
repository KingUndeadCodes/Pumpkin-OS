#ifndef _TIME_H
#define _TIME_H 1

#include "../../dev/cmos/cmos.h"
#include <stddef.h>
#include <stdint.h>

#ifndef NULL
#define NULL ((void*)0)
#endif

#ifndef __utc
#define __utc "UTC"
#endif

// timer_ticks (mods/dev/pit/pit.h) increments at this rate once pit_init()
// has been called with a matching hz, so clock() is directly comparable to
// real elapsed seconds via clock() / CLOCKS_PER_SEC.
#define CLOCKS_PER_SEC 1000

typedef long int clock_t;
typedef long int time_t;

struct tm {
    int tm_sec;    // Seconds [0,60].
    int tm_min;    // Minutes [0,59].
    int tm_hour;   // Hour [0,23].
    int tm_mday;   // Day of month [1,31].
    int tm_mon;    // Month of year [0,11].
    int tm_year;   // Years since 1900.
    int tm_wday;   // Day of week [0,6] (Sunday =0).
    int tm_yday;   // Day of year [0,365].
    int tm_isdstl; // Daylight Savings flag.
    long int tm_gmtoff;
    const char *tm_zone;
}; // __attribute__((packed))

struct timespec {
    time_t  tv_sec;    // Seconds.
    long    tv_nsec;   // Nanoseconds.
};

clock_t clock(void);
double difftime(time_t t1, time_t t2);
struct tm *gmtime(const time_t *time);
struct tm *gmtime_r(const time_t *time, struct tm *res);
struct tm *localtime(const time_t *time);
time_t mktime(struct tm *tm);
size_t strftime(char *s, size_t max, const char *format, const struct tm *tm);
time_t time(time_t *tloc);

// Milliseconds since the Unix epoch. Cheap (no CMOS access on the common
// path) — backed by a periodically-resynced (unix_seconds, timer_ticks)
// reference pair rather than reading the RTC every call.
uint64_t unix_millis(void);

// Same as unix_millis() but whole seconds, avoiding a 64-bit division (see
// unix_millis()'s call site notes / docs/DOCS.md for why that matters here).
time_t cached_unix_time(void);

#endif