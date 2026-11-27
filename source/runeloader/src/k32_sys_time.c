/* kernel32 time: tick counts, the performance counter, system/local time,
 * FILETIME/SYSTEMTIME conversion, time zone and Sleep. */
#define _GNU_SOURCE
#include "k32_sys.h"

#include <errno.h>
#include <sched.h>
#include <string.h>
#include <time.h>

#define FILETIME_UNIX_DIFF 11644473600LL   /* 1601-01-01 to 1970-01-01, seconds */
#define DAYS_1601_TO_1970  134774LL

static ULONGLONG ft_get(const FILETIME *f)
{
    return ((ULONGLONG)f->dwHighDateTime << 32) | f->dwLowDateTime;
}

static void ft_set(FILETIME *f, ULONGLONG v)
{
    f->dwLowDateTime = (DWORD)v;
    f->dwHighDateTime = (DWORD)(v >> 32);
}

/* Proleptic Gregorian calendar <-> days since 1970-01-01 (H. Hinnant). */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d)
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
    *y = (int)(yy + (*m <= 2));
}

static void filetime_to_systemtime(ULONGLONG t, SYSTEMTIME *st)
{
    ULONGLONG secs = t / 10000000ULL;
    int64_t days = (int64_t)(secs / 86400);
    unsigned rem = (unsigned)(secs % 86400);
    int y;
    unsigned m, d;
    civil_from_days(days - DAYS_1601_TO_1970, &y, &m, &d);
    st->wYear = (WORD)y;
    st->wMonth = (WORD)m;
    st->wDay = (WORD)d;
    st->wDayOfWeek = (WORD)((days + 1) % 7);   /* 1601-01-01 was a Monday */
    st->wHour = (WORD)(rem / 3600);
    st->wMinute = (WORD)(rem % 3600 / 60);
    st->wSecond = (WORD)(rem % 60);
    st->wMilliseconds = (WORD)(t / 10000ULL % 1000);
}

static BOOL WINAPI k32_FileTimeToSystemTime(const FILETIME *ft, SYSTEMTIME *st)
{
    ULONGLONG t = ft_get(ft);
    if (t >> 63) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    filetime_to_systemtime(t, st);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "FileTimeToSystemTime", k32_FileTimeToSystemTime);

