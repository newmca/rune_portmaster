/* Unit tests for the k32sys package (kernel32 threads, synchronisation,
 * memory, time, process and module functions), run against the real
 * implementations through rl_builtin_lookup. */
#define _GNU_SOURCE
#include "k32_sys.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* main.c is not linked into unit tests; k32_info.c reads these. */
LPWSTR rl_cmdline_w;
LPSTR rl_cmdline_a;
int rl_argc;
char **rl_argv_host;

typedef DWORD (WINAPI *THREAD_FN)(LPVOID);
typedef struct { LPVOID BaseAddress, AllocationBase; DWORD AllocationProtect; SIZE_T RegionSize; DWORD State, Protect, Type; } MBI;
typedef struct {
    DWORD dwLength, dwMemoryLoad;
    ULONGLONG ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile;
    ULONGLONG ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
} MSEX;

#define APIS(X) \
    X(HANDLE, CreateThread, (LPSECURITY_ATTRIBUTES, SIZE_T, THREAD_FN, LPVOID, DWORD, LPDWORD)) \
    X(void, ExitThread, (DWORD)) \
    X(DWORD, ResumeThread, (HANDLE)) \
    X(DWORD, SuspendThread, (HANDLE)) \
    X(BOOL, TerminateThread, (HANDLE, DWORD)) \
    X(BOOL, GetExitCodeThread, (HANDLE, LPDWORD)) \
    X(HANDLE, GetCurrentThread, (void)) \
    X(DWORD, GetCurrentThreadId, (void)) \
    X(BOOL, SetThreadPriority, (HANDLE, int)) \
    X(int, GetThreadPriority, (HANDLE)) \
    X(DWORD_PTR, SetThreadAffinityMask, (HANDLE, DWORD_PTR)) \
    X(BOOL, SwitchToThread, (void)) \
    X(BOOL, GetThreadTimes, (HANDLE, FILETIME *, FILETIME *, FILETIME *, FILETIME *)) \
    X(DWORD, TlsAlloc, (void)) \
    X(BOOL, TlsFree, (DWORD)) \
    X(LPVOID, TlsGetValue, (DWORD)) \
    X(BOOL, TlsSetValue, (DWORD, LPVOID)) \
    X(DWORD, GetLastError, (void)) \
    X(void, SetLastError, (DWORD)) \
    X(BOOL, CloseHandle, (HANDLE)) \
    X(BOOL, DuplicateHandle, (HANDLE, HANDLE, HANDLE, HANDLE *, DWORD, BOOL, DWORD)) \
    X(DWORD, WaitForSingleObject, (HANDLE, DWORD)) \
    X(DWORD, WaitForSingleObjectEx, (HANDLE, DWORD, BOOL)) \
    X(DWORD, WaitForMultipleObjects, (DWORD, const HANDLE *, BOOL, DWORD)) \
    X(HANDLE, CreateEventA, (LPSECURITY_ATTRIBUTES, BOOL, BOOL, LPCSTR)) \
    X(HANDLE, CreateEventW, (LPSECURITY_ATTRIBUTES, BOOL, BOOL, LPCWSTR)) \
    X(HANDLE, OpenEventA, (DWORD, BOOL, LPCSTR)) \
    X(BOOL, SetEvent, (HANDLE)) \
    X(BOOL, ResetEvent, (HANDLE)) \
    X(BOOL, PulseEvent, (HANDLE)) \
    X(HANDLE, CreateMutexA, (LPSECURITY_ATTRIBUTES, BOOL, LPCSTR)) \
    X(HANDLE, CreateMutexW, (LPSECURITY_ATTRIBUTES, BOOL, LPCWSTR)) \
    X(HANDLE, OpenMutexA, (DWORD, BOOL, LPCSTR)) \
    X(BOOL, ReleaseMutex, (HANDLE)) \
    X(HANDLE, CreateSemaphoreA, (LPSECURITY_ATTRIBUTES, LONG, LONG, LPCSTR)) \
    X(BOOL, ReleaseSemaphore, (HANDLE, LONG, LONG *)) \
    X(void, InitializeCriticalSection, (CRITICAL_SECTION *)) \
    X(BOOL, InitializeCriticalSectionAndSpinCount, (CRITICAL_SECTION *, DWORD)) \
    X(void, EnterCriticalSection, (CRITICAL_SECTION *)) \
    X(BOOL, TryEnterCriticalSection, (CRITICAL_SECTION *)) \
    X(void, LeaveCriticalSection, (CRITICAL_SECTION *)) \
    X(void, DeleteCriticalSection, (CRITICAL_SECTION *)) \
    X(LONG, InterlockedIncrement, (LONG volatile *)) \
    X(LONG, InterlockedDecrement, (LONG volatile *)) \
    X(LONG, InterlockedExchange, (LONG volatile *, LONG)) \
    X(LONG, InterlockedExchangeAdd, (LONG volatile *, LONG)) \
    X(LONG, InterlockedCompareExchange, (LONG volatile *, LONG, LONG)) \
    X(HANDLE, GetProcessHeap, (void)) \
    X(HANDLE, HeapCreate, (DWORD, SIZE_T, SIZE_T)) \
    X(BOOL, HeapDestroy, (HANDLE)) \
    X(LPVOID, HeapAlloc, (HANDLE, DWORD, SIZE_T)) \
    X(LPVOID, HeapReAlloc, (HANDLE, DWORD, LPVOID, SIZE_T)) \
    X(BOOL, HeapFree, (HANDLE, DWORD, LPVOID)) \
    X(SIZE_T, HeapSize, (HANDLE, DWORD, LPCVOID)) \
    X(HANDLE, LocalAlloc, (UINT, SIZE_T)) \
    X(HANDLE, LocalReAlloc, (HANDLE, SIZE_T, UINT)) \
    X(HANDLE, LocalFree, (HANDLE)) \
    X(HANDLE, GlobalAlloc, (UINT, SIZE_T)) \
    X(HANDLE, GlobalReAlloc, (HANDLE, SIZE_T, UINT)) \
    X(HANDLE, GlobalFree, (HANDLE)) \
    X(LPVOID, GlobalLock, (HANDLE)) \
    X(BOOL, GlobalUnlock, (HANDLE)) \
    X(SIZE_T, GlobalSize, (HANDLE)) \
    X(BOOL, GlobalMemoryStatusEx, (MSEX *)) \
    X(LPVOID, VirtualAlloc, (LPVOID, SIZE_T, DWORD, DWORD)) \
    X(BOOL, VirtualFree, (LPVOID, SIZE_T, DWORD)) \
    X(BOOL, VirtualProtect, (LPVOID, SIZE_T, DWORD, DWORD *)) \
    X(SIZE_T, VirtualQuery, (LPCVOID, MBI *, SIZE_T)) \
    X(BOOL, IsBadReadPtr, (LPCVOID, UINT)) \
    X(BOOL, IsBadWritePtr, (LPVOID, UINT)) \
    X(DWORD, GetTickCount, (void)) \
    X(ULONGLONG, GetTickCount64, (void)) \
    X(BOOL, QueryPerformanceFrequency, (LARGE_INTEGER *)) \
    X(BOOL, QueryPerformanceCounter, (LARGE_INTEGER *)) \
    X(void, GetSystemTimeAsFileTime, (FILETIME *)) \
    X(void, GetSystemTime, (SYSTEMTIME *)) \
    X(void, GetLocalTime, (SYSTEMTIME *)) \
    X(BOOL, FileTimeToSystemTime, (const FILETIME *, SYSTEMTIME *)) \
    X(BOOL, SystemTimeToFileTime, (const SYSTEMTIME *, FILETIME *)) \
    X(BOOL, FileTimeToLocalFileTime, (const FILETIME *, FILETIME *)) \
    X(BOOL, LocalFileTimeToFileTime, (const FILETIME *, FILETIME *)) \
    X(DWORD, GetTimeZoneInformation, (TIME_ZONE_INFORMATION *)) \
    X(void, Sleep, (DWORD)) \
    X(DWORD, SleepEx, (DWORD, BOOL)) \
    X(HANDLE, GetCurrentProcess, (void)) \
    X(DWORD, GetCurrentProcessId, (void)) \
    X(void, ExitProcess, (UINT)) \
    X(BOOL, TerminateProcess, (HANDLE, UINT)) \
    X(HANDLE, OpenProcess, (DWORD, BOOL, DWORD)) \
    X(BOOL, GetExitCodeProcess, (HANDLE, LPDWORD)) \
    X(BOOL, CreateProcessA, (LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION)) \
    X(BOOL, CreateProcessW, (LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION)) \
    X(BOOL, GetProcessWorkingSetSize, (HANDLE, SIZE_T *, SIZE_T *)) \
    X(BOOL, GetProcessAffinityMask, (HANDLE, DWORD_PTR *, DWORD_PTR *)) \
    X(DWORD, GetPriorityClass, (HANDLE)) \
    X(BOOL, SetPriorityClass, (HANDLE, DWORD)) \
    X(DWORD, GetCurrentProcessorNumber, (void)) \
    X(BOOL, FlushInstructionCache, (HANDLE, LPCVOID, SIZE_T)) \
    X(UINT, SetErrorMode, (UINT)) \
    X(BOOL, IsProcessorFeaturePresent, (DWORD)) \
    X(BOOL, GetProcessTimes, (HANDLE, FILETIME *, FILETIME *, FILETIME *, FILETIME *)) \
    X(HMODULE, LoadLibraryA, (LPCSTR)) \
    X(HMODULE, LoadLibraryW, (LPCWSTR)) \
    X(HMODULE, LoadLibraryExA, (LPCSTR, HANDLE, DWORD)) \
    X(BOOL, FreeLibrary, (HMODULE)) \
    X(LPVOID, GetProcAddress, (HMODULE, LPCSTR)) \
    X(HMODULE, GetModuleHandleA, (LPCSTR)) \
    X(HMODULE, GetModuleHandleW, (LPCWSTR)) \
    X(BOOL, GetModuleHandleExA, (DWORD, LPCSTR, HMODULE *)) \
    X(DWORD, GetModuleFileNameA, (HMODULE, LPSTR, DWORD)) \
    X(DWORD, GetModuleFileNameW, (HMODULE, LPWSTR, DWORD)) \
    X(BOOL, DisableThreadLibraryCalls, (HMODULE))

