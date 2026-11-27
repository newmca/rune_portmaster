/* winmm: the multimedia timer, joysticks and waveOut.
 *
 * Who calls what: WinDrv.dll probes joysticks (joyGetNumDevs, then
 * joyGetDevCapsA(0, caps, 0x194) whose non-zero result it only logs, and
 * joyGetPosEx when joystick input is enabled, using the data only on
 * JOYERR_NOERROR). The handheld has none: gptokeyb maps the pad to keys.
 * timeSetEvent and waveOut are imported only by the game's own
 * OpenAL32.dll, which runeloader replaces with the host OpenAL, so no
 * game code reaches them; they still behave as on a machine without
 * sound devices (waveOut) or as Windows does (timers). */
#define _GNU_SOURCE
#include "rl.h"
#include "misc_win.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- Time ---- */

static DWORD now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static DWORD WINAPI mm_timeGetTime(void)
{
    return now_ms();
}
RL_EXPORT("winmm.dll", "timeGetTime", mm_timeGetTime);

static MMRESULT WINAPI mm_timeGetSystemTime(LPMMTIME t, UINT size)
{
    if (!t || size < sizeof *t)
        return MMSYSERR_INVALPARAM;
    t->wType = TIME_MS;
    t->u.ms = now_ms();
    return MMSYSERR_NOERROR;
}
RL_EXPORT("winmm.dll", "timeGetSystemTime", mm_timeGetSystemTime);

#define PERIOD_MIN 1u
#define PERIOD_MAX 1000000u

static MMRESULT WINAPI mm_timeGetDevCaps(LPTIMECAPS caps, UINT size)
{
    if (!caps || size < sizeof *caps)
        return TIMERR_NOCANDO;
    caps->wPeriodMin = PERIOD_MIN;
    caps->wPeriodMax = PERIOD_MAX;
    return TIMERR_NOERROR;
}
RL_EXPORT("winmm.dll", "timeGetDevCaps", mm_timeGetDevCaps);

/* The host scheduler already gives millisecond sleeps. */
static MMRESULT WINAPI mm_timeBeginPeriod(UINT period)
{
    return (period < PERIOD_MIN || period > PERIOD_MAX) ? TIMERR_NOCANDO : TIMERR_NOERROR;
}
RL_EXPORT("winmm.dll", "timeBeginPeriod", mm_timeBeginPeriod);

static MMRESULT WINAPI mm_timeEndPeriod(UINT period)
{
    return (period < PERIOD_MIN || period > PERIOD_MAX) ? TIMERR_NOCANDO : TIMERR_NOERROR;
}
RL_EXPORT("winmm.dll", "timeEndPeriod", mm_timeEndPeriod);

/* ---- Multimedia timers ----
 * One host thread per timer, with a TEB and DLL_THREAD_ATTACH like any
 * thread that runs game code. timeKillEvent from another thread waits
 * until a callback in progress has returned, so no callback runs after it
 * (what TIME_KILL_SYNCHRONOUS promises; harmless otherwise); from inside
 * the callback it only marks the timer, which then ends after the
 * callback returns. */

struct mm_timer {
    struct mm_timer *next;
    UINT id;
    UINT delay;
    UINT flags;
    void *callback;           /* LPTIMECALLBACK or event HANDLE */
    DWORD_PTR user;
    pthread_t thread;
    pthread_cond_t cond;      /* signalled on kill; uses timer_lock */
    int killed;
    int killed_by_self;
};

static pthread_mutex_t timer_lock = PTHREAD_MUTEX_INITIALIZER;
static struct mm_timer *timers;
static UINT next_timer_id = 1;

typedef BOOL (WINAPI *event_fn)(HANDLE);

static void timer_fire(struct mm_timer *t)
{
    UINT kind = t->flags & (TIME_CALLBACK_EVENT_SET | TIME_CALLBACK_EVENT_PULSE);
    if (!kind) {
        ((LPTIMECALLBACK)t->callback)(t->id, 0, t->user, 0, 0);
        return;
    }
    const char *name = kind == TIME_CALLBACK_EVENT_SET ? "SetEvent" : "PulseEvent";
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", name, 0);
    if (e)
        ((event_fn)e->addr)((HANDLE)t->callback);
    else
        FIXME("timeSetEvent: kernel32 %s missing", name);
}

