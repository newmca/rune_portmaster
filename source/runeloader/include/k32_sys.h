/* kernel32 system package (threads, synchronisation, memory, time, process,
 * modules): declarations shared by the src/k32_sys_*.c files. Nothing here
 * is part of the loader core API. */
#pragma once

#include "rl.h"

#include <pthread.h>
#include <sys/syscall.h>
#include <unistd.h>

/* ---- Constants win32.h does not carry ---- */
#define STILL_ACTIVE              259
#define ERROR_NOT_OWNER           288
#define ERROR_TOO_MANY_POSTS      298
#define ERROR_BAD_LENGTH          24
#define ERROR_NOACCESS            998
#define ERROR_INVALID_ADDRESS     487
#define ERROR_FILENAME_EXCED_RANGE 206

#define CREATE_SUSPENDED          0x00000004
#define THREAD_PRIORITY_NORMAL    0
#define THREAD_PRIORITY_ERROR_RETURN 0x7fffffff
#define MAXIMUM_WAIT_OBJECTS      64
#define TLS_OUT_OF_INDEXES        0xFFFFFFFFu

/* ---- Waitable kernel objects ----
 * Events, mutexes, semaphores, threads and the process pseudo-object share
 * one layout and one lock/condition pair (k32_wait_lock). A single condition
 * variable keeps WaitForMultipleObjects(waitAll) atomic and simple; the game
 * has a handful of threads, so the extra wake-ups cost nothing measurable. */
enum { KW_EVENT = 1, KW_MUTEX, KW_SEMAPHORE, KW_THREAD, KW_PROCESS };

struct kwait {
    struct rl_object obj;      /* must be first; obj.type is RL_H_* */
    int kind;                  /* KW_* */
    char *name;                /* registry key (UTF-8) or NULL; immutable once set */
    struct kwait *name_next;   /* named-object registry link */
    /* state below is guarded by the global wait lock */
    int signaled;              /* event: set; thread: exited */
    int manual;                /* event: manual reset */
    unsigned pulse_gen;        /* event: PulseEvent generation (manual reset) */
    int pulse_token;           /* event: PulseEvent release for one waiter (auto reset) */
    int waiters;               /* threads currently blocked on this object */
    DWORD owner;               /* mutex: owning thread id, 0 = free */
    LONG count;                /* mutex: recursion count; semaphore: current count */
    LONG max;                  /* semaphore: maximum count */
};

void k32_wait_lock(void);
void k32_wait_unlock(void);
/* Wakes every blocked waiter; call with the lock held after a state change. */
void k32_wait_wake(void);
/* Blocks on the shared condition until woken or the absolute CLOCK_MONOTONIC
 * deadline (ns) passes; returns nonzero on timeout. deadline < 0 = forever.
 * Lock must be held. */
int k32_wait_block(int64_t deadline_ns);
int64_t k32_now_ns(void);   /* CLOCK_MONOTONIC */
/* Prepares a fresh object with one reference. */
void k32_wait_init(struct kwait *w, int type, int kind);
/* Resolves a handle (including the (HANDLE)-1 / -2 pseudo handles) to a
 * waitable object with an extra reference to release with
 * rl_object_release(&w->obj); NULL with ERROR_INVALID_HANDLE otherwise. */
struct kwait *k32_wait_from_handle(HANDLE h);

/* Provided by the thread and process files. */
struct kwait *k32_thread_current_wait(void);   /* the calling thread's object (no extra ref) */
struct kwait *k32_process_wait(void);          /* the process object (no extra ref) */

static inline DWORD k32_current_tid(void)
{
    return rl_thread_has_teb() ? rl_teb()->UniqueThread : (DWORD)syscall(SYS_gettid);
}

/* True for (HANDLE)-1 and handles to the process object; else sets ERROR_INVALID_HANDLE. */
int k32_is_self_process(HANDLE h);

/* Bit mask of the CPUs the process may use (all online CPUs, at most 32). */
DWORD_PTR k32_cpu_mask(void);

/* Heap blocks: GlobalAlloc/LocalAlloc/HeapAlloc on the process heap share one
 * allocator, so any of them can free (and size) the others' blocks. Other
 * packages normally reach these through rl_builtin_lookup. */
void *k32_local_alloc(DWORD flags, SIZE_T size);
