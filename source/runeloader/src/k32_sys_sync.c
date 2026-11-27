/* kernel32 synchronisation: waitable objects (events, mutexes, semaphores),
 * the wait functions, named-object registry, critical sections, Interlocked*
 * and CloseHandle/DuplicateHandle. */
#define _GNU_SOURCE
#include "k32_sys.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- Shared lock and condition ---- */

static pthread_mutex_t wait_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wait_cv;

/* Timed waits use absolute CLOCK_MONOTONIC deadlines, so the condition must
 * be created with that clock. */
__attribute__((constructor)) static void sync_ctor(void)
{
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(&wait_cv, &a);
    pthread_condattr_destroy(&a);
}

void k32_wait_lock(void) { pthread_mutex_lock(&wait_mx); }
void k32_wait_unlock(void) { pthread_mutex_unlock(&wait_mx); }
void k32_wait_wake(void) { pthread_cond_broadcast(&wait_cv); }

int64_t k32_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

int k32_wait_block(int64_t deadline_ns)
{
    if (deadline_ns < 0) {
        pthread_cond_wait(&wait_cv, &wait_mx);
        return 0;
    }
    struct timespec ts = { (time_t)(deadline_ns / 1000000000LL), (long)(deadline_ns % 1000000000LL) };
    return pthread_cond_timedwait(&wait_cv, &wait_mx, &ts) == ETIMEDOUT;
}

/* ---- Named-object registry ----
 * Windows object names are case sensitive and shared by all object types in
 * one namespace. Entries are weak: an object leaves the list when its last
 * reference goes. */

static pthread_mutex_t reg_mx = PTHREAD_MUTEX_INITIALIZER;
static struct kwait *registry;

static void kwait_destroy(struct rl_object *o)
{
    struct kwait *w = (struct kwait *)o;
    if (w->name) {
        pthread_mutex_lock(&reg_mx);
        for (struct kwait **p = &registry; *p; p = &(*p)->name_next)
            if (*p == w) {
                *p = w->name_next;
                break;
            }
        pthread_mutex_unlock(&reg_mx);
        free(w->name);
    }
    free(w);
}

void k32_wait_init(struct kwait *w, int type, int kind)
{
    memset(w, 0, sizeof *w);
    w->obj.type = type;
    w->obj.refcount = 1;
    w->obj.destroy = kwait_destroy;
    w->kind = kind;
}