static BOOL WINAPI k32_SystemTimeToFileTime(const SYSTEMTIME *st, FILETIME *ft)
{
    static const unsigned mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int leap = (st->wYear % 4 == 0 && st->wYear % 100 != 0) || st->wYear % 400 == 0;
    if (st->wYear < 1601 || st->wYear > 30827 || st->wMonth < 1 || st->wMonth > 12 ||
        st->wDay < 1 || st->wDay > mdays[st->wMonth - 1] + (st->wMonth == 2 && leap) ||
        st->wHour > 23 || st->wMinute > 59 || st->wSecond > 59 || st->wMilliseconds > 999) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    int64_t days = days_from_civil(st->wYear, st->wMonth, st->wDay) + DAYS_1601_TO_1970;
    ULONGLONG secs = (ULONGLONG)days * 86400 + st->wHour * 3600u + st->wMinute * 60u + st->wSecond;
    ft_set(ft, secs * 10000000ULL + (ULONGLONG)st->wMilliseconds * 10000ULL);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SystemTimeToFileTime", k32_SystemTimeToFileTime);

static ULONGLONG realtime_filetime(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return rl_unix_to_filetime(ts.tv_sec, ts.tv_nsec);
}

static void WINAPI k32_GetSystemTimeAsFileTime(FILETIME *ft)
{
    ft_set(ft, realtime_filetime());
}
RL_EXPORT("kernel32.dll", "GetSystemTimeAsFileTime", k32_GetSystemTimeAsFileTime);

static void WINAPI k32_GetSystemTime(SYSTEMTIME *st)
{
    filetime_to_systemtime(realtime_filetime(), st);
}
RL_EXPORT("kernel32.dll", "GetSystemTime", k32_GetSystemTime);

static void WINAPI k32_GetLocalTime(SYSTEMTIME *st)
{
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    st->wYear = (WORD)(tm.tm_year + 1900);
    st->wMonth = (WORD)(tm.tm_mon + 1);
    st->wDayOfWeek = (WORD)tm.tm_wday;
    st->wDay = (WORD)tm.tm_mday;
    st->wHour = (WORD)tm.tm_hour;
    st->wMinute = (WORD)tm.tm_min;
    st->wSecond = (WORD)(tm.tm_sec > 59 ? 59 : tm.tm_sec);   /* no leap-second 60 on Windows */
    st->wMilliseconds = (WORD)(ts.tv_nsec / 1000000);
}
RL_EXPORT("kernel32.dll", "GetLocalTime", k32_GetLocalTime);

/* UTC offset (seconds east) in force at a FILETIME instant. */
static long utc_offset_at(ULONGLONG ft)
{
    time_t t = (time_t)(ft / 10000000ULL) - FILETIME_UNIX_DIFF;
    struct tm tm;
    if (!localtime_r(&t, &tm))
        return 0;
    return tm.tm_gmtoff;
}

static BOOL WINAPI k32_FileTimeToLocalFileTime(const FILETIME *ft, FILETIME *local)
{
    ULONGLONG t = ft_get(ft);
    ft_set(local, t + (ULONGLONG)((int64_t)utc_offset_at(t) * 10000000LL));
    return TRUE;
}
RL_EXPORT("kernel32.dll", "FileTimeToLocalFileTime", k32_FileTimeToLocalFileTime);

static BOOL WINAPI k32_LocalFileTimeToFileTime(const FILETIME *local, FILETIME *ft)
{
    ULONGLONG l = ft_get(local), utc = l;
    /* The offset depends on the UTC instant, which is what is being found:
     * two refinements settle it except inside a DST gap. */
    for (int i = 0; i < 2; i++)
        utc = l - (ULONGLONG)((int64_t)utc_offset_at(utc) * 10000000LL);
    ft_set(ft, utc);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "LocalFileTimeToFileTime", k32_LocalFileTimeToFileTime);

/* The game only needs local = UTC - Bias to hold for "now", so the current
 * offset (DST included) is reported as the bias, with no transition rules. */
static DWORD WINAPI k32_GetTimeZoneInformation(TIME_ZONE_INFORMATION *tz)
{
    time_t now = time(NULL);
    struct tm tm;
    tzset();
    localtime_r(&now, &tm);
    memset(tz, 0, sizeof *tz);
    tz->Bias = (LONG)(-tm.tm_gmtoff / 60);
    if (tm.tm_zone) {
        rl_a2w(tm.tm_zone, -1, tz->StandardName, 32);
        rl_a2w(tm.tm_zone, -1, tz->DaylightName, 32);
    }
    return 0;   /* TIME_ZONE_ID_UNKNOWN: no daylight-saving transitions described */
}
RL_EXPORT("kernel32.dll", "GetTimeZoneInformation", k32_GetTimeZoneInformation);

/* ---- Counters ---- */

static DWORD WINAPI k32_GetTickCount(void)
{
    return (DWORD)(k32_now_ns() / 1000000);   /* wraps at 2^32 ms like Windows */
}
RL_EXPORT("kernel32.dll", "GetTickCount", k32_GetTickCount);

static ULONGLONG WINAPI k32_GetTickCount64(void)
{
    return (ULONGLONG)(k32_now_ns() / 1000000);
}
RL_EXPORT("kernel32.dll", "GetTickCount64", k32_GetTickCount64);

/* 10 MHz, 100 ns units: UE1 derives its seconds counter from these two. */
static BOOL WINAPI k32_QueryPerformanceFrequency(LARGE_INTEGER *f)
{
    f->LowPart = 10000000;
    f->HighPart = 0;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "QueryPerformanceFrequency", k32_QueryPerformanceFrequency);

static BOOL WINAPI k32_QueryPerformanceCounter(LARGE_INTEGER *c)
{
    uint64_t v = (uint64_t)(k32_now_ns() / 100);
    c->LowPart = (DWORD)v;
    c->HighPart = (LONG)(v >> 32);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "QueryPerformanceCounter", k32_QueryPerformanceCounter);

/* ---- Sleep ---- */

static void sleep_ms(DWORD ms)
{
    if (ms == 0) {
        sched_yield();
        return;
    }
    if (ms == INFINITE) {
        for (;;)
            sleep(3600);
    }
    int64_t t = k32_now_ns() + (int64_t)ms * 1000000LL;
    struct timespec ts = { (time_t)(t / 1000000000LL), (long)(t % 1000000000LL) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
        ;
}

static void WINAPI k32_Sleep(DWORD ms)
{
    sleep_ms(ms);
}
RL_EXPORT("kernel32.dll", "Sleep", k32_Sleep);

/* No APCs, so an alertable sleep is never cut short (WAIT_IO_COMPLETION). */
static DWORD WINAPI k32_SleepEx(DWORD ms, BOOL alertable)
{
    sleep_ms(ms);
    return 0;
}
RL_EXPORT("kernel32.dll", "SleepEx", k32_SleepEx);