static void timespec_add_ms(struct timespec *ts, UINT ms)
{
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

static int timespec_before(const struct timespec *a, const struct timespec *b)
{
    return a->tv_sec < b->tv_sec || (a->tv_sec == b->tv_sec && a->tv_nsec < b->tv_nsec);
}

static void *timer_thread(void *arg)
{
    struct mm_timer *t = arg;
    /* A new pthread inherits its creator's %fs, which rl_thread_attach
     * would take for a TEB of our own (and rl_thread_detach would unmap). */
    __asm__ volatile("movw %w0, %%fs" ::"r"(0));
    rl_thread_attach();
    rl_modules_thread_notify(DLL_THREAD_ATTACH);

    struct timespec deadline, now;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    timespec_add_ms(&deadline, t->delay);
    pthread_mutex_lock(&timer_lock);
    while (!t->killed) {
        int r = pthread_cond_timedwait(&t->cond, &timer_lock, &deadline);
        if (t->killed)
            break;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (r != ETIMEDOUT && timespec_before(&now, &deadline))
            continue;
        pthread_mutex_unlock(&timer_lock);
        timer_fire(t);
        pthread_mutex_lock(&timer_lock);
        if (!(t->flags & TIME_PERIODIC))
            break;
        /* Keep the cadence; if callbacks overran a whole period, restart
         * it from now rather than firing a burst to catch up. */
        timespec_add_ms(&deadline, t->delay);
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (timespec_before(&deadline, &now)) {
            deadline = now;
            timespec_add_ms(&deadline, t->delay);
        }
    }
    /* A one-shot timer that fired ends by itself: its id is gone. */
    int self_free = !t->killed || t->killed_by_self;
    if (!t->killed) {
        for (struct mm_timer **pp = &timers; *pp; pp = &(*pp)->next)
            if (*pp == t) {
                *pp = t->next;
                break;
            }
    }
    pthread_mutex_unlock(&timer_lock);

    rl_modules_thread_notify(DLL_THREAD_DETACH);
    rl_thread_detach();
    if (self_free) {
        pthread_detach(pthread_self());
        pthread_cond_destroy(&t->cond);
        free(t);
    }
    return NULL;
}

static MMRESULT WINAPI mm_timeSetEvent(UINT delay, UINT resolution, LPTIMECALLBACK proc, DWORD_PTR user, UINT flags)
{
    if (delay < PERIOD_MIN || delay > PERIOD_MAX || !proc)
        return 0;
    struct mm_timer *t = calloc(1, sizeof *t);
    if (!t)
        return 0;
    t->delay = delay;
    t->flags = flags;
    t->callback = (void *)proc;
    t->user = user;
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&t->cond, &ca);
    pthread_condattr_destroy(&ca);

    pthread_mutex_lock(&timer_lock);
    t->id = next_timer_id++;
    if (!next_timer_id)
        next_timer_id = 1;
    t->next = timers;
    timers = t;
    UINT id = t->id;
    /* Created under the lock, so a kill cannot see the timer before its
     * thread id is known. */
    if (pthread_create(&t->thread, NULL, timer_thread, t)) {
        timers = t->next;
        pthread_mutex_unlock(&timer_lock);
        pthread_cond_destroy(&t->cond);
        free(t);
        ERR("timeSetEvent: cannot create the timer thread");
        return 0;
    }
    pthread_mutex_unlock(&timer_lock);
    TRACE("timeSetEvent(%u ms, flags 0x%x) = %u", delay, flags, id);
    return id;
}
RL_EXPORT("winmm.dll", "timeSetEvent", mm_timeSetEvent);

