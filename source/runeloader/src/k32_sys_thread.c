/* kernel32 threads, thread-local storage and last-error access.
 *
 * Every Windows thread is a pthread whose trampoline attaches a TEB, runs the
 * DLL thread notifications around the start routine and publishes the exit
 * code through a waitable thread object. ExitThread unwinds with longjmp, not
 * pthread_exit: forced unwinding would have to walk PE frames, which carry no
 * unwind tables. */
#define _GNU_SOURCE
#include "k32_sys.h"

#include <errno.h>
#include <sched.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

typedef DWORD (WINAPI *LPTHREAD_START_ROUTINE)(LPVOID);

#define MIN_THREAD_STACK (1024 * 1024)

struct kthread {
    struct kwait w;              /* must be first */
    struct kthread *next;        /* live-thread list, for TlsFree */
    TEB *teb;
    DWORD tid;
    DWORD exit_code;
    int suspended;               /* CREATE_SUSPENDED not yet resumed (wait lock) */
    int started;                 /* tid/teb valid (wait lock) */
    int priority;
    int has_jmp;
    ULONGLONG created;           /* FILETIME */
    LPTHREAD_START_ROUTINE fn;
    LPVOID param;
    jmp_buf exit_jmp;
};

/* ---- Live threads and TLS slot bitmap ---- */

static pthread_mutex_t tls_mx = PTHREAD_MUTEX_INITIALIZER;
static struct kthread *live_threads;
static uint64_t tls_used;   /* bit i set: slot i allocated */

static void register_thread(struct kthread *t)
{
    pthread_mutex_lock(&tls_mx);
    t->next = live_threads;
    live_threads = t;
    pthread_mutex_unlock(&tls_mx);
}

static void unregister_thread(struct kthread *t)
{
    pthread_mutex_lock(&tls_mx);
    for (struct kthread **p = &live_threads; *p; p = &(*p)->next)
        if (*p == t) {
            *p = t->next;
            break;
        }
    pthread_mutex_unlock(&tls_mx);
}

static void thread_destroy(struct rl_object *o)
{
    struct kthread *t = (struct kthread *)o;
    free(t->w.name);
    free(t);
}

static ULONGLONG now_filetime(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return rl_unix_to_filetime(ts.tv_sec, ts.tv_nsec);
}

static struct kthread *thread_new(void)
{
    struct kthread *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    k32_wait_init(&t->w, RL_H_THREAD, KW_THREAD);
    t->w.obj.destroy = thread_destroy;
    t->created = now_filetime();
    return t;
}

/* The calling thread's object, created on first use for threads (the main
 * thread) that were not started by CreateThread. The thread keeps one
 * reference in its rl_thread.user slot. */
static struct kthread *thread_self(void)
{
    TEB *teb = rl_teb();
    struct kthread *t = teb->rl->user;
    if (t)
        return t;
    t = thread_new();
    if (!t)
        rl_fatal("out of memory");
    t->teb = teb;
    t->tid = teb->UniqueThread;
    t->started = 1;
    teb->rl->user = t;
    register_thread(t);
    return t;
}

struct kwait *k32_thread_current_wait(void)
{
    return &thread_self()->w;
}

static struct kthread *thread_from_handle(HANDLE h)
{
    struct kwait *w = k32_wait_from_handle(h);
    if (w && w->kind != KW_THREAD) {
        rl_object_release(&w->obj);
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return NULL;
    }
    return (struct kthread *)w;
}

/* ---- Thread start and exit ---- */

static void *thread_main(void *arg)
{
    struct kthread *t = arg;
    /* A new pthread inherits the creator's %fs selector (and descriptor), so
     * rl_thread_has_teb() would claim the creator's TEB as ours. Clear the
     * selector first so rl_thread_attach builds a TEB of its own. */
    __asm__ volatile("movw %w0, %%fs" ::"r"(0));
    TEB *teb = rl_thread_attach();
    teb->rl->user = t;
    t->teb = teb;
    t->tid = teb->UniqueThread;
    register_thread(t);

    k32_wait_lock();
    t->started = 1;        /* CreateThread returns once the id is known */
    k32_wait_wake();
    while (t->suspended)
        k32_wait_block(-1);
    k32_wait_unlock();

    rl_modules_thread_notify(DLL_THREAD_ATTACH);
    if (_setjmp(t->exit_jmp) == 0) {
        t->has_jmp = 1;
        DWORD code = t->fn(t->param);
        t->exit_code = code;
    }
    teb->ExceptionList = SEH_CHAIN_END;   /* after ExitThread, frames are gone */
    rl_modules_thread_notify(DLL_THREAD_DETACH);

    unregister_thread(t);
    teb->rl->user = NULL;
    rl_thread_detach();

    k32_wait_lock();
    t->w.signaled = 1;
    k32_wait_wake();
    k32_wait_unlock();
    rl_object_release(&t->w.obj);   /* the thread's own reference */
    return NULL;
}

