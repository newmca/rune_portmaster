/* msvcr90: time functions. struct tm is MSVC's (nine ints, not glibc's), time
 * values are 64-bit, and the calendar arithmetic is done here so dates past
 * 2038 work although the 32-bit host's time_t does not. The host is only
 * asked for the local time zone offset. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define MSVCR "msvcr90.dll"

typedef struct {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
} crt_tm;
_Static_assert(sizeof(crt_tm) == 36, "MSVC struct tm is nine ints");

#define CRT_MAX_TIME64 32535215999LL   /* 3000-12-31 23:59:59 UTC (_MAX__TIME64_T) */
#define CRT_MAX_TIME32 0x7fffffffLL

static __thread crt_tm tls_tm;

/* Days since 1970-01-01 of a proleptic Gregorian date (Hinnant's algorithm). */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yy + (*m <= 2);
}

static void tm_from_secs(int64_t secs, crt_tm *tm, int isdst)
{
    int64_t days = secs >= 0 ? secs / 86400 : -((-secs + 86399) / 86400);
    int64_t rem = secs - days * 86400;
    int64_t y;
    unsigned m, d;
    civil_from_days(days, &y, &m, &d);
    tm->tm_year = (int)(y - 1900);
    tm->tm_mon = (int)m - 1;
    tm->tm_mday = (int)d;
    tm->tm_hour = (int)(rem / 3600);
    tm->tm_min = (int)(rem % 3600 / 60);
    tm->tm_sec = (int)(rem % 60);
    int64_t wd = (days + 4) % 7;   /* 1970-01-01 was a Thursday */
    tm->tm_wday = (int)(wd < 0 ? wd + 7 : wd);
    tm->tm_yday = (int)(days - days_from_civil(y, 1, 1));
    tm->tm_isdst = isdst;
}

/* Seconds east of UTC of the host's local time at UTC time t. */
static int local_offset(int64_t t, int *isdst)
{
    if (t < 0)
        t = 0;
    if (t > CRT_MAX_TIME32)
        t = CRT_MAX_TIME32 - 365 * 86400;   /* same season, still representable */
    time_t tt = (time_t)t;
    struct tm lt;
    if (!localtime_r(&tt, &lt)) {
        *isdst = 0;
        return 0;
    }
    *isdst = lt.tm_isdst > 0;
    return (int)lt.tm_gmtoff;
}

static crt_tm *do_gmtime(const int64_t *t)
{
    if (!t || *t < 0 || *t > CRT_MAX_TIME64) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    tm_from_secs(*t, &tls_tm, 0);
    return &tls_tm;
}

static crt_tm *do_localtime(const int64_t *t)
{
    if (!t || *t < 0 || *t > CRT_MAX_TIME64) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    int isdst;
    int off = local_offset(*t, &isdst);
    tm_from_secs(*t + off, &tls_tm, isdst);
    return &tls_tm;
}

static int64_t do_mktime(crt_tm *tm)
{
    if (!tm) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    /* Normalise month into the year, then let days_from_civil carry days. */
    int64_t year = (int64_t)tm->tm_year + 1900;
    int64_t mon = tm->tm_mon;
    year += mon >= 0 ? mon / 12 : -((11 - mon) / 12);
    mon = ((mon % 12) + 12) % 12;
    int64_t local = (days_from_civil(year, (unsigned)mon + 1, 1) + tm->tm_mday - 1) * 86400 +
                    (int64_t)tm->tm_hour * 3600 + (int64_t)tm->tm_min * 60 + tm->tm_sec;
    int isdst;
    int64_t t = local - local_offset(local, &isdst);
    t = local - local_offset(t, &isdst);
    if (local < 0 || t > CRT_MAX_TIME64) {
        return -1;
    }
    tm_from_secs(local, tm, isdst);
    return t;
}

static int64_t CDECL crt_time64(int64_t *out)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    int64_t t = ts.tv_sec;
    if (out)
        *out = t;
    return t;
}
RL_EXPORT(MSVCR, "_time64", crt_time64);

static int32_t CDECL crt_time32(int32_t *out)
{
    int32_t t = (int32_t)crt_time64(NULL);
    if (out)
        *out = t;
    return t;
}
RL_EXPORT(MSVCR, "time", crt_time32);
RL_EXPORT(MSVCR, "_time32", crt_time32);