static MMRESULT WINAPI mm_timeKillEvent(UINT id)
{
    pthread_mutex_lock(&timer_lock);
    struct mm_timer *t = NULL;
    for (struct mm_timer **pp = &timers; *pp; pp = &(*pp)->next) {
        if ((*pp)->id == id) {
            t = *pp;
            *pp = t->next;
            break;
        }
    }
    if (!t) {
        pthread_mutex_unlock(&timer_lock);
        return MMSYSERR_INVALPARAM;
    }
    t->killed = 1;
    pthread_cond_signal(&t->cond);
    if (pthread_equal(t->thread, pthread_self())) {
        t->killed_by_self = 1;
        pthread_mutex_unlock(&timer_lock);
        return TIMERR_NOERROR;
    }
    pthread_mutex_unlock(&timer_lock);
    pthread_join(t->thread, NULL);
    pthread_cond_destroy(&t->cond);
    free(t);
    return TIMERR_NOERROR;
}
RL_EXPORT("winmm.dll", "timeKillEvent", mm_timeKillEvent);

/* ---- Joysticks: none ---- */

static UINT WINAPI mm_joyGetNumDevs(void)
{
    return 0;
}
RL_EXPORT("winmm.dll", "joyGetNumDevs", mm_joyGetNumDevs);

/* Wine (and Windows without a joystick driver) answer MMSYSERR_NODRIVER. */
static MMRESULT WINAPI mm_joyGetDevCapsA(UINT_PTR id, void *caps, UINT size)
{
    return MMSYSERR_NODRIVER;
}
RL_EXPORT("winmm.dll", "joyGetDevCapsA", mm_joyGetDevCapsA);

static MMRESULT WINAPI mm_joyGetDevCapsW(UINT_PTR id, void *caps, UINT size)
{
    return MMSYSERR_NODRIVER;
}
RL_EXPORT("winmm.dll", "joyGetDevCapsW", mm_joyGetDevCapsW);

static MMRESULT WINAPI mm_joyGetPos(UINT id, void *info)
{
    return JOYERR_UNPLUGGED;
}
RL_EXPORT("winmm.dll", "joyGetPos", mm_joyGetPos);

static MMRESULT WINAPI mm_joyGetPosEx(UINT id, void *info)
{
    return JOYERR_UNPLUGGED;
}
RL_EXPORT("winmm.dll", "joyGetPosEx", mm_joyGetPosEx);

/* ---- waveOut: no devices ----
 * Opening fails with MMSYSERR_NODRIVER; no handle can exist, so calls on
 * one fail with MMSYSERR_INVALHANDLE, as Windows answers for a bad handle. */

static UINT WINAPI mm_waveOutGetNumDevs(void)
{
    return 0;
}
RL_EXPORT("winmm.dll", "waveOutGetNumDevs", mm_waveOutGetNumDevs);

static MMRESULT WINAPI mm_waveOutGetDevCapsA(UINT_PTR id, void *caps, UINT size)
{
    return MMSYSERR_BADDEVICEID;
}
RL_EXPORT("winmm.dll", "waveOutGetDevCapsA", mm_waveOutGetDevCapsA);

static MMRESULT WINAPI mm_waveOutOpen(HANDLE *out, UINT id, const void *fmt, DWORD_PTR cb, DWORD_PTR inst, DWORD flags)
{
    if (out)
        *out = NULL;
    return MMSYSERR_NODRIVER;
}
RL_EXPORT("winmm.dll", "waveOutOpen", mm_waveOutOpen);

static MMRESULT WINAPI mm_waveOutClose(HANDLE h)
{
    return MMSYSERR_INVALHANDLE;
}
RL_EXPORT("winmm.dll", "waveOutClose", mm_waveOutClose);

static MMRESULT WINAPI mm_waveOutHdr(HANDLE h, void *hdr, UINT size)
{
    return MMSYSERR_INVALHANDLE;
}
RL_EXPORT("winmm.dll", "waveOutPrepareHeader", mm_waveOutHdr);
RL_EXPORT("winmm.dll", "waveOutUnprepareHeader", mm_waveOutHdr);
RL_EXPORT("winmm.dll", "waveOutWrite", mm_waveOutHdr);

static MMRESULT WINAPI mm_waveOutReset(HANDLE h)
{
    return MMSYSERR_INVALHANDLE;
}
RL_EXPORT("winmm.dll", "waveOutReset", mm_waveOutReset);
RL_EXPORT("winmm.dll", "waveOutPause", mm_waveOutReset);
RL_EXPORT("winmm.dll", "waveOutRestart", mm_waveOutReset);