static HANDLE WINAPI k32_CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE fn,
                                      LPVOID param, DWORD flags, LPDWORD tid_out)
{
    if (!fn) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    struct kthread *t = thread_new();
    if (!t) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    t->fn = fn;
    t->param = param;
    t->suspended = (flags & CREATE_SUSPENDED) != 0;

    HANDLE h = rl_handle_new(&t->w.obj);   /* the handle owns the initial reference */
    if (!h) {
        rl_object_release(&t->w.obj);
        return NULL;
    }
    rl_object_addref(&t->w.obj);           /* the running thread's reference */

    size_t size = stack > MIN_THREAD_STACK ? (stack + 0xfff) & ~(size_t)0xfff : MIN_THREAD_STACK;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, size);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t pt;
    int rc = pthread_create(&pt, &attr, thread_main, t);
    pthread_attr_destroy(&attr);
    if (rc) {
        WARN("CreateThread: pthread_create failed: %s", strerror(rc));
        rl_handle_close(h);
        rl_object_release(&t->w.obj);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    k32_wait_lock();
    while (!t->started)
        k32_wait_block(-1);
    DWORD tid = t->tid;
    k32_wait_unlock();
    if (tid_out)
        *tid_out = tid;
    TRACE("CreateThread: tid %u start %p stack %zu%s", tid, (void *)fn, size,
          t->suspended ? " suspended" : "");
    return h;
}
RL_EXPORT("kernel32.dll", "CreateThread", k32_CreateThread);

static void WINAPI k32_ExitThread(DWORD code)
{
    struct kthread *t = thread_self();
    if (!t->has_jmp) {
        /* The main thread (or a thread this code did not start). Windows
         * would keep the process alive until the last thread ends. */
        WARN("ExitThread(%u) on thread %u that CreateThread did not start: exiting the process", code, t->tid);
        rl_exit_process(code);
    }
    t->exit_code = code;
    longjmp(t->exit_jmp, 1);
}
RL_EXPORT("kernel32.dll", "ExitThread", k32_ExitThread);

static DWORD WINAPI k32_ResumeThread(HANDLE h)
{
    struct kthread *t = thread_from_handle(h);
    if (!t)
        return (DWORD)-1;
    k32_wait_lock();
    DWORD prev = t->suspended;
    if (t->suspended) {
        t->suspended = 0;
        k32_wait_wake();
    }
    k32_wait_unlock();
    rl_object_release(&t->w.obj);
    return prev;
}
RL_EXPORT("kernel32.dll", "ResumeThread", k32_ResumeThread);

/* Suspending a running thread would need signal-based stopping; the game
 * does not do it. */
static DWORD WINAPI k32_SuspendThread(HANDLE h)
{
    WARN("SuspendThread(%p) is not supported", h);
    rl_set_last_error(ERROR_NOT_SUPPORTED);
    return (DWORD)-1;
}
RL_EXPORT("kernel32.dll", "SuspendThread", k32_SuspendThread);

static BOOL WINAPI k32_TerminateThread(HANDLE h, DWORD code)
{
    WARN("TerminateThread(%p, %u) is not supported", h, code);
    rl_set_last_error(ERROR_NOT_SUPPORTED);
    return FALSE;
}
RL_EXPORT("kernel32.dll", "TerminateThread", k32_TerminateThread);

