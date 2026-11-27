/* kernel32 process functions: exit, the (self-only) process handle, command
 * execution (refused), CPU and memory queries that have fixed answers. */
#define _GNU_SOURCE
#include "k32_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

/* One process object: the game only ever talks about itself. Its reference
 * count starts huge so handles to it can come and go. */
static struct kwait process_obj;
static pthread_once_t process_once = PTHREAD_ONCE_INIT;
static ULONGLONG process_start;

static void process_destroy(struct rl_object *o)
{
    o->refcount = 1 << 20;   /* static object: never freed */
}

static void process_init(void)
{
    k32_wait_init(&process_obj, RL_H_PROCESS, KW_PROCESS);
    process_obj.obj.refcount = 1 << 20;
    process_obj.obj.destroy = process_destroy;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    process_start = rl_unix_to_filetime(ts.tv_sec, ts.tv_nsec);
}

__attribute__((constructor)) static void process_ctor(void)
{
    pthread_once(&process_once, process_init);   /* process start time ~ load time */
}

struct kwait *k32_process_wait(void)
{
    pthread_once(&process_once, process_init);
    return &process_obj;
}

/* A process handle (pseudo or real) that names this process. */
int k32_is_self_process(HANDLE h)
{
    if (h == (HANDLE)(intptr_t)-1)
        return 1;
    struct rl_object *o = rl_handle_get(h, RL_H_PROCESS);   /* sets ERROR_INVALID_HANDLE */
    if (!o)
        return 0;
    rl_object_release(o);
    return 1;
}

DWORD_PTR k32_cpu_mask(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1)
        n = 1;
    return n >= 32 ? 0xffffffffu : (DWORD_PTR)((1u << n) - 1);
}

static HANDLE WINAPI k32_GetCurrentProcess(void)
{
    return (HANDLE)(intptr_t)-1;
}
RL_EXPORT("kernel32.dll", "GetCurrentProcess", k32_GetCurrentProcess);

static DWORD WINAPI k32_GetCurrentProcessId(void)
{
    return (DWORD)getpid();
}
RL_EXPORT("kernel32.dll", "GetCurrentProcessId", k32_GetCurrentProcessId);

static void WINAPI k32_ExitProcess(UINT code)
{
    rl_exit_process(code);
}
RL_EXPORT("kernel32.dll", "ExitProcess", k32_ExitProcess);

static BOOL WINAPI k32_TerminateProcess(HANDLE h, UINT code)
{
    if (!k32_is_self_process(h))
        return FALSE;
    rl_exit_process(code);
}
RL_EXPORT("kernel32.dll", "TerminateProcess", k32_TerminateProcess);

static HANDLE WINAPI k32_OpenProcess(DWORD access, BOOL inherit, DWORD pid)
{
    if (pid != (DWORD)getpid()) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    struct kwait *w = k32_process_wait();
    rl_object_addref(&w->obj);
    HANDLE h = rl_handle_new(&w->obj);
    if (!h)
        rl_object_release(&w->obj);
    return h;
}
RL_EXPORT("kernel32.dll", "OpenProcess", k32_OpenProcess);