/* Takes a reference unless the object is already dying. */
static int addref_if_live(struct rl_object *o)
{
    int rc = __atomic_load_n(&o->refcount, __ATOMIC_SEQ_CST);
    while (rc > 0)
        if (__atomic_compare_exchange_n(&o->refcount, &rc, rc + 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
            return 1;
    return 0;
}

static struct kwait *registry_find_locked(const char *name)
{
    for (struct kwait *w = registry; w; w = w->name_next)
        if (!strcmp(w->name, name))
            return w;
    return NULL;
}

/* UTF-8 registry key from an ANSI/UTF-16 name; NULL name stays NULL. On a
 * name that is too long returns -1 (ERROR_FILENAME_EXCED_RANGE set). */
static int name_from_a(LPCSTR a, char **out)
{
    *out = NULL;
    if (!a)
        return 0;
    if (strlen(a) > MAX_PATH) {
        rl_set_last_error(ERROR_FILENAME_EXCED_RANGE);
        return -1;
    }
    WCHAR w[MAX_PATH + 1];
    rl_a2w(a, -1, w, MAX_PATH + 1);
    *out = rl_w2utf8_dup(w);
    return 0;
}

static int name_from_w(LPCWSTR w, char **out)
{
    *out = NULL;
    if (!w)
        return 0;
    if (rl_wcslen(w) > MAX_PATH) {
        rl_set_last_error(ERROR_FILENAME_EXCED_RANGE);
        return -1;
    }
    *out = rl_w2utf8_dup(w);
    return 0;
}

/* Publishes `fresh` (one reference, state initialised) under `name`, or
 * returns a new handle to the object already registered there. Takes
 * ownership of `name` and `fresh`. Sets ERROR_ALREADY_EXISTS or 0. */
static HANDLE publish_object(struct kwait *fresh, char *name)
{
    struct kwait *obj = fresh;
    DWORD err = 0;
    if (name) {
        pthread_mutex_lock(&reg_mx);
        struct kwait *old = registry_find_locked(name);
        if (old && addref_if_live(&old->obj)) {
            pthread_mutex_unlock(&reg_mx);
            free(name);
            if (old->kind != fresh->kind) {
                rl_object_release(&old->obj);
                rl_object_release(&fresh->obj);
                rl_set_last_error(ERROR_INVALID_HANDLE);
                return NULL;
            }
            rl_object_release(&fresh->obj);
            obj = old;
            err = ERROR_ALREADY_EXISTS;
        } else {
            fresh->name = name;
            fresh->name_next = registry;
            registry = fresh;
            pthread_mutex_unlock(&reg_mx);
        }
    }
    HANDLE h = rl_handle_new(&obj->obj);   /* consumes our reference */
    if (!h) {
        rl_object_release(&obj->obj);
        return NULL;
    }
    rl_set_last_error(err);
    return h;
}

static HANDLE open_named(int kind, const char *name)
{
    if (!name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    pthread_mutex_lock(&reg_mx);
    struct kwait *w = registry_find_locked(name);
    int live = w && addref_if_live(&w->obj);
    pthread_mutex_unlock(&reg_mx);
    if (!live) {
        rl_set_last_error(ERROR_FILE_NOT_FOUND);
        return NULL;
    }
    if (w->kind != kind) {
        rl_object_release(&w->obj);
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return NULL;
    }
    HANDLE h = rl_handle_new(&w->obj);
    if (!h)
        rl_object_release(&w->obj);
    return h;
}

/* ---- Handle lookup ---- */

struct kwait *k32_wait_from_handle(HANDLE h)
{
    struct kwait *w;
    if (h == (HANDLE)(intptr_t)-1)
        w = k32_process_wait();
    else if (h == (HANDLE)(intptr_t)-2)
        w = k32_thread_current_wait();
    else {
        struct rl_object *o = rl_handle_get(h, RL_H_ANY);
        if (!o)
            return NULL;
        if (o->type != RL_H_EVENT && o->type != RL_H_MUTEX && o->type != RL_H_SEMAPHORE &&
            o->type != RL_H_THREAD && o->type != RL_H_PROCESS) {
            rl_object_release(o);
            rl_set_last_error(ERROR_INVALID_HANDLE);
            return NULL;
        }
        return (struct kwait *)o;
    }
    rl_object_addref(&w->obj);
    return w;
}

static struct kwait *get_kind(HANDLE h, int kind)
{
    struct kwait *w = k32_wait_from_handle(h);
    if (w && w->kind != kind) {
        rl_object_release(&w->obj);
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return NULL;
    }
    return w;
}

/* ---- Acquisition rules ---- */

static int can_take(const struct kwait *w, DWORD tid)
{
    switch (w->kind) {
    case KW_EVENT: return w->signaled || w->pulse_token;
    case KW_MUTEX: return w->owner == 0 || w->owner == tid;
    case KW_SEMAPHORE: return w->count > 0;
    case KW_THREAD: return w->signaled;
    default: return 0;   /* the process never exits while we run */
    }
}

static void take(struct kwait *w, DWORD tid)
{
    switch (w->kind) {
    case KW_EVENT:
        if (!w->manual)
            w->signaled = w->pulse_token = 0;
        break;
    case KW_MUTEX:
        w->owner = tid;
        w->count++;
        break;
    case KW_SEMAPHORE:
        w->count--;
        break;
    }
}

/* Waits for one (any) or all of the objects. Returns the WAIT_* result. */
static DWORD wait_objects(struct kwait **objs, DWORD n, BOOL all, DWORD ms)
{
    DWORD tid = k32_current_tid(), result = WAIT_TIMEOUT;
    unsigned gen[MAXIMUM_WAIT_OBJECTS];
    int64_t deadline = (ms == INFINITE) ? -1 : k32_now_ns() + (int64_t)ms * 1000000LL;
    int expired = 0;

    k32_wait_lock();
    for (DWORD i = 0; i < n; i++) {
        objs[i]->waiters++;
        gen[i] = objs[i]->pulse_gen;
    }
    for (;;) {
        if (all) {
            DWORD i;
            for (i = 0; i < n; i++)
                if (!can_take(objs[i], tid))
                    break;
            if (i == n) {
                for (i = 0; i < n; i++)
                    take(objs[i], tid);
                result = WAIT_OBJECT_0;
                break;
            }
        } else {
            DWORD i;
            for (i = 0; i < n; i++) {
                int pulsed = objs[i]->kind == KW_EVENT && objs[i]->pulse_gen != gen[i];
                if (pulsed || can_take(objs[i], tid)) {
                    take(objs[i], tid);
                    result = WAIT_OBJECT_0 + i;
                    break;
                }
            }
            if (i < n)
                break;
        }
        if (ms == 0 || expired)
            break;
        expired = k32_wait_block(deadline);
    }
    for (DWORD i = 0; i < n; i++)
        if (--objs[i]->waiters == 0)
            objs[i]->pulse_token = 0;
    k32_wait_unlock();
    return result;
}

static DWORD wait_single(HANDLE h, DWORD ms)
{
    struct kwait *w = k32_wait_from_handle(h);
    if (!w)
        return WAIT_FAILED;
    DWORD r = wait_objects(&w, 1, FALSE, ms);
    rl_object_release(&w->obj);
    return r;
}

static DWORD WINAPI k32_WaitForSingleObject(HANDLE h, DWORD ms)
{
    return wait_single(h, ms);
}
RL_EXPORT("kernel32.dll", "WaitForSingleObject", k32_WaitForSingleObject);

/* No APCs or I/O completion routines exist, so alertable waits are plain. */
static DWORD WINAPI k32_WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL alertable)
{
    return wait_single(h, ms);
}
RL_EXPORT("kernel32.dll", "WaitForSingleObjectEx", k32_WaitForSingleObjectEx);

static DWORD WINAPI k32_WaitForMultipleObjects(DWORD n, const HANDLE *handles, BOOL all, DWORD ms)
{
    if (n == 0 || n > MAXIMUM_WAIT_OBJECTS || !handles) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return WAIT_FAILED;
    }
    struct kwait *objs[MAXIMUM_WAIT_OBJECTS];
    for (DWORD i = 0; i < n; i++) {
        objs[i] = k32_wait_from_handle(handles[i]);
        if (!objs[i]) {
            while (i--)
                rl_object_release(&objs[i]->obj);
            return WAIT_FAILED;
        }
    }
    DWORD r = wait_objects(objs, n, all, ms);
    for (DWORD i = 0; i < n; i++)
        rl_object_release(&objs[i]->obj);
    return r;
}
RL_EXPORT("kernel32.dll", "WaitForMultipleObjects", k32_WaitForMultipleObjects);

static DWORD WINAPI k32_WaitForMultipleObjectsEx(DWORD n, const HANDLE *handles, BOOL all, DWORD ms, BOOL alertable)
{
    return k32_WaitForMultipleObjects(n, handles, all, ms);
}
RL_EXPORT("kernel32.dll", "WaitForMultipleObjectsEx", k32_WaitForMultipleObjectsEx);

/* ---- Events ---- */

static HANDLE create_event(BOOL manual, BOOL initial, char *name)
{
    struct kwait *w = calloc(1, sizeof *w);
    if (!w) {
        free(name);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    k32_wait_init(w, RL_H_EVENT, KW_EVENT);
    w->manual = manual != 0;
    w->signaled = initial != 0;
    return publish_object(w, name);
}

static HANDLE WINAPI k32_CreateEventA(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCSTR name)
{
    char *n;
    return name_from_a(name, &n) ? NULL : create_event(manual, initial, n);
}
RL_EXPORT("kernel32.dll", "CreateEventA", k32_CreateEventA);

static HANDLE WINAPI k32_CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCWSTR name)
{
    char *n;
    return name_from_w(name, &n) ? NULL : create_event(manual, initial, n);
}
RL_EXPORT("kernel32.dll", "CreateEventW", k32_CreateEventW);

static HANDLE WINAPI k32_OpenEventA(DWORD access, BOOL inherit, LPCSTR name)
{
    char *n;
    if (name_from_a(name, &n))
        return NULL;
    HANDLE h = open_named(KW_EVENT, n);
    free(n);
    return h;
}
RL_EXPORT("kernel32.dll", "OpenEventA", k32_OpenEventA);

static HANDLE WINAPI k32_OpenEventW(DWORD access, BOOL inherit, LPCWSTR name)
{
    char *n;
    if (name_from_w(name, &n))
        return NULL;
    HANDLE h = open_named(KW_EVENT, n);
    free(n);
    return h;
}
RL_EXPORT("kernel32.dll", "OpenEventW", k32_OpenEventW);

static BOOL WINAPI k32_SetEvent(HANDLE h)
{
    struct kwait *w = get_kind(h, KW_EVENT);
    if (!w)
        return FALSE;
    k32_wait_lock();
    w->signaled = 1;
    k32_wait_wake();
    k32_wait_unlock();
    rl_object_release(&w->obj);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetEvent", k32_SetEvent);

static BOOL WINAPI k32_ResetEvent(HANDLE h)
{
    struct kwait *w = get_kind(h, KW_EVENT);
    if (!w)
        return FALSE;
    k32_wait_lock();
    w->signaled = 0;
    k32_wait_unlock();
    rl_object_release(&w->obj);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "ResetEvent", k32_ResetEvent);

/* Releases the threads waiting right now, then leaves the event unsignalled.
 * Manual reset: every current waiter (tracked by a generation counter, since
 * the event is not observably set once the lock drops). Auto reset: one. */
static BOOL WINAPI k32_PulseEvent(HANDLE h)
{
    struct kwait *w = get_kind(h, KW_EVENT);
    if (!w)
        return FALSE;
    k32_wait_lock();
    if (w->manual)
        w->pulse_gen++;
    else if (w->waiters > 0)
        w->pulse_token = 1;
    w->signaled = 0;
    k32_wait_wake();
    k32_wait_unlock();
    rl_object_release(&w->obj);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "PulseEvent", k32_PulseEvent);

/* ---- Mutexes ---- */

static HANDLE create_mutex(BOOL owned, char *name)
{
    struct kwait *w = calloc(1, sizeof *w);
    if (!w) {
        free(name);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    k32_wait_init(w, RL_H_MUTEX, KW_MUTEX);
    if (owned) {
        w->owner = k32_current_tid();
        w->count = 1;
    }
    return publish_object(w, name);
}

static HANDLE WINAPI k32_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCSTR name)
{
    char *n;
    return name_from_a(name, &n) ? NULL : create_mutex(owned, n);
}
RL_EXPORT("kernel32.dll", "CreateMutexA", k32_CreateMutexA);

static HANDLE WINAPI k32_CreateMutexW(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCWSTR name)
{
    char *n;
    return name_from_w(name, &n) ? NULL : create_mutex(owned, n);
}
RL_EXPORT("kernel32.dll", "CreateMutexW", k32_CreateMutexW);

static HANDLE WINAPI k32_OpenMutexA(DWORD access, BOOL inherit, LPCSTR name)
{
    char *n;
    if (name_from_a(name, &n))
        return NULL;
    HANDLE h = open_named(KW_MUTEX, n);
    free(n);
    return h;
}
RL_EXPORT("kernel32.dll", "OpenMutexA", k32_OpenMutexA);

static HANDLE WINAPI k32_OpenMutexW(DWORD access, BOOL inherit, LPCWSTR name)
{
    char *n;
    if (name_from_w(name, &n))
        return NULL;
    HANDLE h = open_named(KW_MUTEX, n);
    free(n);
    return h;
}
RL_EXPORT("kernel32.dll", "OpenMutexW", k32_OpenMutexW);

static BOOL WINAPI k32_ReleaseMutex(HANDLE h)
{
    struct kwait *w = get_kind(h, KW_MUTEX);
    if (!w)
        return FALSE;
    DWORD tid = k32_current_tid();
    BOOL ok = TRUE;
    k32_wait_lock();
    if (w->owner != tid || w->count <= 0) {
        ok = FALSE;
    } else if (--w->count == 0) {
        w->owner = 0;
        k32_wait_wake();
    }
    k32_wait_unlock();
    rl_object_release(&w->obj);
    if (!ok)
        rl_set_last_error(ERROR_NOT_OWNER);
    return ok;
}
RL_EXPORT("kernel32.dll", "ReleaseMutex", k32_ReleaseMutex);

/* ---- Semaphores ---- */

static HANDLE create_semaphore(LONG initial, LONG max, char *name)
{
    if (max <= 0 || initial < 0 || initial > max) {
        free(name);
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    struct kwait *w = calloc(1, sizeof *w);
    if (!w) {
        free(name);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    k32_wait_init(w, RL_H_SEMAPHORE, KW_SEMAPHORE);
    w->count = initial;
    w->max = max;
    return publish_object(w, name);
}

static HANDLE WINAPI k32_CreateSemaphoreA(LPSECURITY_ATTRIBUTES sa, LONG initial, LONG max, LPCSTR name)
{
    char *n;
    return name_from_a(name, &n) ? NULL : create_semaphore(initial, max, n);
}
RL_EXPORT("kernel32.dll", "CreateSemaphoreA", k32_CreateSemaphoreA);

static HANDLE WINAPI k32_CreateSemaphoreW(LPSECURITY_ATTRIBUTES sa, LONG initial, LONG max, LPCWSTR name)
{
    char *n;
    return name_from_w(name, &n) ? NULL : create_semaphore(initial, max, n);
}
RL_EXPORT("kernel32.dll", "CreateSemaphoreW", k32_CreateSemaphoreW);

static BOOL WINAPI k32_ReleaseSemaphore(HANDLE h, LONG release, LONG *previous)
{
    struct kwait *w = get_kind(h, KW_SEMAPHORE);
    if (!w)
        return FALSE;
    DWORD err = 0;
    k32_wait_lock();
    if (release <= 0) {
        err = ERROR_INVALID_PARAMETER;
    } else if (w->count > w->max - release) {
        err = ERROR_TOO_MANY_POSTS;
    } else {
        if (previous)
            *previous = w->count;
        w->count += release;
        k32_wait_wake();
    }
    k32_wait_unlock();
    rl_object_release(&w->obj);
    if (err)
        rl_set_last_error(err);
    return !err;
}
RL_EXPORT("kernel32.dll", "ReleaseSemaphore", k32_ReleaseSemaphore);

/* ---- Handles ---- */

static BOOL WINAPI k32_CloseHandle(HANDLE h)
{
    /* Closing a pseudo handle succeeds and does nothing. */
    if (h == (HANDLE)(intptr_t)-1 || h == (HANDLE)(intptr_t)-2)
        return TRUE;
    return rl_handle_close(h) ? TRUE : FALSE;
}
RL_EXPORT("kernel32.dll", "CloseHandle", k32_CloseHandle);

#define DUPLICATE_CLOSE_SOURCE 1

/* Only same-process duplication exists; the pseudo handles become real
 * handles to the thread/process object. */
static BOOL WINAPI k32_DuplicateHandle(HANDLE src_proc, HANDLE src, HANDLE dst_proc, HANDLE *dst,
                                       DWORD access, BOOL inherit, DWORD options)
{
    if (!k32_is_self_process(src_proc) || (dst && !k32_is_self_process(dst_proc))) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    HANDLE n = NULL;
    if (src == (HANDLE)(intptr_t)-1 || src == (HANDLE)(intptr_t)-2) {
        struct kwait *w = k32_wait_from_handle(src);   /* takes the reference the handle keeps */
        if (!w)
            return FALSE;
        n = rl_handle_new(&w->obj);
        if (!n)
            rl_object_release(&w->obj);
    } else {
        n = rl_handle_dup(src);
    }
    if (!n)
        return FALSE;
    if (dst)
        *dst = n;
    else
        rl_handle_close(n);
    if (options & DUPLICATE_CLOSE_SOURCE)
        k32_CloseHandle(src);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "DuplicateHandle", k32_DuplicateHandle);

/* ---- Critical sections ----
 * The structure is embedded in the game's own objects, so it stays 24 bytes.
 * DebugInfo holds a lazily created recursive pthread mutex; RecursionCount
 * and OwningThread are kept because some code reads them directly. */

static pthread_mutex_t *cs_new_mutex(void)
{
    pthread_mutexattr_t a;
    pthread_mutex_t *m = malloc(sizeof *m);
    if (!m)
        return NULL;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
    return m;
}

static pthread_mutex_t *cs_mutex(CRITICAL_SECTION *cs, int create)
{
    pthread_mutex_t *m = __atomic_load_n((pthread_mutex_t **)&cs->DebugInfo, __ATOMIC_ACQUIRE);
    if (m || !create)
        return m;
    m = cs_new_mutex();
    if (!m)
        rl_fatal("out of memory creating a critical section");
    pthread_mutex_t *expected = NULL;
    if (!__atomic_compare_exchange_n((pthread_mutex_t **)&cs->DebugInfo, &expected, m, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        pthread_mutex_destroy(m);   /* another thread initialised it first */
        free(m);
        m = expected;
    }
    return m;
}

static void cs_acquired(CRITICAL_SECTION *cs)
{
    if (cs->RecursionCount++ == 0)
        cs->OwningThread = (HANDLE)(uintptr_t)k32_current_tid();
    cs->LockCount = cs->RecursionCount - 1;   /* Windows: -1 free, 0 held */
}

static void WINAPI k32_InitializeCriticalSection(CRITICAL_SECTION *cs)
{
    /* The memory is usually uninitialised heap, so DebugInfo is overwritten
     * unconditionally. */
    cs->DebugInfo = cs_new_mutex();
    if (!cs->DebugInfo)
        rl_fatal("out of memory creating a critical section");
    cs->LockCount = -1;
    cs->RecursionCount = 0;
    cs->OwningThread = NULL;
    cs->LockSemaphore = NULL;
    cs->SpinCount = 0;
}
RL_EXPORT("kernel32.dll", "InitializeCriticalSection", k32_InitializeCriticalSection);

static BOOL WINAPI k32_InitializeCriticalSectionAndSpinCount(CRITICAL_SECTION *cs, DWORD spin)
{
    k32_InitializeCriticalSection(cs);
    cs->SpinCount = spin & 0x00ffffffu;   /* meaningless here, but readable back */
    return TRUE;
}
RL_EXPORT("kernel32.dll", "InitializeCriticalSectionAndSpinCount", k32_InitializeCriticalSectionAndSpinCount);

static void WINAPI k32_EnterCriticalSection(CRITICAL_SECTION *cs)
{
    pthread_mutex_lock(cs_mutex(cs, 1));
    cs_acquired(cs);
}
RL_EXPORT("kernel32.dll", "EnterCriticalSection", k32_EnterCriticalSection);

static BOOL WINAPI k32_TryEnterCriticalSection(CRITICAL_SECTION *cs)
{
    if (pthread_mutex_trylock(cs_mutex(cs, 1)))
        return FALSE;
    cs_acquired(cs);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "TryEnterCriticalSection", k32_TryEnterCriticalSection);

static void WINAPI k32_LeaveCriticalSection(CRITICAL_SECTION *cs)
{
    pthread_mutex_t *m = cs_mutex(cs, 0);
    /* Leaving a section the thread does not own corrupts it on Windows;
     * here it is only reported. */
    if (!m || cs->RecursionCount <= 0 ||
        cs->OwningThread != (HANDLE)(uintptr_t)k32_current_tid()) {
        WARN("LeaveCriticalSection(%p): not owned by thread %u", (void *)cs, k32_current_tid());
        return;
    }
    if (--cs->RecursionCount == 0)
        cs->OwningThread = NULL;
    cs->LockCount = cs->RecursionCount - 1;
    pthread_mutex_unlock(m);
}
RL_EXPORT("kernel32.dll", "LeaveCriticalSection", k32_LeaveCriticalSection);

static void WINAPI k32_DeleteCriticalSection(CRITICAL_SECTION *cs)
{
    pthread_mutex_t *m = __atomic_exchange_n((pthread_mutex_t **)&cs->DebugInfo, NULL, __ATOMIC_ACQ_REL);
    if (m) {
        pthread_mutex_destroy(m);
        free(m);
    }
    cs->LockCount = -1;
    cs->RecursionCount = 0;
    cs->OwningThread = NULL;
}
RL_EXPORT("kernel32.dll", "DeleteCriticalSection", k32_DeleteCriticalSection);

/* ---- Interlocked ---- */

static LONG WINAPI k32_InterlockedIncrement(LONG volatile *p)
{
    return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST);
}
RL_EXPORT("kernel32.dll", "InterlockedIncrement", k32_InterlockedIncrement);

static LONG WINAPI k32_InterlockedDecrement(LONG volatile *p)
{
    return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST);
}
RL_EXPORT("kernel32.dll", "InterlockedDecrement", k32_InterlockedDecrement);

static LONG WINAPI k32_InterlockedExchange(LONG volatile *p, LONG v)
{
    return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST);
}
RL_EXPORT("kernel32.dll", "InterlockedExchange", k32_InterlockedExchange);

static LONG WINAPI k32_InterlockedExchangeAdd(LONG volatile *p, LONG v)
{
    return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST);
}
RL_EXPORT("kernel32.dll", "InterlockedExchangeAdd", k32_InterlockedExchangeAdd);

static LONG WINAPI k32_InterlockedCompareExchange(LONG volatile *p, LONG exchange, LONG comparand)
{
    __atomic_compare_exchange_n(p, &comparand, exchange, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return comparand;   /* the value found, whether or not it was swapped */
}
RL_EXPORT("kernel32.dll", "InterlockedCompareExchange", k32_InterlockedCompareExchange);