#define DECL(ret, name, args) static ret (WINAPI *name) args;
APIS(DECL)

static void *lookup(const char *name)
{
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", name, 0);
    if (!e) {
        printf("MISSING kernel32!%s\n", name);
        exit(2);
    }
    return e->addr;
}
#define LOAD(ret, name, args) name = lookup(#name);

/* ---- test harness ---- */

static int checks, fails;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); \
    checks++; if (a_ != b_) { fails++; printf("FAIL %s:%d: %s == %s (got 0x%llx, want 0x%llx)\n", __FILE__, __LINE__, #a, #b, a_, b_); } } while (0)

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void section(const char *s) { printf("-- %s\n", s); }

/* ---- threads ---- */

static DWORD WINAPI thread_ret42(LPVOID p)
{
    *(DWORD *)p = GetCurrentThreadId();
    return 42;
}

static DWORD WINAPI thread_wait_event(LPVOID p)
{
    WaitForSingleObject((HANDLE)p, INFINITE);
    return 7;
}

static volatile LONG started_flag;
static DWORD WINAPI thread_set_flag(LPVOID p)
{
    started_flag = 1;
    return 99;
}

static void exit_deep(void)
{
    ExitThread(55);
}
static volatile LONG after_exit_ran;
static DWORD WINAPI thread_exit_nested(LPVOID p)
{
    SetLastError(1234);
    exit_deep();
    after_exit_ran = 1;
    return 1;
}

static DWORD WINAPI thread_last_error(LPVOID p)
{
    DWORD *out = p;
    out[0] = GetLastError();      /* fresh thread: 0 */
    SetLastError(777);
    out[1] = GetLastError();
    return 0;
}

static void test_threads(void)
{
    section("threads");
    DWORD tid = 0, inside = 0;
    HANDLE t = CreateThread(NULL, 0, thread_ret42, &inside, 0, &tid);
    CHECK(t != NULL);
    CHECK_EQ(WaitForSingleObject(t, 5000), WAIT_OBJECT_0);
    DWORD code = 0;
    CHECK(GetExitCodeThread(t, &code));
    CHECK_EQ(code, 42);
    CHECK(tid != 0 && tid != GetCurrentThreadId());
    CHECK_EQ(inside, tid);
    CHECK_EQ(WaitForSingleObject(t, 0), WAIT_OBJECT_0);   /* stays signalled */
    CHECK(CloseHandle(t));
    CHECK(!CloseHandle(t));
    CHECK_EQ(GetLastError(), ERROR_INVALID_HANDLE);

    /* STILL_ACTIVE until it ends */
    HANDLE ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    t = CreateThread(NULL, 4 * 1024 * 1024, thread_wait_event, ev, 0, NULL);
    CHECK(t != NULL);
    CHECK(GetExitCodeThread(t, &code) && code == 259);
    CHECK_EQ(WaitForSingleObject(t, 30), WAIT_TIMEOUT);
    SetEvent(ev);
    CHECK_EQ(WaitForSingleObject(t, 5000), WAIT_OBJECT_0);
    CHECK(GetExitCodeThread(t, &code) && code == 7);
    CloseHandle(t);
    CloseHandle(ev);

    /* CREATE_SUSPENDED + ResumeThread */
    started_flag = 0;
    t = CreateThread(NULL, 0, thread_set_flag, NULL, 4, &tid);
    CHECK(t != NULL && tid != 0);
    Sleep(60);
    CHECK_EQ(started_flag, 0);
    CHECK(GetExitCodeThread(t, &code) && code == 259);
    CHECK_EQ(ResumeThread(t), 1);
    CHECK_EQ(WaitForSingleObject(t, 5000), WAIT_OBJECT_0);
    CHECK_EQ(started_flag, 1);
    CHECK(GetExitCodeThread(t, &code) && code == 99);
    CHECK_EQ(ResumeThread(t), 0);
    CHECK_EQ(SuspendThread(t), (DWORD)-1);
    CHECK(!TerminateThread(t, 1));
    CloseHandle(t);

    /* ExitThread from a nested frame */
    after_exit_ran = 0;
    t = CreateThread(NULL, 0, thread_exit_nested, NULL, 0, NULL);
    CHECK_EQ(WaitForSingleObject(t, 5000), WAIT_OBJECT_0);
    CHECK(GetExitCodeThread(t, &code) && code == 55);
    CHECK_EQ(after_exit_ran, 0);
    CloseHandle(t);

    /* last error is per thread */
    DWORD le[2] = { 1, 1 };
    SetLastError(5);
    t = CreateThread(NULL, 0, thread_last_error, le, 0, NULL);
    WaitForSingleObject(t, 5000);
    CHECK_EQ(le[0], 0);
    CHECK_EQ(le[1], 777);
    CHECK_EQ(GetLastError(), 5);
    CloseHandle(t);

    /* pseudo handles */
    CHECK_EQ((uintptr_t)GetCurrentThread(), (uintptr_t)-2);
    CHECK_EQ((uintptr_t)GetCurrentProcess(), (uintptr_t)-1);
    CHECK_EQ(GetCurrentProcessId(), getpid());
    CHECK_EQ(GetCurrentThreadId(), rl_teb()->UniqueThread);
    CHECK_EQ(GetCurrentThreadId(), (DWORD)syscall(SYS_gettid));
    CHECK(SetThreadPriority(GetCurrentThread(), 2));
    CHECK_EQ(GetThreadPriority(GetCurrentThread()), 2);
    CHECK(SetThreadPriority(GetCurrentThread(), 0));
    CHECK(CloseHandle(GetCurrentThread()));
    CHECK(CloseHandle(GetCurrentProcess()));
    HANDLE dup = NULL;
    CHECK(DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &dup, 0, FALSE, 2));
    CHECK(dup != NULL && dup != GetCurrentThread());
    CHECK(GetExitCodeThread(dup, &code) && code == 259);
    CHECK_EQ(WaitForSingleObject(dup, 20), WAIT_TIMEOUT);   /* waiting on yourself */
    FILETIME c, e, k, u;
    CHECK(GetThreadTimes(dup, &c, &e, &k, &u));
    CHECK(c.dwHighDateTime != 0);
    CHECK(CloseHandle(dup));
    CHECK(SwitchToThread());
    CHECK(SetThreadAffinityMask(GetCurrentThread(), 1) != 0);
}

/* ---- critical sections ---- */

static CRITICAL_SECTION g_cs;
static long g_counter;
#define CS_ITERS 50000

static DWORD WINAPI thread_cs_worker(LPVOID p)
{
    for (int i = 0; i < CS_ITERS; i++) {
        EnterCriticalSection(&g_cs);
        EnterCriticalSection(&g_cs);   /* recursive */
        long v = g_counter;
        if ((i & 255) == 0)
            SwitchToThread();          /* invite a race if the lock is broken */
        g_counter = v + 1;
        LeaveCriticalSection(&g_cs);
        LeaveCriticalSection(&g_cs);
    }
    return 0;
}

static DWORD WINAPI thread_try_cs(LPVOID p)
{
    return TryEnterCriticalSection((CRITICAL_SECTION *)p) ? 1 : 0;
}

static void test_critical_sections(void)
{
    section("critical sections");
    CHECK_EQ(sizeof(CRITICAL_SECTION), 24);
    InitializeCriticalSection(&g_cs);
    CHECK_EQ(g_cs.LockCount, -1);
    CHECK_EQ(g_cs.RecursionCount, 0);
    EnterCriticalSection(&g_cs);
    EnterCriticalSection(&g_cs);
    EnterCriticalSection(&g_cs);
    CHECK_EQ(g_cs.RecursionCount, 3);
    CHECK_EQ((uintptr_t)g_cs.OwningThread, GetCurrentThreadId());
    CHECK_EQ(g_cs.LockCount, 2);
    HANDLE t = CreateThread(NULL, 0, thread_try_cs, &g_cs, 0, NULL);
    WaitForSingleObject(t, 5000);
    DWORD code = 9;
    GetExitCodeThread(t, &code);
    CHECK_EQ(code, 0);          /* held by us: try fails */
    CloseHandle(t);
    LeaveCriticalSection(&g_cs);
    LeaveCriticalSection(&g_cs);
    CHECK_EQ(g_cs.RecursionCount, 1);
    LeaveCriticalSection(&g_cs);
    CHECK_EQ(g_cs.RecursionCount, 0);
    CHECK(g_cs.OwningThread == NULL);
    t = CreateThread(NULL, 0, thread_try_cs, &g_cs, 0, NULL);
    WaitForSingleObject(t, 5000);
    GetExitCodeThread(t, &code);
    CHECK_EQ(code, 1);          /* free: try succeeds (the thread exits holding it; fine, it never leaves) */
    CloseHandle(t);
    /* The helper thread entered without leaving. Re-initialise for the contention test. */
    DeleteCriticalSection(&g_cs);
    CHECK(g_cs.DebugInfo == NULL);

    InitializeCriticalSectionAndSpinCount(&g_cs, 4000);
    g_counter = 0;
    HANDLE th[4];
    for (int i = 0; i < 4; i++)
        th[i] = CreateThread(NULL, 0, thread_cs_worker, NULL, 0, NULL);
    for (int i = 0; i < 4; i++) {
        CHECK_EQ(WaitForSingleObject(th[i], 60000), WAIT_OBJECT_0);
        CloseHandle(th[i]);
    }
    CHECK_EQ(g_counter, 4 * CS_ITERS);
    DeleteCriticalSection(&g_cs);

    /* A zero-filled structure (never initialised, or zeroed after init) is lazily set up. */
    CRITICAL_SECTION z;
    memset(&z, 0, sizeof z);
    EnterCriticalSection(&z);
    CHECK(z.DebugInfo != NULL);
    CHECK_EQ(z.RecursionCount, 1);
    LeaveCriticalSection(&z);
    CHECK(TryEnterCriticalSection(&z));
    LeaveCriticalSection(&z);
    DeleteCriticalSection(&z);
}

/* ---- events, mutexes, semaphores, waits ---- */

static DWORD WINAPI thread_wait_auto(LPVOID p)
{
    return WaitForSingleObject((HANDLE)p, 2000) == WAIT_OBJECT_0 ? 1 : 0;
}

static DWORD WINAPI thread_mutex_hold(LPVOID p)
{
    HANDLE *h = p;
    WaitForSingleObject(h[0], INFINITE);   /* acquire */
    SetEvent(h[1]);                        /* tell main */
    Sleep(80);
    ReleaseMutex(h[0]);
    return 0;
}

static DWORD WINAPI thread_wait_any(LPVOID p)
{
    return WaitForMultipleObjects(2, (HANDLE *)p, FALSE, 3000);
}

static void test_waits(void)
{
    section("events");
    HANDLE ev = CreateEventA(NULL, FALSE, FALSE, NULL);   /* auto reset */
    CHECK(ev != NULL);
    CHECK_EQ(WaitForSingleObject(ev, 0), WAIT_TIMEOUT);
    CHECK(SetEvent(ev));
    CHECK_EQ(WaitForSingleObject(ev, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(ev, 0), WAIT_TIMEOUT);   /* consumed */
    double t0 = now_ms();
    CHECK_EQ(WaitForSingleObject(ev, 60), WAIT_TIMEOUT);
    double dt = now_ms() - t0;
    CHECK(dt >= 55 && dt < 400);
    CHECK_EQ(WaitForSingleObjectEx(ev, 0, TRUE), WAIT_TIMEOUT);
    CloseHandle(ev);

    ev = CreateEventA(NULL, TRUE, TRUE, NULL);            /* manual reset, signalled */
    CHECK_EQ(WaitForSingleObject(ev, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(ev, 0), WAIT_OBJECT_0);  /* stays set */
    CHECK(ResetEvent(ev));
    CHECK_EQ(WaitForSingleObject(ev, 0), WAIT_TIMEOUT);
    CloseHandle(ev);

    static const WCHAR wname[] = { 'W', 'e', 'v', 0 };
    ev = CreateEventW(NULL, TRUE, FALSE, wname);
    CHECK(ev != NULL);
    HANDLE ev2 = OpenEventA(0, FALSE, "Wev");
    CHECK(ev2 != NULL && ev2 != ev);
    SetEvent(ev);
    CHECK_EQ(WaitForSingleObject(ev2, 0), WAIT_OBJECT_0);   /* same object */
    CloseHandle(ev);
    CloseHandle(ev2);
    CHECK(OpenEventA(0, FALSE, "Wev") == NULL);
    CHECK_EQ(GetLastError(), ERROR_FILE_NOT_FOUND);

    /* auto-reset: of two waiters only one wakes per SetEvent */
    ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    HANDLE w1 = CreateThread(NULL, 0, thread_wait_auto, ev, 0, NULL);
    HANDLE w2 = CreateThread(NULL, 0, thread_wait_auto, ev, 0, NULL);
    Sleep(50);
    SetEvent(ev);
    Sleep(100);
    DWORD c1, c2;
    GetExitCodeThread(w1, &c1);
    GetExitCodeThread(w2, &c2);
    CHECK((c1 == 259) + (c2 == 259) == 1);   /* exactly one still waiting */
    SetEvent(ev);
    WaitForSingleObject(w1, 5000);
    WaitForSingleObject(w2, 5000);
    GetExitCodeThread(w1, &c1);
    GetExitCodeThread(w2, &c2);
    CHECK_EQ(c1 + c2, 2);
    CloseHandle(w1);
    CloseHandle(w2);
    CloseHandle(ev);

    /* PulseEvent releases the current waiters of a manual-reset event */
    ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    w1 = CreateThread(NULL, 0, thread_wait_auto, ev, 0, NULL);
    Sleep(50);
    CHECK(PulseEvent(ev));
    CHECK_EQ(WaitForSingleObject(w1, 3000), WAIT_OBJECT_0);
    GetExitCodeThread(w1, &c1);
    CHECK_EQ(c1, 1);
    CHECK_EQ(WaitForSingleObject(ev, 0), WAIT_TIMEOUT);   /* not left set */
    CloseHandle(w1);
    CloseHandle(ev);

    section("mutexes");
    SetLastError(55);
    HANDLE m1 = CreateMutexA(NULL, FALSE, "RuneSingleInstance");
    CHECK(m1 != NULL);
    CHECK_EQ(GetLastError(), 0);                        /* first creation: no error */
    HANDLE m2 = CreateMutexA(NULL, FALSE, "RuneSingleInstance");
    CHECK(m2 != NULL && m2 != m1);
    CHECK_EQ(GetLastError(), ERROR_ALREADY_EXISTS);
    static const WCHAR wm[] = { 'R', 'u', 'n', 'e', 'S', 'i', 'n', 'g', 'l', 'e', 'I', 'n', 's', 't', 'a', 'n', 'c', 'e', 0 };
    HANDLE m3 = CreateMutexW(NULL, FALSE, wm);
    CHECK(m3 != NULL);
    CHECK_EQ(GetLastError(), ERROR_ALREADY_EXISTS);
    CHECK(CreateMutexA(NULL, FALSE, "runesingleinstance") != NULL);   /* case-sensitive: a different mutex */
    CHECK_EQ(GetLastError(), 0);
    CHECK(CreateEventA(NULL, FALSE, FALSE, "RuneSingleInstance") == NULL);   /* name taken by a mutex */
    CHECK_EQ(GetLastError(), ERROR_INVALID_HANDLE);
    HANDLE m4 = OpenMutexA(0, FALSE, "RuneSingleInstance");
    CHECK(m4 != NULL);
    CHECK(OpenMutexA(0, FALSE, "NoSuchMutex") == NULL);
    CHECK_EQ(GetLastError(), ERROR_FILE_NOT_FOUND);
    CloseHandle(m1); CloseHandle(m2); CloseHandle(m3); CloseHandle(m4);
    m1 = CreateMutexA(NULL, FALSE, "RuneSingleInstance");   /* all handles gone: a fresh mutex */
    CHECK(m1 != NULL);
    CHECK_EQ(GetLastError(), 0);
    CloseHandle(m1);

    /* ownership */
    m1 = CreateMutexA(NULL, FALSE, NULL);
    CHECK(!ReleaseMutex(m1));
    CHECK_EQ(GetLastError(), ERROR_NOT_OWNER);
    CHECK_EQ(WaitForSingleObject(m1, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(m1, 0), WAIT_OBJECT_0);   /* recursive */
    CHECK(ReleaseMutex(m1));
    CHECK(ReleaseMutex(m1));
    CHECK(!ReleaseMutex(m1));
    CloseHandle(m1);
    m1 = CreateMutexA(NULL, TRUE, NULL);                   /* initially owned */
    CHECK(ReleaseMutex(m1));
    CHECK(!ReleaseMutex(m1));
    CloseHandle(m1);

    /* contention: another thread owns it for ~80 ms */
    HANDLE pair[2];
    pair[0] = CreateMutexA(NULL, FALSE, NULL);
    pair[1] = CreateEventA(NULL, TRUE, FALSE, NULL);
    HANDLE holder = CreateThread(NULL, 0, thread_mutex_hold, pair, 0, NULL);
    WaitForSingleObject(pair[1], 5000);
    CHECK_EQ(WaitForSingleObject(pair[0], 10), WAIT_TIMEOUT);
    CHECK(!ReleaseMutex(pair[0]));
    CHECK_EQ(GetLastError(), ERROR_NOT_OWNER);
    CHECK_EQ(WaitForSingleObject(pair[0], 3000), WAIT_OBJECT_0);
    CHECK(ReleaseMutex(pair[0]));
    WaitForSingleObject(holder, 5000);
    CloseHandle(holder);
    CloseHandle(pair[0]);
    CloseHandle(pair[1]);

    section("semaphores");
    HANDLE sem = CreateSemaphoreA(NULL, 0, 2, NULL);
    CHECK(sem != NULL);
    CHECK_EQ(WaitForSingleObject(sem, 0), WAIT_TIMEOUT);
    LONG prev = -1;
    CHECK(ReleaseSemaphore(sem, 2, &prev));
    CHECK_EQ(prev, 0);
    CHECK(!ReleaseSemaphore(sem, 1, &prev));
    CHECK_EQ(GetLastError(), ERROR_TOO_MANY_POSTS);
    CHECK(!ReleaseSemaphore(sem, 0, NULL));
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    CHECK_EQ(WaitForSingleObject(sem, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(sem, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(sem, 0), WAIT_TIMEOUT);
    CHECK(CreateSemaphoreA(NULL, 3, 2, NULL) == NULL);
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);

    section("wait multiple");
    HANDLE h2[2];
    h2[0] = CreateEventA(NULL, FALSE, FALSE, NULL);
    h2[1] = CreateEventA(NULL, FALSE, FALSE, NULL);
    CHECK_EQ(WaitForMultipleObjects(2, h2, FALSE, 0), WAIT_TIMEOUT);
    SetEvent(h2[1]);
    CHECK_EQ(WaitForMultipleObjects(2, h2, FALSE, 0), WAIT_OBJECT_0 + 1);
    CHECK_EQ(WaitForSingleObject(h2[1], 0), WAIT_TIMEOUT);          /* auto reset consumed */
    SetEvent(h2[1]);
    CHECK_EQ(WaitForMultipleObjects(2, h2, TRUE, 0), WAIT_TIMEOUT);  /* wait-all: not all set */
    CHECK_EQ(WaitForSingleObject(h2[1], 0), WAIT_OBJECT_0);          /* ...and nothing was consumed */
    SetEvent(h2[0]);
    SetEvent(h2[1]);
    CHECK_EQ(WaitForMultipleObjects(2, h2, TRUE, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(h2[0], 0), WAIT_TIMEOUT);           /* both consumed */
    CHECK_EQ(WaitForMultipleObjects(0, h2, FALSE, 0), WAIT_FAILED);
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    HANDLE bad[2] = { h2[0], (HANDLE)0x1234 };
    CHECK_EQ(WaitForMultipleObjects(2, bad, FALSE, 0), WAIT_FAILED);
    CHECK_EQ(GetLastError(), ERROR_INVALID_HANDLE);
    CHECK_EQ(WaitForSingleObject((HANDLE)0x1234, 0), WAIT_FAILED);
    CHECK_EQ(WaitForSingleObject(NULL, 0), WAIT_FAILED);
    /* a blocked wait-any is woken by the second object */
    HANDLE wa = CreateThread(NULL, 0, thread_wait_any, h2, 0, NULL);
    Sleep(40);
    SetEvent(h2[1]);
    WaitForSingleObject(wa, 5000);
    DWORD code;
    GetExitCodeThread(wa, &code);
    CHECK_EQ(code, WAIT_OBJECT_0 + 1);
    CloseHandle(wa);
    CloseHandle(h2[0]);
    CloseHandle(h2[1]);
    CloseHandle(sem);

    /* the process handle never signals */
    t0 = now_ms();
    CHECK_EQ(WaitForSingleObject(GetCurrentProcess(), 40), WAIT_TIMEOUT);
    CHECK(now_ms() - t0 >= 35);
}

/* ---- interlocked ---- */

static volatile LONG g_inter;
static DWORD WINAPI thread_interlocked(LPVOID p)
{
    for (int i = 0; i < 100000; i++) {
        InterlockedIncrement(&g_inter);
        InterlockedExchangeAdd(&g_inter, 2);
        InterlockedDecrement(&g_inter);
    }
    return 0;
}

static void test_interlocked(void)
{
    section("interlocked");
    volatile LONG v = 5;
    CHECK_EQ(InterlockedIncrement(&v), 6);
    CHECK_EQ(InterlockedDecrement(&v), 5);
    CHECK_EQ(InterlockedExchange(&v, 9), 5);
    CHECK_EQ(InterlockedExchangeAdd(&v, 3), 9);
    CHECK_EQ(v, 12);
    CHECK_EQ(InterlockedCompareExchange(&v, 100, 12), 12);   /* swapped */
    CHECK_EQ(v, 100);
    CHECK_EQ(InterlockedCompareExchange(&v, 7, 12), 100);    /* not swapped, old value returned */
    CHECK_EQ(v, 100);
    g_inter = 0;
    HANDLE th[4];
    for (int i = 0; i < 4; i++)
        th[i] = CreateThread(NULL, 0, thread_interlocked, NULL, 0, NULL);
    for (int i = 0; i < 4; i++) {
        WaitForSingleObject(th[i], 60000);
        CloseHandle(th[i]);
    }
    CHECK_EQ(g_inter, 4 * 100000 * 2);
}

/* ---- TLS ---- */

static DWORD g_tls_index;
static DWORD WINAPI thread_tls(LPVOID p)
{
    DWORD *out = p;
    out[0] = TlsGetValue(g_tls_index) == NULL;
    TlsSetValue(g_tls_index, (LPVOID)0xBEEF);
    out[1] = (uintptr_t)TlsGetValue(g_tls_index);
    return 0;
}

static DWORD WINAPI thread_wait_then_read(LPVOID p)
{
    HANDLE *h = p;
    TlsSetValue(g_tls_index, (LPVOID)0x99);
    SetEvent(h[0]);
    WaitForSingleObject(h[1], 5000);
    return (DWORD)(uintptr_t)TlsGetValue(g_tls_index);   /* must have been cleared by TlsFree */
}

static void test_tls(void)
{
    section("tls");
    g_tls_index = TlsAlloc();
    CHECK(g_tls_index != 0xFFFFFFFFu);
    SetLastError(99);
    CHECK(TlsGetValue(g_tls_index) == NULL);
    CHECK_EQ(GetLastError(), 0);                         /* success even though the value is NULL */
    CHECK(TlsSetValue(g_tls_index, (LPVOID)0x1234));
    CHECK_EQ((uintptr_t)TlsGetValue(g_tls_index), 0x1234);
    CHECK_EQ((uintptr_t)rl_teb()->TlsSlots[g_tls_index], 0x1234);   /* what fs:[0xe10+4*i] reads */
    DWORD out[2] = { 0, 0 };
    HANDLE t = CreateThread(NULL, 0, thread_tls, out, 0, NULL);
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
    CHECK_EQ(out[0], 1);                                 /* new thread starts with NULL */
    CHECK_EQ(out[1], 0xBEEF);
    CHECK_EQ((uintptr_t)TlsGetValue(g_tls_index), 0x1234);   /* main's slot untouched */
    CHECK(TlsGetValue(64) == NULL);
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    CHECK(!TlsSetValue(64, NULL));

    /* TlsFree clears the slot in every thread, and re-allocation hands out a zeroed slot */
    HANDLE pair[2] = { CreateEventA(NULL, FALSE, FALSE, NULL), CreateEventA(NULL, FALSE, FALSE, NULL) };
    DWORD idx2 = TlsAlloc();
    TlsSetValue(idx2, (LPVOID)0x77);
    g_tls_index = idx2;
    t = CreateThread(NULL, 0, thread_wait_then_read, pair, 0, NULL);
    WaitForSingleObject(pair[0], 5000);
    CHECK(TlsFree(idx2));
    CHECK(TlsGetValue(idx2) == NULL);                    /* cleared in this thread */
    CHECK(!TlsFree(idx2));                               /* already free */
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    DWORD again = TlsAlloc();
    CHECK_EQ(again, idx2);                               /* lowest free slot */
    CHECK(TlsGetValue(again) == NULL);
    SetEvent(pair[1]);
    WaitForSingleObject(t, 5000);
    DWORD seen = 1;
    GetExitCodeThread(t, &seen);
    CHECK_EQ(seen, 0);                                   /* the other thread's 0x99 is gone too */
    CloseHandle(t);
    CloseHandle(pair[0]);
    CloseHandle(pair[1]);
    TlsFree(again);

    /* exhaustion */
    DWORD got[80];
    int n = 0;
    for (;; n++) {
        got[n] = TlsAlloc();
        if (got[n] == 0xFFFFFFFFu || n >= 79)
            break;
    }
    CHECK(got[n] == 0xFFFFFFFFu);
    CHECK(n >= 60 && n <= 63);                           /* 64 slots minus the ones still in use */
    for (int i = 0; i < n; i++)
        TlsFree(got[i]);
    DWORD first = TlsAlloc();
    CHECK(first != 0xFFFFFFFFu);
    TlsFree(first);
}

/* ---- heaps ---- */

static void test_heaps(void)
{
    section("heaps");
    HANDLE ph = GetProcessHeap();
    CHECK_EQ((uintptr_t)ph, 0x00150000);
    CHECK_EQ((uintptr_t)rl_peb->ProcessHeap, (uintptr_t)ph);
    CHECK(GetProcessHeap() == ph);

    unsigned char *p = HeapAlloc(ph, 0, 100);
    CHECK(p != NULL);
    CHECK_EQ(HeapSize(ph, 0, p), 100);
    CHECK_EQ((uintptr_t)p & 15, 0);
    memset(p, 0xAA, 100);
    HeapFree(ph, 0, p);
    p = HeapAlloc(ph, 8, 100);                          /* HEAP_ZERO_MEMORY on recycled memory */
    int zero = 1;
    for (int i = 0; i < 100; i++)
        zero &= p[i] == 0;
    CHECK(zero);
    for (int i = 0; i < 100; i++)
        p[i] = (unsigned char)i;
    unsigned char *q = HeapReAlloc(ph, 8, p, 5000);     /* grow, zero the tail */
    CHECK(q != NULL);
    CHECK_EQ(HeapSize(ph, 0, q), 5000);
    int keep = 1, tail = 1;
    for (int i = 0; i < 100; i++)
        keep &= q[i] == i;
    for (int i = 100; i < 5000; i++)
        tail &= q[i] == 0;
    CHECK(keep && tail);
    q = HeapReAlloc(ph, 0, q, 10);                      /* shrink */
    CHECK(q != NULL);
    CHECK_EQ(HeapSize(ph, 0, q), 10);
    CHECK(HeapReAlloc(ph, 0x10, q, 50 * 1024 * 1024) == NULL);   /* HEAP_REALLOC_IN_PLACE_ONLY: cannot move */
    CHECK_EQ(HeapSize(ph, 0, q), 10);                   /* unchanged on failure */
    unsigned char *q2 = HeapReAlloc(ph, 0x10, q, 12);   /* fits in the block's slack */
    CHECK(q2 == q);
    CHECK_EQ(HeapSize(ph, 0, q2), 12);
    CHECK(HeapFree(ph, 0, q2));
    CHECK(HeapFree(ph, 0, NULL));
    CHECK(HeapAlloc(ph, 0, 0xF0000000u) == NULL);
    CHECK_EQ(GetLastError(), ERROR_NOT_ENOUGH_MEMORY);
    void *z = HeapAlloc(ph, 0, 0);                      /* zero bytes is a valid block */
    CHECK(z != NULL);
    CHECK_EQ(HeapSize(ph, 0, z), 0);
    HeapFree(ph, 0, z);
    CHECK_EQ(HeapSize(ph, 0, NULL), (SIZE_T)-1);

    HANDLE h = HeapCreate(0, 0, 0);
    CHECK(h != NULL && h != ph);
    void *a[50];
    for (int i = 0; i < 50; i++) {
        a[i] = HeapAlloc(h, 0, 32 + i);
        CHECK(a[i] != NULL);
    }
    for (int i = 0; i < 50; i += 2)                     /* free half, then realloc some of the rest */
        HeapFree(h, 0, a[i]);
    for (int i = 1; i < 50; i += 4)
        a[i] = HeapReAlloc(h, 0, a[i], 4000 + i);
    CHECK_EQ(HeapSize(h, 0, a[1]), 4001);
    CHECK(HeapDestroy(h));                              /* frees the rest */
    CHECK(!HeapDestroy(ph));
    CHECK(HeapAlloc(h, 0, 8) == NULL);                  /* stale handle rejected */
    CHECK_EQ(GetLastError(), ERROR_INVALID_HANDLE);

    /* Global / Local share the process heap */
    HANDLE g = GlobalAlloc(0x42, 64);                   /* GMEM_MOVEABLE | GMEM_ZEROINIT */
    CHECK(g != NULL);
    unsigned char *gp = GlobalLock(g);
    CHECK(gp == (unsigned char *)g);
    zero = 1;
    for (int i = 0; i < 64; i++)
        zero &= gp[i] == 0;
    CHECK(zero);
    CHECK_EQ(GlobalSize(g), 64);
    gp[0] = 0x5a;
    HANDLE g2 = GlobalReAlloc(g, 2000, 0x42);
    CHECK(g2 != NULL);
    CHECK_EQ(((unsigned char *)g2)[0], 0x5a);
    CHECK_EQ(GlobalSize(g2), 2000);
    GlobalUnlock(g2);
    CHECK(GlobalReAlloc(g2, 1 << 28, 0x40) == NULL);    /* fixed-style realloc, cannot grow in place */
    CHECK(GlobalFree(g2) == NULL);
    HANDLE l = LocalAlloc(0, 10);
    CHECK_EQ(HeapSize(ph, 0, l), 10);                   /* a LocalAlloc block is a process-heap block */
    CHECK(LocalFree(l) == NULL);
    l = LocalAlloc(0x40, 10);
    CHECK_EQ(*(unsigned char *)l, 0);
    l = LocalReAlloc(l, 100, 2);
    CHECK(l != NULL);
    HANDLE l2 = LocalReAlloc(l, 0, 0x80);               /* LMEM_MODIFY */
    CHECK(l2 == l);
    LocalFree(l);
    CHECK(GlobalFree(NULL) == NULL);

    MSEX ms;
    memset(&ms, 0, sizeof ms);
    CHECK(!GlobalMemoryStatusEx(&ms));                  /* dwLength not set */
    ms.dwLength = sizeof ms;
    CHECK(GlobalMemoryStatusEx(&ms));
    CHECK(ms.ullTotalPhys > 0 && ms.ullAvailPhys <= ms.ullTotalPhys && ms.dwMemoryLoad <= 100);
    CHECK_EQ(ms.ullTotalVirtual, 0x7ffe0000);
    CHECK(ms.ullAvailVirtual > 0 && ms.ullAvailVirtual <= ms.ullTotalVirtual);
}

/* ---- virtual memory ---- */

static void test_virtual(void)
{
    section("virtual memory");
    unsigned char *base = VirtualAlloc(NULL, 1 << 20, 0x2000, 0x01);   /* reserve, PAGE_NOACCESS */
    CHECK(base != NULL);
    CHECK_EQ((uintptr_t)base & 0xffff, 0);                             /* 64 KB aligned */
    MBI mbi;
    CHECK_EQ(VirtualQuery(base + 0x1234, &mbi, sizeof mbi), sizeof mbi);
    CHECK_EQ(mbi.State, 0x2000);
    CHECK_EQ((uintptr_t)mbi.BaseAddress, (uintptr_t)base + 0x1000);
    CHECK_EQ((uintptr_t)mbi.AllocationBase, (uintptr_t)base);
    CHECK_EQ(mbi.RegionSize, (1 << 20) - 0x1000);
    CHECK(IsBadReadPtr(base, 1));                                      /* reserved: inaccessible */

    /* commit two pages in the middle */
    unsigned char *mid = VirtualAlloc(base + 0x10000, 0x2000, 0x1000, 0x04);
    CHECK(mid == base + 0x10000);
    CHECK(!IsBadWritePtr(mid, 0x2000));
    CHECK(IsBadWritePtr(mid, 0x2001));                                 /* spills into the reserved page */
    int zero = 1;
    for (int i = 0; i < 0x2000; i++)
        zero &= mid[i] == 0;
    CHECK(zero);
    memset(mid, 0xCC, 0x2000);
    CHECK_EQ(VirtualQuery(mid, &mbi, sizeof mbi), sizeof mbi);
    CHECK_EQ(mbi.State, 0x1000);
    CHECK_EQ(mbi.Protect, 0x04);
    CHECK_EQ(mbi.RegionSize, 0x2000);
    CHECK_EQ(mbi.Type, 0x20000);
    DWORD old = 0;
    CHECK(VirtualProtect(mid, 0x1000, 0x02, &old));                    /* first page read-only */
    CHECK_EQ(old, 0x04);
    CHECK(IsBadWritePtr(mid, 1));
    CHECK(!IsBadReadPtr(mid, 1));
    CHECK(!IsBadWritePtr(mid + 0x1000, 1));
    CHECK(VirtualProtect(mid, 0x1000, 0x04, &old));
    CHECK_EQ(old, 0x02);
    CHECK(!VirtualProtect(base, 0x1000, 0x04, &old));                  /* not committed */
    CHECK_EQ(GetLastError(), ERROR_INVALID_ADDRESS);
    CHECK(!VirtualProtect(mid, 0x1000, 0x04, NULL));
    CHECK(!VirtualProtect(mid, 0x1000, 0x123, &old));
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);

    /* decommit, recommit: contents are gone */
    CHECK(VirtualFree(mid, 0x2000, 0x4000));
    CHECK(IsBadReadPtr(mid, 1));
    CHECK_EQ(VirtualQuery(mid, &mbi, sizeof mbi), sizeof mbi);
    CHECK_EQ(mbi.State, 0x2000);
    CHECK(VirtualAlloc(mid, 0x2000, 0x1000, 0x04) == mid);
    zero = 1;
    for (int i = 0; i < 0x2000; i++)
        zero &= mid[i] == 0;
    CHECK(zero);
    CHECK(!VirtualFree(base + 0x1000, 0, 0x8000));                     /* release needs the base */
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    CHECK(!VirtualFree(base, 4096, 0x8000));                           /* ...and size 0 */
    CHECK(VirtualFree(base, 0, 0x8000));
    CHECK(IsBadReadPtr(mid, 1));                                       /* really unmapped */
    CHECK_EQ(VirtualQuery(mid, &mbi, sizeof mbi), sizeof mbi);
    CHECK_EQ(mbi.State, 0x10000);                                      /* MEM_FREE */
    CHECK(!VirtualFree(base, 0, 0x8000));                              /* already released */

    /* reserve+commit in one call, then an address hint */
    unsigned char *c = VirtualAlloc(NULL, 100, 0x3000, 0x04);
    CHECK(c != NULL);
    c[99] = 1;
    CHECK_EQ(VirtualQuery(c, &mbi, sizeof mbi), sizeof mbi);
    CHECK_EQ(mbi.RegionSize, 0x1000);
    CHECK(VirtualAlloc(c, 4096, 0x2000, 0x04) == NULL);                /* address in use */
    CHECK_EQ(GetLastError(), ERROR_INVALID_ADDRESS);
    CHECK(VirtualFree(c, 0, 0x8000));
    /* Free again, so the hint is honoured - unless another allocation in
     * the process took the address meanwhile, which must then fail (never
     * return a different address). */
    unsigned char *hint = VirtualAlloc(c, 0x3000, 0x3000, 0x04);
    CHECK(hint == c || (!hint && GetLastError() == ERROR_INVALID_ADDRESS));
    if (hint) {
        hint[0x2fff] = 5;
        CHECK(VirtualFree(hint, 0, 0x8000));
    }
    CHECK(VirtualAlloc(NULL, 0, 0x1000, 0x04) == NULL);
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    CHECK(VirtualAlloc(NULL, 4096, 0x1000, 0x123) == NULL);            /* invalid protection */
    CHECK(VirtualAlloc(NULL, 4096, 0, 0x04) == NULL);                  /* no allocation type */
    CHECK(VirtualAlloc((LPVOID)0x1000, 4096, 0x1000, 0x04) == NULL);   /* commit outside any reservation */
    CHECK_EQ(GetLastError(), ERROR_INVALID_ADDRESS);
    MBI small;
    CHECK_EQ(VirtualQuery(base, &small, 8), 0);
    CHECK_EQ(GetLastError(), 24);

    /* memory the process owns that VirtualAlloc did not create */
    static char global_buf[64];
    CHECK_EQ(VirtualQuery(global_buf, &mbi, sizeof mbi), sizeof mbi);
    CHECK_EQ(mbi.State, 0x1000);
    CHECK(mbi.Protect == 0x04);
    CHECK(!IsBadWritePtr(global_buf, sizeof global_buf));
    CHECK(IsBadReadPtr(NULL, 4));
    CHECK(IsBadWritePtr(NULL, 4));
    CHECK(!IsBadReadPtr(NULL, 0));
    CHECK(!IsBadReadPtr((void *)lookup, 4));                           /* code */
    CHECK(IsBadWritePtr((void *)lookup, 4));
    CHECK(IsBadReadPtr((void *)0xfffffff0u, 0x100));                   /* wraps */
}

/* ---- time ---- */

static void test_time(void)
{
    section("time");
    LARGE_INTEGER f, a, b;
    CHECK(QueryPerformanceFrequency(&f));
    CHECK_EQ(f.QuadPart, 10000000);
    CHECK(QueryPerformanceCounter(&a));
    int mono = 1;
    LONGLONG last = a.QuadPart;
    for (int i = 0; i < 1000; i++) {
        QueryPerformanceCounter(&b);
        mono &= b.QuadPart >= last;
        last = b.QuadPart;
    }
    CHECK(mono);
    DWORD t0 = GetTickCount();
    ULONGLONG t64 = GetTickCount64();
    Sleep(50);
    QueryPerformanceCounter(&b);
    LONGLONG dq = b.QuadPart - last;
    CHECK(dq >= 450000 && dq < 5000000);                               /* 45 ms .. 500 ms in 100 ns units */
    DWORD dt = GetTickCount() - t0;
    CHECK(dt >= 45 && dt < 500);
    CHECK(GetTickCount64() - t64 >= 45);
    CHECK((DWORD)GetTickCount64() - GetTickCount() < 50);   /* same clock, low 32 bits */
    Sleep(0);                                                          /* yields, returns */
    CHECK_EQ(SleepEx(5, TRUE), 0);

    /* conversions with a known instant: Sun 2001-09-09 01:46:40.123 UTC = unix 1000000000 */
    SYSTEMTIME st = { 2001, 9, 0, 9, 1, 46, 40, 123 }, back;
    FILETIME ft;
    CHECK(SystemTimeToFileTime(&st, &ft));
    ULONGLONG want = (1000000000ULL + 11644473600ULL) * 10000000ULL + 1230000ULL;
    CHECK_EQ(((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime, want);
    CHECK(FileTimeToSystemTime(&ft, &back));
    CHECK(back.wYear == 2001 && back.wMonth == 9 && back.wDay == 9 && back.wHour == 1 && back.wMinute == 46 &&
          back.wSecond == 40 && back.wMilliseconds == 123);
    CHECK_EQ(back.wDayOfWeek, 0);                                      /* Sunday */
    SYSTEMTIME leap = { 2000, 2, 0, 29, 0, 0, 0, 0 };
    CHECK(SystemTimeToFileTime(&leap, &ft));
    CHECK(FileTimeToSystemTime(&ft, &back) && back.wDay == 29 && back.wMonth == 2 && back.wDayOfWeek == 2);   /* Tuesday */
    SYSTEMTIME bad = { 1900, 2, 0, 29, 0, 0, 0, 0 };
    CHECK(!SystemTimeToFileTime(&bad, &ft));
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    bad = (SYSTEMTIME){ 2001, 13, 0, 1, 0, 0, 0, 0 };
    CHECK(!SystemTimeToFileTime(&bad, &ft));
    bad = (SYSTEMTIME){ 1600, 12, 0, 31, 0, 0, 0, 0 };
    CHECK(!SystemTimeToFileTime(&bad, &ft));
    SYSTEMTIME epoch = { 1601, 1, 0, 1, 0, 0, 0, 0 };
    CHECK(SystemTimeToFileTime(&epoch, &ft) && ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0);
    CHECK(FileTimeToSystemTime(&ft, &back) && back.wYear == 1601 && back.wDayOfWeek == 1);   /* Monday */
    FILETIME huge = { 0, 0x80000000u };
    CHECK(!FileTimeToSystemTime(&huge, &back));

    /* "now" against libc */
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULONGLONG n64 = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    long long diff = (long long)(n64 / 10000000ULL) - 11644473600LL - (long long)time(NULL);
    CHECK(diff >= -2 && diff <= 2);
    SYSTEMTIME sys;
    GetSystemTime(&sys);
    time_t tt = time(NULL);
    struct tm gm;
    gmtime_r(&tt, &gm);
    CHECK(sys.wYear == gm.tm_year + 1900 && sys.wMonth == gm.tm_mon + 1);
    CHECK(sys.wMilliseconds < 1000);

    /* time zone: 3 hours east of UTC */
    setenv("TZ", "XXX-3", 1);
    tzset();
    TIME_ZONE_INFORMATION tz;
    CHECK_EQ(GetTimeZoneInformation(&tz), 0);
    CHECK_EQ(tz.Bias, -180);
    CHECK_EQ(tz.StandardName[0], 'X');
    SYSTEMTIME loc;
    GetLocalTime(&loc);
    GetSystemTime(&sys);
    CHECK_EQ((loc.wHour + 24 - sys.wHour) % 24, 3);
    CHECK(loc.wDayOfWeek <= 6 && loc.wSecond <= 59);
    FILETIME lft, utc2;
    CHECK(FileTimeToLocalFileTime(&now, &lft));
    ULONGLONG l64 = ((ULONGLONG)lft.dwHighDateTime << 32) | lft.dwLowDateTime;
    CHECK_EQ(l64 - n64, 3ULL * 3600 * 10000000ULL);
    CHECK(LocalFileTimeToFileTime(&lft, &utc2));
    CHECK(utc2.dwLowDateTime == now.dwLowDateTime && utc2.dwHighDateTime == now.dwHighDateTime);
    setenv("TZ", "UTC", 1);
    tzset();
}

/* ---- process ---- */

static void test_process(void)
{
    section("process");
    DWORD code = 0;
    CHECK(GetExitCodeProcess(GetCurrentProcess(), &code) && code == 259);
    HANDLE p = OpenProcess(0x1fffff, FALSE, getpid());
    CHECK(p != NULL);
    CHECK(GetExitCodeProcess(p, &code) && code == 259);
    CHECK(GetProcessWorkingSetSize(p, &(SIZE_T){ 0 }, &(SIZE_T){ 0 }));
    CHECK_EQ(WaitForSingleObject(p, 20), WAIT_TIMEOUT);
    CHECK(CloseHandle(p));
    CHECK(OpenProcess(0x1fffff, FALSE, getpid() + 100000) == NULL);
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    CHECK(!GetExitCodeProcess((HANDLE)0x1234, &code));
    CHECK_EQ(GetLastError(), ERROR_INVALID_HANDLE);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    char cmd[] = "notepad.exe foo";
    CHECK(!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi));
    CHECK_EQ(GetLastError(), ERROR_FILE_NOT_FOUND);
    static const WCHAR wcmd[] = { 'c', 'm', 'd', 0 };
    CHECK(!CreateProcessW(wcmd, NULL, NULL, NULL, FALSE, 0, NULL, NULL, NULL, &pi));
    CHECK_EQ(GetLastError(), ERROR_FILE_NOT_FOUND);

    SIZE_T minws = 0, maxws = 0;
    CHECK(GetProcessWorkingSetSize(GetCurrentProcess(), &minws, &maxws));
    CHECK(minws > 0 && maxws >= minws);
    DWORD_PTR pm = 0, sm = 0;
    CHECK(GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm) && pm != 0 && pm == sm);
    CHECK_EQ(GetPriorityClass(GetCurrentProcess()), 0x20);
    CHECK(SetPriorityClass(GetCurrentProcess(), 0x80));
    CHECK_EQ(GetCurrentProcessorNumber(), 0);
    CHECK(FlushInstructionCache(GetCurrentProcess(), NULL, 0));
    CHECK_EQ(SetErrorMode(1), 0);
    CHECK_EQ(SetErrorMode(0), 1);
    CHECK(IsProcessorFeaturePresent(2));
    CHECK(!IsProcessorFeaturePresent(999));
    FILETIME c, e, k, u;
    CHECK(GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u));
    CHECK(c.dwHighDateTime != 0);

    /* ExitProcess / TerminateProcess end the process with the given code */
    CHECK(!TerminateProcess((HANDLE)0x1234, 1));
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0)
        ExitProcess(5);
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 5);
    pid = fork();
    if (pid == 0)
        TerminateProcess(GetCurrentProcess(), 9);
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 9);
}

/* ---- modules: a minimal PE built on the fly ---- */

static void put16(uint8_t *b, size_t off, unsigned v) { b[off] = (uint8_t)v; b[off + 1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *b, size_t off, uint32_t v) { put16(b, off, v & 0xffff); put16(b, off + 2, v >> 16); }

/* One section at RVA 0x1000 holding an export directory with "answer" (ordinal 1,
 * returns 42). dll=0 builds an executable without exports. */
static void write_pe(const char *path, uint32_t image_base, int dll)
{
    uint8_t img[0x400];
    memset(img, 0, sizeof img);
    put16(img, 0, 0x5a4d);
    put32(img, 0x3c, 0x40);
    put32(img, 0x40, 0x4550);
    put16(img, 0x44, 0x14c);                 /* machine */
    put16(img, 0x46, 1);                     /* sections */
    put16(img, 0x54, 224);                   /* optional header size */
    put16(img, 0x56, dll ? 0x2102 : 0x0102); /* characteristics */
    size_t o = 0x58;
    put16(img, o, 0x10b);
    put32(img, o + 28, image_base);
    put32(img, o + 32, 0x1000);              /* section alignment */
    put32(img, o + 36, 0x200);               /* file alignment */
    put16(img, o + 40, 4);                   /* OS version */
    put16(img, o + 48, 4);                   /* subsystem version */
    put32(img, o + 56, 0x2000);              /* size of image */
    put32(img, o + 60, 0x200);               /* size of headers */
    put16(img, o + 68, 2);                   /* subsystem */
    put32(img, o + 92, 16);                  /* data directories */
    if (dll) {
        put32(img, o + 96, 0x1000);          /* export directory RVA */
        put32(img, o + 100, 40);             /* size: just the directory, so function RVAs are no forwarders */
    }
    size_t s = o + 224;
    memcpy(img + s, ".text", 5);
    put32(img, s + 8, 0x200);                /* virtual size */
    put32(img, s + 12, 0x1000);              /* virtual address */
    put32(img, s + 16, 0x200);               /* raw size */
    put32(img, s + 20, 0x200);               /* raw offset */
    put32(img, s + 36, 0xe0000020);

    uint8_t sec[0x200];
    memset(sec, 0, sizeof sec);
    if (dll) {
        put32(sec, 12, 0x1000 + 0x80);       /* name */
        put32(sec, 16, 1);                   /* ordinal base */
        put32(sec, 20, 1);                   /* functions */
        put32(sec, 24, 1);                   /* names */
        put32(sec, 28, 0x1000 + 0x30);
        put32(sec, 32, 0x1000 + 0x34);
        put32(sec, 36, 0x1000 + 0x38);
        put32(sec, 0x30, 0x1000 + 0x40);     /* function RVA */
        put32(sec, 0x34, 0x1000 + 0x90);     /* name RVA */
        put16(sec, 0x38, 0);                 /* ordinal index */
        static const uint8_t code[] = { 0xb8, 0x2a, 0, 0, 0, 0xc3 };   /* mov eax,42; ret */
        memcpy(sec + 0x40, code, sizeof code);
        memcpy(sec + 0x80, "tiny.dll", 9);
        memcpy(sec + 0x90, "answer", 7);
    }
    FILE *f = fopen(path, "wb");
    fwrite(img, 1, 0x200, f);
    fwrite(sec, 1, 0x200, f);
    fclose(f);
}

static void test_modules(void)
{
    section("modules");
    snprintf(rl_game_root, sizeof rl_game_root, "/game");
    char dllp[128], exep[128];
    snprintf(dllp, sizeof dllp, "/tmp/k32sys_tiny_%d.dll", getpid());
    snprintf(exep, sizeof exep, "/tmp/k32sys_tiny_%d.exe", getpid());
    write_pe(dllp, 0x3a000000, 1);
    write_pe(exep, 0x39000000, 0);

    /* built-ins */
    HMODULE k = GetModuleHandleA("kernel32.dll");
    CHECK(k != NULL);
    CHECK(GetModuleHandleA("KERNEL32") == k);                          /* no extension, any case */
    CHECK(GetModuleHandleA("Kernel32.DLL") == k);
    static const WCHAR wk[] = { 'k', 'e', 'r', 'n', 'e', 'l', '3', '2', 0 };
    CHECK(GetModuleHandleW(wk) == k);
    CHECK(LoadLibraryA("kernel32.dll") == k);
    CHECK(LoadLibraryExA("kernel32.dll", NULL, 2 | 8) == k);           /* AS_DATAFILE | ALTERED_SEARCH_PATH */
    static const WCHAR wk2[] = { 'K', 'E', 'R', 'N', 'E', 'L', '3', '2', '.', 'D', 'L', 'L', 0 };
    CHECK(LoadLibraryW(wk2) == k);
    void *sleep_addr = GetProcAddress(k, "Sleep");
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", "Sleep", 0);
    CHECK(sleep_addr != NULL && sleep_addr == e->addr);
    CHECK(GetProcAddress(k, "NoSuchFunction") == NULL);
    CHECK_EQ(GetLastError(), ERROR_PROC_NOT_FOUND);
    CHECK(GetProcAddress(k, NULL) == NULL);
    CHECK(GetProcAddress(NULL, "Sleep") == NULL);
    CHECK(DisableThreadLibraryCalls(k));
    CHECK(rl_module_by_handle(k)->no_thread_calls == 1);
    CHECK(FreeLibrary(k));

    /* GetModuleHandle must not load */
    CHECK(GetModuleHandleA("user32.dll") == NULL);
    CHECK_EQ(GetLastError(), ERROR_MOD_NOT_FOUND);
    CHECK(rl_module_by_name("user32.dll") == NULL);
    CHECK(GetModuleHandleA("nosuchmodule.dll") == NULL);
    CHECK(LoadLibraryA("nosuchmodule_xyz.dll") == NULL);
    CHECK_EQ(GetLastError(), ERROR_MOD_NOT_FOUND);
    CHECK(LoadLibraryA(NULL) == NULL);
    CHECK_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    CHECK(!FreeLibrary((HMODULE)0x1234));
    CHECK_EQ(GetLastError(), ERROR_INVALID_HANDLE);
    CHECK(!FreeLibrary(NULL));
    CHECK(GetModuleHandleA("ntdll.dll") != NULL);                      /* always present on Windows */

    /* the executable */
    rl_set_exe_path(exep);
    rl_module *exe = rl_load_exe(exep);
    CHECK(exe != NULL);
    HMODULE hexe = GetModuleHandleA(NULL);
    CHECK(hexe != NULL && hexe == (HMODULE)exe->base);
    CHECK_EQ((uintptr_t)hexe, 0x39000000);
    char buf[260];
    DWORD n = GetModuleFileNameA(NULL, buf, sizeof buf);
    printf("   exe path: %s\n", buf);
    CHECK_EQ(n, strlen(buf));
    CHECK(!strncmp(buf, "Z:\\tmp\\k32sys_tiny_", 19) && n > 4 && !strcmp(buf + n - 4, ".exe"));
    CHECK(GetModuleFileNameA(hexe, buf, sizeof buf) == n);

    /* truncation: cut to nSize-1 chars + NUL, return nSize, ERROR_INSUFFICIENT_BUFFER */
    char small[10];
    memset(small, 'x', sizeof small);
    SetLastError(0);
    CHECK_EQ(GetModuleFileNameA(NULL, small, 10), 10);
    CHECK_EQ(small[9], 0);
    CHECK(!strncmp(small, "Z:\\tmp\\k32", 9));
    CHECK_EQ(GetLastError(), ERROR_INSUFFICIENT_BUFFER);
    char exact[512];
    CHECK_EQ(GetModuleFileNameA(NULL, exact, n + 1), n);               /* fits with the NUL */
    CHECK_EQ(GetLastError(), 0);
    memset(exact, 'x', sizeof exact);
    CHECK_EQ(GetModuleFileNameA(NULL, exact, n), n);                   /* no room for the NUL: truncated */
    CHECK_EQ(exact[n - 1], 0);
    CHECK_EQ(GetLastError(), ERROR_INSUFFICIENT_BUFFER);
    CHECK_EQ(GetModuleFileNameA(NULL, exact, 0), 0);
    WCHAR wsmall[8];
    CHECK_EQ(GetModuleFileNameW(NULL, wsmall, 8), 8);
    CHECK_EQ(wsmall[7], 0);
    CHECK(wsmall[0] == 'Z' && wsmall[1] == ':' && wsmall[2] == '\\');
    CHECK_EQ(GetLastError(), ERROR_INSUFFICIENT_BUFFER);
    WCHAR wfull[260];
    CHECK_EQ(GetModuleFileNameW(NULL, wfull, 260), n);
    CHECK_EQ(GetModuleFileNameA((HMODULE)0x1234, buf, sizeof buf), 0);
    CHECK_EQ(GetLastError(), ERROR_MOD_NOT_FOUND);

    /* a real PE module, by path */
    char winpath[160];
    snprintf(winpath, sizeof winpath, "Z:%s", dllp);
    HMODULE tiny = LoadLibraryA(winpath);
    CHECK(tiny != NULL);
    CHECK_EQ((uintptr_t)tiny, 0x3a000000);
    char tname[64];
    snprintf(tname, sizeof tname, "k32sys_tiny_%d", getpid());
    CHECK(GetModuleHandleA(tname) == tiny);                            /* by name, ".dll" implied */
    CHECK(LoadLibraryA(winpath) == tiny);                              /* second load: same module */
    typedef int (WINAPI *answer_fn)(void);
    answer_fn fn = (answer_fn)GetProcAddress(tiny, "answer");
    CHECK(fn != NULL);
    CHECK(fn != NULL && fn() == 42);
    CHECK(GetProcAddress(tiny, (LPCSTR)1) == (void *)fn);              /* by ordinal */
    CHECK(GetProcAddress(tiny, (LPCSTR)2) == NULL);
    CHECK(GetProcAddress(tiny, (LPCSTR)0) == NULL);
    CHECK_EQ(GetLastError(), ERROR_PROC_NOT_FOUND);
    CHECK(GetProcAddress(tiny, "Answer") == NULL);                     /* export names are case sensitive */
    CHECK(GetModuleFileNameA(tiny, buf, sizeof buf) > 0 && !strncmp(buf, "Z:\\tmp\\", 7));
    HMODULE viaaddr = NULL;
    CHECK(GetModuleHandleExA(4, (LPCSTR)fn, &viaaddr) && viaaddr == tiny);   /* FROM_ADDRESS */
    HMODULE vianame = NULL;
    CHECK(GetModuleHandleExA(2, "kernel32.dll", &vianame) && vianame == GetModuleHandleA("kernel32"));
    CHECK(!GetModuleHandleExA(4, (LPCSTR)0x10, &viaaddr) && viaaddr == NULL);
    CHECK(FreeLibrary(tiny));
    CHECK(FreeLibrary(tiny));
    unlink(dllp);
    unlink(exep);
}

/* Every function the package promises is registered (the spec's extras and the OpenXxxW/XxxW twins
 * the typed table above does not call). */
static void test_exports_present(void)
{
    section("exports");
    static const char *const names[] = {
        "CloseHandle", "GetLastError", "SetLastError", "IsProcessorFeaturePresent", "GetSystemTime",
        "FileTimeToSystemTime", "SystemTimeToFileTime", "FileTimeToLocalFileTime", "LocalFileTimeToFileTime",
        "GetTickCount64", "SwitchToThread", "CreateSemaphoreA", "CreateSemaphoreW", "ReleaseSemaphore",
        "ResetEvent", "PulseEvent", "CreateEventW", "OpenEventA", "OpenEventW", "OpenMutexA", "OpenMutexW",
        "WaitForMultipleObjects", "DuplicateHandle", "GetThreadPriority", "ResumeThread", "SuspendThread",
        "GetExitCodeThread", "TerminateThread", "InterlockedExchangeAdd", "VirtualProtect", "VirtualQuery",
        "LocalAlloc", "LocalFree", "LocalReAlloc", "GlobalFree", "GlobalLock", "GlobalUnlock", "GlobalReAlloc",
        "GlobalSize", "TryEnterCriticalSection", "SetErrorMode", "GetModuleHandleExA",
        "GetModuleHandleExW", "GetProcessAffinityMask", "SetThreadAffinityMask", "GetPriorityClass",
        "SetPriorityClass", "GetCurrentProcessorNumber", "FlushInstructionCache", "GetThreadTimes",
        "GetProcessTimes", "SleepEx", "CreateEventA", "CreateMutexA", "CreateMutexW", "CreateProcessA",
        "CreateProcessW", "DisableThreadLibraryCalls", "GetModuleFileNameA", "GetModuleFileNameW",
        "GetProcessHeap", "GetProcessWorkingSetSize", "GetLocalTime", "GetTimeZoneInformation",
        "GlobalAlloc", "IsBadWritePtr", "IsBadReadPtr", "WaitForSingleObjectEx", "LoadLibraryExW",
        "LoadLibraryExA", "LoadLibraryW", "LoadLibraryA", "GetModuleHandleW", "GetModuleHandleA",
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        checks++;
        if (!rl_builtin_lookup("kernel32.dll", names[i], 0)) {
            fails++;
            printf("FAIL kernel32!%s is not registered\n", names[i]);
        }
    }
}

int main(void)
{
    snprintf(rl_game_root, sizeof rl_game_root, "/game");
    rl_thread_attach();
    APIS(LOAD)
    setvbuf(stdout, NULL, _IOLBF, 0);

    test_exports_present();
    test_threads();
    test_critical_sections();
    test_waits();
    test_interlocked();
    test_tls();
    test_heaps();
    test_virtual();
    test_time();
    test_process();
    test_modules();

    printf("%d checks, %d failed\n", checks, fails);
    printf("%s\n", fails ? "k32sys FAILED" : "k32sys ok");
    return fails != 0;
}