static BOOL WINAPI k32_GetExitCodeProcess(HANDLE h, LPDWORD code)
{
    if (!k32_is_self_process(h))
        return FALSE;
    if (code)
        *code = STILL_ACTIVE;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetExitCodeProcess", k32_GetExitCodeProcess);

static BOOL WINAPI k32_CreateProcessA(LPCSTR app, LPSTR cmdline, LPSECURITY_ATTRIBUTES pa,
                                      LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags, LPVOID env,
                                      LPCSTR cwd, LPSTARTUPINFOA si, LPPROCESS_INFORMATION pi)
{
    WARN("CreateProcessA refused: app=%s cmdline=%s", app ? app : "(null)", cmdline ? cmdline : "(null)");
    rl_set_last_error(ERROR_FILE_NOT_FOUND);
    return FALSE;
}
RL_EXPORT("kernel32.dll", "CreateProcessA", k32_CreateProcessA);

static BOOL WINAPI k32_CreateProcessW(LPCWSTR app, LPWSTR cmdline, LPSECURITY_ATTRIBUTES pa,
                                      LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags, LPVOID env,
                                      LPCWSTR cwd, LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi)
{
    char a[1024] = "(null)", c[1024] = "(null)";
    if (app)
        rl_w2utf8(app, a, sizeof a);
    if (cmdline)
        rl_w2utf8(cmdline, c, sizeof c);
    WARN("CreateProcessW refused: app=%s cmdline=%s", a, c);
    rl_set_last_error(ERROR_FILE_NOT_FOUND);
    return FALSE;
}
RL_EXPORT("kernel32.dll", "CreateProcessW", k32_CreateProcessW);

/* Windows' default working set for a new process. */
static BOOL WINAPI k32_GetProcessWorkingSetSize(HANDLE h, SIZE_T *min, SIZE_T *max)
{
    if (!k32_is_self_process(h))
        return FALSE;
    if (min)
        *min = 204800;
    if (max)
        *max = 1413120;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetProcessWorkingSetSize", k32_GetProcessWorkingSetSize);

static BOOL WINAPI k32_GetProcessAffinityMask(HANDLE h, DWORD_PTR *proc, DWORD_PTR *sys)
{
    if (!k32_is_self_process(h))
        return FALSE;
    if (proc)
        *proc = k32_cpu_mask();
    if (sys)
        *sys = k32_cpu_mask();
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetProcessAffinityMask", k32_GetProcessAffinityMask);

#define NORMAL_PRIORITY_CLASS 0x20

static DWORD WINAPI k32_GetPriorityClass(HANDLE h)
{
    return k32_is_self_process(h) ? NORMAL_PRIORITY_CLASS : 0;
}
RL_EXPORT("kernel32.dll", "GetPriorityClass", k32_GetPriorityClass);

static BOOL WINAPI k32_SetPriorityClass(HANDLE h, DWORD cls)
{
    return k32_is_self_process(h);   /* accepted, not applied */
}
RL_EXPORT("kernel32.dll", "SetPriorityClass", k32_SetPriorityClass);

static DWORD WINAPI k32_GetCurrentProcessorNumber(void)
{
    return 0;
}
RL_EXPORT("kernel32.dll", "GetCurrentProcessorNumber", k32_GetCurrentProcessorNumber);

static BOOL WINAPI k32_FlushInstructionCache(HANDLE h, LPCVOID base, SIZE_T size)
{
    return TRUE;   /* x86 keeps instruction fetch coherent */
}
RL_EXPORT("kernel32.dll", "FlushInstructionCache", k32_FlushInstructionCache);

static UINT error_mode;

static UINT WINAPI k32_SetErrorMode(UINT mode)
{
    return __atomic_exchange_n(&error_mode, mode, __ATOMIC_SEQ_CST);
}
RL_EXPORT("kernel32.dll", "SetErrorMode", k32_SetErrorMode);

/* Only what the host CPU really has is reported: code that finds a feature
 * flag set will execute those instructions. */
static BOOL WINAPI k32_IsProcessorFeaturePresent(DWORD feature)
{
    __builtin_cpu_init();
    switch (feature) {
    case 2:  return TRUE;                                  /* PF_COMPARE_EXCHANGE_DOUBLE */
    case 3:  return __builtin_cpu_supports("mmx") != 0;    /* PF_MMX_INSTRUCTIONS_AVAILABLE */
    case 6:  return __builtin_cpu_supports("sse") != 0;    /* PF_XMMI_INSTRUCTIONS_AVAILABLE */
    case 8:  return TRUE;                                  /* PF_RDTSC_INSTRUCTION_AVAILABLE */
    case 10: return __builtin_cpu_supports("sse2") != 0;   /* PF_XMMI64_INSTRUCTIONS_AVAILABLE */
    case 13: return __builtin_cpu_supports("sse3") != 0;   /* PF_SSE3_INSTRUCTIONS_AVAILABLE */
    default: return FALSE;
    }
}
RL_EXPORT("kernel32.dll", "IsProcessorFeaturePresent", k32_IsProcessorFeaturePresent);

static BOOL WINAPI k32_GetProcessTimes(HANDLE h, FILETIME *creation, FILETIME *exit_time,
                                       FILETIME *kernel, FILETIME *user)
{
    if (!k32_is_self_process(h))
        return FALSE;
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    pthread_once(&process_once, process_init);
    if (creation) {
        creation->dwLowDateTime = (DWORD)process_start;
        creation->dwHighDateTime = (DWORD)(process_start >> 32);
    }
    if (exit_time)
        exit_time->dwLowDateTime = exit_time->dwHighDateTime = 0;
    ULONGLONG k = (ULONGLONG)ru.ru_stime.tv_sec * 10000000ULL + (ULONGLONG)ru.ru_stime.tv_usec * 10;
    ULONGLONG u = (ULONGLONG)ru.ru_utime.tv_sec * 10000000ULL + (ULONGLONG)ru.ru_utime.tv_usec * 10;
    if (kernel) {
        kernel->dwLowDateTime = (DWORD)k;
        kernel->dwHighDateTime = (DWORD)(k >> 32);
    }
    if (user) {
        user->dwLowDateTime = (DWORD)u;
        user->dwHighDateTime = (DWORD)(u >> 32);
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetProcessTimes", k32_GetProcessTimes);