static BOOL WINAPI k32_GetExitCodeThread(HANDLE h, LPDWORD code)
{
    struct kthread *t = thread_from_handle(h);
    if (!t)
        return FALSE;
    k32_wait_lock();
    DWORD c = t->w.signaled ? t->exit_code : STILL_ACTIVE;
    k32_wait_unlock();
    rl_object_release(&t->w.obj);
    if (code)
        *code = c;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetExitCodeThread", k32_GetExitCodeThread);

static HANDLE WINAPI k32_GetCurrentThread(void)
{
    return (HANDLE)(intptr_t)-2;
}
RL_EXPORT("kernel32.dll", "GetCurrentThread", k32_GetCurrentThread);

static DWORD WINAPI k32_GetCurrentThreadId(void)
{
    return k32_current_tid();
}
RL_EXPORT("kernel32.dll", "GetCurrentThreadId", k32_GetCurrentThreadId);

static BOOL WINAPI k32_SetThreadPriority(HANDLE h, int priority)
{
    struct kthread *t = thread_from_handle(h);
    if (!t)
        return FALSE;
    t->priority = priority;   /* scheduling is left to the host */
    rl_object_release(&t->w.obj);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetThreadPriority", k32_SetThreadPriority);

static int WINAPI k32_GetThreadPriority(HANDLE h)
{
    struct kthread *t = thread_from_handle(h);
    if (!t)
        return THREAD_PRIORITY_ERROR_RETURN;
    int p = t->priority;
    rl_object_release(&t->w.obj);
    return p;
}
RL_EXPORT("kernel32.dll", "GetThreadPriority", k32_GetThreadPriority);

static DWORD_PTR WINAPI k32_SetThreadAffinityMask(HANDLE h, DWORD_PTR mask)
{
    struct kthread *t = thread_from_handle(h);
    if (!t)
        return 0;
    rl_object_release(&t->w.obj);
    if (!mask) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return k32_cpu_mask();   /* the "previous" mask: no restriction is ever applied */
}
RL_EXPORT("kernel32.dll", "SetThreadAffinityMask", k32_SetThreadAffinityMask);

static BOOL WINAPI k32_SwitchToThread(void)
{
    sched_yield();
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SwitchToThread", k32_SwitchToThread);

static void tv_to_filetime(const struct timeval *tv, FILETIME *ft)
{
    ULONGLONG v = (ULONGLONG)tv->tv_sec * 10000000ULL + (ULONGLONG)tv->tv_usec * 10;
    ft->dwLowDateTime = (DWORD)v;
    ft->dwHighDateTime = (DWORD)(v >> 32);
}

static BOOL WINAPI k32_GetThreadTimes(HANDLE h, FILETIME *creation, FILETIME *exit_time,
                                      FILETIME *kernel, FILETIME *user)
{
    struct kthread *t = thread_from_handle(h);
    if (!t)
        return FALSE;
    FILETIME zero = { 0, 0 };
    if (creation) {
        creation->dwLowDateTime = (DWORD)t->created;
        creation->dwHighDateTime = (DWORD)(t->created >> 32);
    }
    if (exit_time)
        *exit_time = zero;
    /* CPU times are only known for the calling thread. */
    struct rusage ru;
    int self = (t->tid == k32_current_tid()) && getrusage(RUSAGE_THREAD, &ru) == 0;
    if (kernel) {
        if (self) tv_to_filetime(&ru.ru_stime, kernel); else *kernel = zero;
    }
    if (user) {
        if (self) tv_to_filetime(&ru.ru_utime, user); else *user = zero;
    }
    rl_object_release(&t->w.obj);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetThreadTimes", k32_GetThreadTimes);

/* ---- Thread-local storage ----
 * Slots live in TEB->TlsSlots (game code also reads them straight through
 * fs:[0xe10+4*i]); the allocation bitmap is process wide. */

static DWORD WINAPI k32_TlsAlloc(void)
{
    thread_self();   /* make sure the caller is on the list that gets cleared */
    DWORD index = TLS_OUT_OF_INDEXES;
    pthread_mutex_lock(&tls_mx);
    for (int i = 0; i < TEB_TLS_SLOTS; i++)
        if (!(tls_used & (1ULL << i))) {
            tls_used |= 1ULL << i;
            index = (DWORD)i;
            for (struct kthread *t = live_threads; t; t = t->next)
                t->teb->TlsSlots[i] = NULL;
            break;
        }
    pthread_mutex_unlock(&tls_mx);
    if (index == TLS_OUT_OF_INDEXES)
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    else
        rl_set_last_error(ERROR_SUCCESS);
    return index;
}
RL_EXPORT("kernel32.dll", "TlsAlloc", k32_TlsAlloc);

static BOOL WINAPI k32_TlsFree(DWORD index)
{
    thread_self();
    BOOL ok = FALSE;
    pthread_mutex_lock(&tls_mx);
    if (index < TEB_TLS_SLOTS && (tls_used & (1ULL << index))) {
        tls_used &= ~(1ULL << index);
        for (struct kthread *t = live_threads; t; t = t->next)
            t->teb->TlsSlots[index] = NULL;
        ok = TRUE;
    }
    pthread_mutex_unlock(&tls_mx);
    if (!ok)
        rl_set_last_error(ERROR_INVALID_PARAMETER);
    return ok;
}
RL_EXPORT("kernel32.dll", "TlsFree", k32_TlsFree);

static LPVOID WINAPI k32_TlsGetValue(DWORD index)
{
    if (index >= TEB_TLS_SLOTS) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    TEB *teb = rl_teb();
    teb->LastErrorValue = ERROR_SUCCESS;   /* "success, value happens to be NULL" */
    return teb->TlsSlots[index];
}
RL_EXPORT("kernel32.dll", "TlsGetValue", k32_TlsGetValue);

static BOOL WINAPI k32_TlsSetValue(DWORD index, LPVOID value)
{
    if (index >= TEB_TLS_SLOTS) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    rl_teb()->TlsSlots[index] = value;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "TlsSetValue", k32_TlsSetValue);

/* ---- Last error ---- */

static DWORD WINAPI k32_GetLastError(void)
{
    return rl_get_last_error();
}
RL_EXPORT("kernel32.dll", "GetLastError", k32_GetLastError);

static void WINAPI k32_SetLastError(DWORD e)
{
    rl_set_last_error(e);
}
RL_EXPORT("kernel32.dll", "SetLastError", k32_SetLastError);