static crt_tm *CDECL crt_gmtime64(const int64_t *t) { return do_gmtime(t); }
RL_EXPORT(MSVCR, "_gmtime64", crt_gmtime64);

static crt_tm *CDECL crt_localtime64(const int64_t *t) { return do_localtime(t); }
RL_EXPORT(MSVCR, "_localtime64", crt_localtime64);

static crt_tm *CDECL crt_gmtime32(const int32_t *t)
{
    int64_t v = t ? *t : 0;
    return t ? do_gmtime(&v) : (crt_errno = CRT_EINVAL, NULL);
}
RL_EXPORT(MSVCR, "gmtime", crt_gmtime32);
RL_EXPORT(MSVCR, "_gmtime32", crt_gmtime32);

static crt_tm *CDECL crt_localtime32(const int32_t *t)
{
    int64_t v = t ? *t : 0;
    return t ? do_localtime(&v) : (crt_errno = CRT_EINVAL, NULL);
}
RL_EXPORT(MSVCR, "localtime", crt_localtime32);
RL_EXPORT(MSVCR, "_localtime32", crt_localtime32);

static int64_t CDECL crt_mktime64(crt_tm *tm) { return do_mktime(tm); }
RL_EXPORT(MSVCR, "_mktime64", crt_mktime64);

static int32_t CDECL crt_mktime32(crt_tm *tm)
{
    int64_t t = do_mktime(tm);
    return t < 0 || t > CRT_MAX_TIME32 ? -1 : (int32_t)t;
}
RL_EXPORT(MSVCR, "mktime", crt_mktime32);
RL_EXPORT(MSVCR, "_mktime32", crt_mktime32);

static double CDECL crt_difftime64(int64_t a, int64_t b) { return (double)(a - b); }
RL_EXPORT(MSVCR, "_difftime64", crt_difftime64);

/* clock(): milliseconds since the process started (CLOCKS_PER_SEC is 1000). */
static struct timespec clock_base;
static void __attribute__((constructor)) clock_init(void)
{
    clock_gettime(CLOCK_MONOTONIC, &clock_base);
}

static long CDECL crt_clock(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)((ts.tv_sec - clock_base.tv_sec) * 1000 + (ts.tv_nsec - clock_base.tv_nsec) / 1000000);
}
RL_EXPORT(MSVCR, "clock", crt_clock);

static void CDECL crt_tzset(void) { tzset(); }
RL_EXPORT(MSVCR, "_tzset", crt_tzset);

/* ---- _strdate / _strtime ("MM/DD/YY", "HH:MM:SS", 9 characters each) ---- */

static void now_local(crt_tm *tm)
{
    int64_t t = crt_time64(NULL);
    int isdst;
    int off = local_offset(t, &isdst);
    tm_from_secs(t + off, tm, isdst);
}

static void format_date(char *out)
{
    crt_tm tm;
    now_local(&tm);
    char tmp[40];
    snprintf(tmp, sizeof tmp, "%02d/%02d/%02d", tm.tm_mon + 1, tm.tm_mday, tm.tm_year % 100);
    memcpy(out, tmp, 9);
}

static void format_time(char *out)
{
    crt_tm tm;
    now_local(&tm);
    char tmp[40];
    snprintf(tmp, sizeof tmp, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    memcpy(out, tmp, 9);
}

static void widen(WCHAR *out, const char *s)
{
    do
        *out++ = (unsigned char)*s;
    while (*s++);
}

static char *CDECL crt_strdate(char *buf)
{
    if (!buf) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    format_date(buf);
    return buf;
}
RL_EXPORT(MSVCR, "_strdate", crt_strdate);

static char *CDECL crt_strtime(char *buf)
{
    if (!buf) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    format_time(buf);
    return buf;
}
RL_EXPORT(MSVCR, "_strtime", crt_strtime);

static WCHAR *CDECL crt_wstrdate(WCHAR *buf)
{
    char tmp[16];
    if (!buf) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    format_date(tmp);
    widen(buf, tmp);
    return buf;
}
RL_EXPORT(MSVCR, "_wstrdate", crt_wstrdate);

static WCHAR *CDECL crt_wstrtime(WCHAR *buf)
{
    char tmp[16];
    if (!buf) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    format_time(tmp);
    widen(buf, tmp);
    return buf;
}
RL_EXPORT(MSVCR, "_wstrtime", crt_wstrtime);
