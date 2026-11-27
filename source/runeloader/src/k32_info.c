/* kernel32 environment, command line, startup info, system information,
 * version, memory status, FormatMessage and debugger helpers. */
#include "rl.h"
#include "k32nls.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/sysinfo.h>
#include <unistd.h>

extern char **environ;

/* ------------------------------------------------------------------ */
/* Command line and startup info                                       */
/* ------------------------------------------------------------------ */

static LPSTR WINAPI k32i_GetCommandLineA(void)
{
    static char empty[1];
    return rl_cmdline_a ? rl_cmdline_a : empty;
}
RL_EXPORT("kernel32.dll", "GetCommandLineA", k32i_GetCommandLineA);

static LPWSTR WINAPI k32i_GetCommandLineW(void)
{
    static WCHAR empty[1];
    return rl_cmdline_w ? rl_cmdline_w : empty;
}
RL_EXPORT("kernel32.dll", "GetCommandLineW", k32i_GetCommandLineW);

/* The CRT startup reads dwFlags/wShowWindow/cbReserved2 and nothing else of
 * use; a zeroed structure means "no inherited handles, default show state". */
static void WINAPI k32i_GetStartupInfoA(LPSTARTUPINFOA si)
{
    memset(si, 0, sizeof *si);
    si->cb = sizeof *si;
}
RL_EXPORT("kernel32.dll", "GetStartupInfoA", k32i_GetStartupInfoA);

static void WINAPI k32i_GetStartupInfoW(LPSTARTUPINFOW si)
{
    memset(si, 0, sizeof *si);
    si->cb = sizeof *si;
}
RL_EXPORT("kernel32.dll", "GetStartupInfoW", k32i_GetStartupInfoW);

/* ------------------------------------------------------------------ */
/* Environment                                                         */
/* ------------------------------------------------------------------ */

/* The variables themselves live in the core (rl_env_*), shared with the
 * C runtime; names are case-insensitive there. */

static char *a_to_utf8(LPCSTR a)
{
    size_t n = strlen(a) + 1;
    WCHAR *w = malloc(n * sizeof(WCHAR));
    if (!w)
        return NULL;
    rl_a2w(a, -1, w, n);
    char *u = rl_w2utf8_dup(w);
    free(w);
    return u;
}

/* Value of a host variable as UTF-16 or Windows-1252, with GetEnvironmentVariable's
 * size rules: the length without the terminator when it fits, otherwise the
 * size needed including it. */
static DWORD getenv_impl(const char *name, void *buf, DWORD size, int wide)
{
    const char *value = rl_env_get(name);
    WCHAR *w = value ? rl_utf82w_dup(value) : NULL;
    if (!value || !w) {
        free(w);
        rl_set_last_error(value ? ERROR_NOT_ENOUGH_MEMORY : ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    DWORD len = (DWORD)rl_wcslen(w);   /* ANSI output is one byte per unit */
    DWORD ret = len;
    if (size > len) {
        if (wide)
            memcpy(buf, w, ((size_t)len + 1) * sizeof(WCHAR));
        else
            rl_w2a(w, -1, buf, (size_t)len + 1);
    } else {
        ret = len + 1;
    }
    free(w);
    return ret;
}

static DWORD WINAPI k32i_GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD size)
{
    char *u = name ? a_to_utf8(name) : NULL;
    if (!u) {
        rl_set_last_error(ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    DWORD r = getenv_impl(u, buf, size, 0);
    free(u);
    return r;
}
RL_EXPORT("kernel32.dll", "GetEnvironmentVariableA", k32i_GetEnvironmentVariableA);

static DWORD WINAPI k32i_GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD size)
{
    char *u = name ? rl_w2utf8_dup(name) : NULL;
    if (!u) {
        rl_set_last_error(ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    DWORD r = getenv_impl(u, buf, size, 1);
    free(u);
    return r;
}
RL_EXPORT("kernel32.dll", "GetEnvironmentVariableW", k32i_GetEnvironmentVariableW);

/* value NULL deletes the variable. Names and values are UTF-8. */
static BOOL setenv_impl(const char *name, const char *value)
{
    if (!*name || strchr(name, '=')) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!value && !rl_env_get(name)) {
        rl_set_last_error(ERROR_ENVVAR_NOT_FOUND);
        return FALSE;
    }
    if (rl_env_set(name, value)) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    return TRUE;
}

static BOOL WINAPI k32i_SetEnvironmentVariableA(LPCSTR name, LPCSTR value)
{
    if (!name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    char *n = a_to_utf8(name), *v = value ? a_to_utf8(value) : NULL;
    BOOL ok = FALSE;
    if (n && (v || !value))
        ok = setenv_impl(n, v);
    else
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    free(n);
    free(v);
    return ok;
}
RL_EXPORT("kernel32.dll", "SetEnvironmentVariableA", k32i_SetEnvironmentVariableA);

static BOOL WINAPI k32i_SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value)
{
    if (!name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    char *n = rl_w2utf8_dup(name), *v = value ? rl_w2utf8_dup(value) : NULL;
    BOOL ok = FALSE;
    if (n && (v || !value))
        ok = setenv_impl(n, v);
    else
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    free(n);
    free(v);
    return ok;
}
RL_EXPORT("kernel32.dll", "SetEnvironmentVariableW", k32i_SetEnvironmentVariableW);

/* NAME=VALUE\0NAME=VALUE\0\0, converted from the host's UTF-8. The block
 * is sized for the worst case (one unit per UTF-8 byte). */
static void *env_block(int wide)
{
    char **env = rl_env_snapshot();
    size_t total = 1;
    for (char **e = env; e && *e; e++)
        total += strlen(*e) + 1;
    void *block = calloc(total + 1, wide ? sizeof(WCHAR) : 1);
    if (block) {
        size_t pos = 0;
        for (char **e = env; e && *e; e++) {
            if (!strchr(*e, '='))
                continue;
            WCHAR *w = rl_utf82w_dup(*e);
            if (!w)
                continue;
            size_t n = rl_wcslen(w);
            if (wide)
                memcpy((WCHAR *)block + pos, w, (n + 1) * sizeof(WCHAR));
            else
                rl_w2a(w, -1, (char *)block + pos, n + 1);
            pos += n + 1;
            free(w);
        }
    }
    rl_env_snapshot_free(env);
    return block;
}

static LPSTR WINAPI k32i_GetEnvironmentStringsA(void) { return env_block(0); }
RL_EXPORT("kernel32.dll", "GetEnvironmentStrings", k32i_GetEnvironmentStringsA);
RL_EXPORT("kernel32.dll", "GetEnvironmentStringsA", k32i_GetEnvironmentStringsA);

static LPWSTR WINAPI k32i_GetEnvironmentStringsW(void) { return env_block(1); }
RL_EXPORT("kernel32.dll", "GetEnvironmentStringsW", k32i_GetEnvironmentStringsW);

static BOOL WINAPI k32i_FreeEnvironmentStringsA(LPSTR block)
{
    free(block);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "FreeEnvironmentStringsA", k32i_FreeEnvironmentStringsA);

static BOOL WINAPI k32i_FreeEnvironmentStringsW(LPWSTR block)
{
    free(block);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "FreeEnvironmentStringsW", k32i_FreeEnvironmentStringsW);

/* Expands %NAME% references; unknown names stay as written. Returns a
 * malloc'd string and its length. */
static WCHAR *expand_env(LPCWSTR src, size_t *outlen)
{
    size_t cap = rl_wcslen(src) + 64, n = 0;
    WCHAR *out = malloc(cap * sizeof(WCHAR));
    if (!out)
        return NULL;
#define EPUT(c) do { if (n + 1 >= cap) { cap *= 2; WCHAR *t_ = realloc(out, cap * sizeof(WCHAR)); \
                       if (!t_) { free(out); return NULL; } out = t_; } out[n++] = (c); } while (0)
    for (size_t i = 0; src[i]; i++) {
        if (src[i] == '%') {
            size_t j = i + 1;
            while (src[j] && src[j] != '%')
                j++;
            if (src[j] == '%' && j > i + 1) {
                WCHAR *name = malloc((j - i) * sizeof(WCHAR));
                if (!name) {
                    free(out);
                    return NULL;
                }
                memcpy(name, src + i + 1, (j - i - 1) * sizeof(WCHAR));
                name[j - i - 1] = 0;
                char *u = rl_w2utf8_dup(name);
                free(name);
                const char *value = u ? rl_env_get(u) : NULL;
                WCHAR *val = value ? rl_utf82w_dup(value) : NULL;
                free(u);
                if (val) {
                    for (WCHAR *p = val; *p; p++)
                        EPUT(*p);
                    free(val);
                    i = j;
                    continue;
                }
            }
        }
        EPUT(src[i]);
    }
#undef EPUT
    out[n] = 0;
    *outlen = n;
    return out;
}

static DWORD WINAPI k32i_ExpandEnvironmentStringsW(LPCWSTR src, LPWSTR dst, DWORD size)
{
    if (!src) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    size_t n;
    WCHAR *out = expand_env(src, &n);
    if (!out) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    if (dst && size > n)
        memcpy(dst, out, (n + 1) * sizeof(WCHAR));
    free(out);
    return (DWORD)n + 1;
}
RL_EXPORT("kernel32.dll", "ExpandEnvironmentStringsW", k32i_ExpandEnvironmentStringsW);

static DWORD WINAPI k32i_ExpandEnvironmentStringsA(LPCSTR src, LPSTR dst, DWORD size)
{
    if (!src) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    size_t sn = strlen(src) + 1, n;
    WCHAR *w = malloc(sn * sizeof(WCHAR));
    if (!w) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    rl_a2w(src, -1, w, sn);
    WCHAR *out = expand_env(w, &n);
    free(w);
    if (!out) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    if (dst && size > n)
        rl_w2a(out, -1, dst, n + 1);
    free(out);
    return (DWORD)n + 1;
}
RL_EXPORT("kernel32.dll", "ExpandEnvironmentStringsA", k32i_ExpandEnvironmentStringsA);

/* ------------------------------------------------------------------ */
/* Computer name                                                       */
/* ------------------------------------------------------------------ */

/* Upper-case host name up to the first dot, at most 15 characters. */
static size_t computer_name(char *out)
{
    char host[256] = "";
    gethostname(host, sizeof host - 1);
    size_t n = 0;
    for (; host[n] && host[n] != '.' && n < MAX_COMPUTERNAME_LENGTH; n++) {
        char c = host[n];
        out[n] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    if (!n) {
        strcpy(out, "RUNELOADER");
        n = 10;
    }
    out[n] = 0;
    return n;
}

static BOOL WINAPI k32i_GetComputerNameA(LPSTR buf, LPDWORD size)
{
    char name[MAX_COMPUTERNAME_LENGTH + 1];
    if (!buf || !size) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    size_t n = computer_name(name);
    if (*size < n + 1) {
        *size = (DWORD)n + 1;
        rl_set_last_error(ERROR_BUFFER_OVERFLOW);
        return FALSE;
    }
    memcpy(buf, name, n + 1);
    *size = (DWORD)n;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetComputerNameA", k32i_GetComputerNameA);

static BOOL WINAPI k32i_GetComputerNameW(LPWSTR buf, LPDWORD size)
{
    char name[MAX_COMPUTERNAME_LENGTH + 1];
    if (!buf || !size) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    size_t n = computer_name(name);
    if (*size < n + 1) {
        *size = (DWORD)n + 1;
        rl_set_last_error(ERROR_BUFFER_OVERFLOW);
        return FALSE;
    }
    for (size_t i = 0; i <= n; i++)
        buf[i] = (unsigned char)name[i];
    *size = (DWORD)n;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetComputerNameW", k32i_GetComputerNameW);

/* ------------------------------------------------------------------ */
/* Version                                                             */
/* ------------------------------------------------------------------ */

/* Windows XP SP3. High word of GetVersion is the build; bit 31 clear = NT. */
static DWORD WINAPI k32i_GetVersion(void)
{
    return ((DWORD)RL_WIN_BUILD << 16) | (RL_WIN_MINOR << 8) | RL_WIN_MAJOR;
}
RL_EXPORT("kernel32.dll", "GetVersion", k32i_GetVersion);

static void fill_ex_fields(WORD *spmajor, WORD *spminor, WORD *suite, BYTE *product, BYTE *reserved)
{
    *spmajor = RL_WIN_SP;
    *spminor = 0;
    *suite = VER_SUITE_SINGLEUSERTS;
    *product = VER_NT_WORKSTATION;
    *reserved = 0;
}

static BOOL WINAPI k32i_GetVersionExA(OSVERSIONINFOA *vi)
{
    if (!vi || (vi->dwOSVersionInfoSize != sizeof(OSVERSIONINFOA) &&
                vi->dwOSVersionInfoSize != sizeof(OSVERSIONINFOEXA))) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    DWORD size = vi->dwOSVersionInfoSize;
    memset(vi, 0, size);
    vi->dwOSVersionInfoSize = size;
    vi->dwMajorVersion = RL_WIN_MAJOR;
    vi->dwMinorVersion = RL_WIN_MINOR;
    vi->dwBuildNumber = RL_WIN_BUILD;
    vi->dwPlatformId = VER_PLATFORM_WIN32_NT;
    strcpy(vi->szCSDVersion, "Service Pack 3");
    if (size == sizeof(OSVERSIONINFOEXA)) {
        OSVERSIONINFOEXA *ex = (OSVERSIONINFOEXA *)vi;
        fill_ex_fields(&ex->wServicePackMajor, &ex->wServicePackMinor, &ex->wSuiteMask,
                       &ex->wProductType, &ex->wReserved);
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetVersionExA", k32i_GetVersionExA);

static BOOL WINAPI k32i_GetVersionExW(OSVERSIONINFOW *vi)
{
    if (!vi || (vi->dwOSVersionInfoSize != sizeof(OSVERSIONINFOW) &&
                vi->dwOSVersionInfoSize != sizeof(OSVERSIONINFOEXW))) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    DWORD size = vi->dwOSVersionInfoSize;
    memset(vi, 0, size);
    vi->dwOSVersionInfoSize = size;
    vi->dwMajorVersion = RL_WIN_MAJOR;
    vi->dwMinorVersion = RL_WIN_MINOR;
    vi->dwBuildNumber = RL_WIN_BUILD;
    vi->dwPlatformId = VER_PLATFORM_WIN32_NT;
    rl_a2w("Service Pack 3", -1, vi->szCSDVersion, 128);
    if (size == sizeof(OSVERSIONINFOEXW)) {
        OSVERSIONINFOEXW *ex = (OSVERSIONINFOEXW *)vi;
        fill_ex_fields(&ex->wServicePackMajor, &ex->wServicePackMinor, &ex->wSuiteMask,
                       &ex->wProductType, &ex->wReserved);
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetVersionExW", k32i_GetVersionExW);

/* The game asks whether it runs on at least some version; XP SP3 is what
 * it was built for, so every check passes. */
static BOOL WINAPI k32i_VerifyVersionInfoW(OSVERSIONINFOEXW *vi, DWORD mask, ULONGLONG cond)
{
    return TRUE;
}
RL_EXPORT("kernel32.dll", "VerifyVersionInfoW", k32i_VerifyVersionInfoW);

static BOOL WINAPI k32i_VerifyVersionInfoA(OSVERSIONINFOEXA *vi, DWORD mask, ULONGLONG cond)
{
    return TRUE;
}
RL_EXPORT("kernel32.dll", "VerifyVersionInfoA", k32i_VerifyVersionInfoA);

/* ------------------------------------------------------------------ */
/* System information and memory                                       */
/* ------------------------------------------------------------------ */

#define USER_ADDR_MIN 0x10000u
#define USER_ADDR_MAX 0x7ffeffffu
#define MEM_32BIT_CAP 0x7fff0000u   /* XP gives non-large-address-aware apps 2 GB */

static void system_info(LPSYSTEM_INFO si)
{
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if (cpus < 1)
        cpus = 1;
    if (cpus > 8)
        cpus = 8;
    memset(si, 0, sizeof *si);
    si->wProcessorArchitecture = 0;              /* PROCESSOR_ARCHITECTURE_INTEL */
    si->dwPageSize = 4096;
    si->lpMinimumApplicationAddress = (LPVOID)(uintptr_t)USER_ADDR_MIN;
    si->lpMaximumApplicationAddress = (LPVOID)(uintptr_t)USER_ADDR_MAX;
    si->dwActiveProcessorMask = (DWORD_PTR)((1u << cpus) - 1);
    si->dwNumberOfProcessors = (DWORD)cpus;
    si->dwProcessorType = 586;                   /* PROCESSOR_INTEL_PENTIUM */
    si->dwAllocationGranularity = 65536;
    si->wProcessorLevel = 6;
    si->wProcessorRevision = 0x0f0b;
}

static void WINAPI k32i_GetSystemInfo(LPSYSTEM_INFO si) { system_info(si); }
RL_EXPORT("kernel32.dll", "GetSystemInfo", k32i_GetSystemInfo);
RL_EXPORT("kernel32.dll", "GetNativeSystemInfo", k32i_GetSystemInfo);

/* kB value of a /proc/meminfo field, or -1. */
static long long meminfo_kb(const char *key)
{
    FILE *f = fopen("/proc/meminfo", "r");
    char line[128];
    long long v = -1;
    size_t kl = strlen(key);
    while (f && fgets(line, sizeof line, f)) {
        if (!strncmp(line, key, kl) && line[kl] == ':') {
            v = atoll(line + kl + 1);
            break;
        }
    }
    if (f)
        fclose(f);
    return v;
}

/* Address space in use by this process, in bytes (-1 if unknown). */
static long long vm_size(void)
{
    FILE *f = fopen("/proc/self/statm", "r");
    long long pages = -1;
    if (f) {
        if (fscanf(f, "%lld", &pages) != 1)
            pages = -1;
        fclose(f);
    }
    return pages < 0 ? -1 : pages * 4096;
}

/* Gathers the figures once for both GlobalMemoryStatus variants (bytes). */
struct meminfo {
    ULONGLONG phys, avail_phys, page, avail_page, virt, avail_virt;
};

static void read_meminfo(struct meminfo *m)
{
    struct sysinfo si;
    memset(&si, 0, sizeof si);
    sysinfo(&si);
    unsigned long long unit = si.mem_unit ? si.mem_unit : 1;
    m->phys = (ULONGLONG)si.totalram * unit;
    long long avail_kb = meminfo_kb("MemAvailable");   /* free RAM alone ignores reclaimable cache */
    m->avail_phys = avail_kb >= 0 ? (ULONGLONG)avail_kb * 1024
                                  : ((ULONGLONG)si.freeram + si.bufferram) * unit;
    if (m->avail_phys > m->phys)
        m->avail_phys = m->phys;
    m->page = m->phys + (ULONGLONG)si.totalswap * unit;
    m->avail_page = m->avail_phys + (ULONGLONG)si.freeswap * unit;
    m->virt = USER_ADDR_MAX - USER_ADDR_MIN + 1;
    long long used = vm_size();
    ULONGLONG floor = 64ull << 20;                     /* never report less than 64 MB free */
    m->avail_virt = (used < 0 || (ULONGLONG)used + floor > m->virt) ? floor : m->virt - (ULONGLONG)used;
}

static DWORD mem_load(ULONGLONG total, ULONGLONG avail)
{
    return total ? (DWORD)((total - avail) * 100 / total) : 0;
}

static DWORD cap32(ULONGLONG v)
{
    return v > MEM_32BIT_CAP ? MEM_32BIT_CAP : (DWORD)v;
}

static void WINAPI k32i_GlobalMemoryStatus(LPMEMORYSTATUS ms)
{
    struct meminfo m;
    read_meminfo(&m);
    ms->dwLength = sizeof *ms;
    ms->dwTotalPhys = cap32(m.phys);
    ms->dwAvailPhys = cap32(m.avail_phys);
    /* Keep avail <= total after capping. */
    if (ms->dwAvailPhys > ms->dwTotalPhys)
        ms->dwAvailPhys = ms->dwTotalPhys;
    ms->dwMemoryLoad = mem_load(m.phys, m.avail_phys);
    ms->dwTotalPageFile = cap32(m.page);
    ms->dwAvailPageFile = cap32(m.avail_page);
    ms->dwTotalVirtual = (SIZE_T)m.virt;
    ms->dwAvailVirtual = (SIZE_T)m.avail_virt;
}
RL_EXPORT("kernel32.dll", "GlobalMemoryStatus", k32i_GlobalMemoryStatus);

static BOOL WINAPI k32i_GlobalMemoryStatusEx(MEMORYSTATUSEX *ms)
{
    if (!ms || ms->dwLength != sizeof *ms) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    struct meminfo m;
    read_meminfo(&m);
    ms->dwMemoryLoad = mem_load(m.phys, m.avail_phys);
    ms->ullTotalPhys = m.phys;
    ms->ullAvailPhys = m.avail_phys;
    ms->ullTotalPageFile = m.page;
    ms->ullAvailPageFile = m.avail_page;
    ms->ullTotalVirtual = m.virt;
    ms->ullAvailVirtual = m.avail_virt;
    ms->ullAvailExtendedVirtual = 0;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GlobalMemoryStatusEx", k32i_GlobalMemoryStatusEx);

/* ------------------------------------------------------------------ */
/* Debugger helpers                                                    */
/* ------------------------------------------------------------------ */

static BOOL WINAPI k32i_IsDebuggerPresent(void) { return FALSE; }
RL_EXPORT("kernel32.dll", "IsDebuggerPresent", k32i_IsDebuggerPresent);

static void log_debug_string(const char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r'))
        n--;
    if (n)
        rl_log(RL_LOG_INFO, "OutputDebugString: %.*s", (int)n, s);
}

static void WINAPI k32i_OutputDebugStringA(LPCSTR s)
{
    if (s)
        log_debug_string(s);
}
RL_EXPORT("kernel32.dll", "OutputDebugStringA", k32i_OutputDebugStringA);

static void WINAPI k32i_OutputDebugStringW(LPCWSTR s)
{
    char *u = s ? rl_w2utf8_dup(s) : NULL;
    if (u)
        log_debug_string(u);
    free(u);
}
RL_EXPORT("kernel32.dll", "OutputDebugStringW", k32i_OutputDebugStringW);

/* Without a debugger the breakpoint exception would end the process;
 * report where it came from and carry on. */
static __attribute__((noinline)) void WINAPI k32i_DebugBreak(void)
{
    char where[96];
    ERR("DebugBreak called from %s", rl_addr_desc(__builtin_return_address(0), where, sizeof where));
}
RL_EXPORT("kernel32.dll", "DebugBreak", k32i_DebugBreak);

static void WINAPI k32i_FatalAppExitA(UINT action, LPCSTR msg)
{
    rl_fatal("FatalAppExit: %s", msg ? msg : "(null)");
}
RL_EXPORT("kernel32.dll", "FatalAppExitA", k32i_FatalAppExitA);

static void WINAPI k32i_FatalAppExitW(UINT action, LPCWSTR msg)
{
    char *u = msg ? rl_w2utf8_dup(msg) : NULL;
    rl_fatal("FatalAppExit: %s", u ? u : "(null)");
}
RL_EXPORT("kernel32.dll", "FatalAppExitW", k32i_FatalAppExitW);

/* ------------------------------------------------------------------ */
/* FormatMessage                                                       */
/* ------------------------------------------------------------------ */

#define FORMAT_MESSAGE_ALLOCATE_BUFFER 0x0100
#define FORMAT_MESSAGE_IGNORE_INSERTS  0x0200
#define FORMAT_MESSAGE_FROM_STRING     0x0400
#define FORMAT_MESSAGE_FROM_HMODULE    0x0800
#define FORMAT_MESSAGE_FROM_SYSTEM     0x1000
#define FORMAT_MESSAGE_ARGUMENT_ARRAY  0x2000
#define FORMAT_MESSAGE_MAX_WIDTH_MASK  0x00ff

#define LMEM_ZEROINIT 0x40

/* English texts of the common system error codes (no trailing CRLF). */
static const struct { DWORD id; const char *text; } sys_messages[] = {
    { 0, "The operation completed successfully." },
    { 1, "Incorrect function." },
    { 2, "The system cannot find the file specified." },
    { 3, "The system cannot find the path specified." },
    { 4, "The system cannot open the file." },
    { 5, "Access is denied." },
    { 6, "The handle is invalid." },
    { 8, "Not enough storage is available to process this command." },
    { 13, "The data is invalid." },
    { 14, "Not enough storage is available to complete this operation." },
    { 15, "The system cannot find the drive specified." },
    { 16, "The directory cannot be removed." },
    { 17, "The system cannot move the file to a different disk drive." },
    { 18, "There are no more files." },
    { 19, "The media is write protected." },
    { 21, "The device is not ready." },
    { 23, "Data error (cyclic redundancy check)." },
    { 29, "The system cannot write to the specified device." },
    { 30, "The system cannot read from the specified device." },
    { 31, "A device attached to the system is not functioning." },
    { 32, "The process cannot access the file because it is being used by another process." },
    { 33, "The process cannot access the file because another process has locked a portion of the file." },
    { 38, "Reached the end of the file." },
    { 39, "The disk is full." },
    { 50, "The request is not supported." },
    { 53, "The network path was not found." },
    { 65, "Network access is denied." },
    { 67, "The network name cannot be found." },
    { 80, "The file exists." },
    { 82, "The directory or file cannot be created." },
    { 87, "The parameter is incorrect." },
    { 109, "The pipe has been ended." },
    { 111, "The file name is too long." },
    { 112, "There is not enough space on the disk." },
    { 120, "This function is not supported on this system." },
    { 122, "The data area passed to a system call is too small." },
    { 123, "The filename, directory name, or volume label syntax is incorrect." },
    { 126, "The specified module could not be found." },
    { 127, "The specified procedure could not be found." },
    { 145, "The directory is not empty." },
    { 183, "Cannot create a file when that file already exists." },
    { 203, "The system could not find the environment option that was entered." },
    { 206, "The filename or extension is too long." },
    { 234, "More data is available." },
    { 258, "The wait operation timed out." },
    { 259, "No more data is available." },
    { 267, "The directory name is invalid." },
    { 298, "Too many posts were made to a semaphore." },
    { 317, "The system cannot find message text for message number 0x%1 in the message file for %2." },
    { 487, "Attempt to access invalid address." },
    { 534, "Arithmetic result exceeded 32 bits." },
    { 740, "The requested operation requires elevation." },
    { 998, "Invalid access to memory location." },
    { 999, "Error performing inpage operation." },
    { 1004, "Invalid flags." },
    { 1113, "No mapping for the Unicode character exists in the target multi-byte code page." },
    { 1114, "A dynamic link library (DLL) initialization routine failed." },
    { 1168, "Element not found." },
    { 1223, "The operation was canceled by the user." },
    { 1400, "Invalid window handle." },
    { 1410, "Class already exists." },
    { 1411, "Class does not exist." },
    { 1450, "Insufficient system resources exist to complete the requested service." },
    { 1455, "The paging file is too small for this operation to complete." },
    { 1813, "The specified resource type cannot be found in the image file." },
    { 1814, "The specified resource name cannot be found in the image file." },
    { 1815, "The specified resource language ID cannot be found in the image file." },
    { 0x80004001, "Not implemented" },
    { 0x80004002, "No such interface supported" },
    { 0x80004003, "Invalid pointer" },
    { 0x80004004, "Operation aborted" },
    { 0x80004005, "Unspecified error" },
    { 0x8000ffff, "Catastrophic failure" },
};

static const char *sys_message(DWORD id)
{
    if ((id >> 16) == 0x8007)                    /* HRESULT_FROM_WIN32 */
        id &= 0xffff;
    for (size_t i = 0; i < sizeof sys_messages / sizeof sys_messages[0]; i++)
        if (sys_messages[i].id == id)
            return sys_messages[i].text;
    return NULL;
}

struct wbuf { WCHAR *p; size_t n, cap; int fail; };

static void wb_put(struct wbuf *b, WCHAR c)
{
    if (b->fail)
        return;
    if (b->n + 1 >= b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 128;
        WCHAR *t = realloc(b->p, cap * sizeof(WCHAR));
        if (!t) {
            b->fail = 1;
            return;
        }
        b->p = t;
        b->cap = cap;
    }
    b->p[b->n++] = c;
}

/* An insert's printf-style picture ("-10s", "08x", "ls"), applied to one
 * 32-bit argument. wide_s says what plain %s means: the W API's strings are
 * UTF-16, the A API's are ANSI; %S is the other kind, %hs ANSI, %ls UTF-16. */
static void put_insert(struct wbuf *b, const WCHAR *spec, size_t speclen, DWORD_PTR arg, int wide_s)
{
    char flags[8] = "";
    int nf = 0, width = 0, prec = -1;
    size_t i = 0;
    while (i < speclen && strchr("-+ #0", (int)spec[i]) && spec[i] < 0x80 && nf < 7)
        flags[nf++] = (char)spec[i++];
    flags[nf] = 0;
    while (i < speclen && spec[i] >= '0' && spec[i] <= '9')
        width = width * 10 + (spec[i++] - '0');
    if (i < speclen && spec[i] == '.') {
        prec = 0;
        for (i++; i < speclen && spec[i] >= '0' && spec[i] <= '9'; i++)
            prec = prec * 10 + (spec[i] - '0');
    }
    int mod = 0;                                 /* 'h', 'l' or 0 */
    while (i < speclen && (spec[i] == 'h' || spec[i] == 'l' || spec[i] == 'w' || spec[i] == 'I' ||
                           spec[i] == 'L')) {
        mod = spec[i] == 'h' ? 'h' : 'l';
        i++;
        if (spec[i - 1] == 'I')
            while (i < speclen && spec[i] >= '0' && spec[i] <= '9')
                i++;
    }
    WCHAR type = i < speclen ? spec[i] : 's';
    int left = strchr(flags, '-') != NULL;
    WCHAR tmp[512];
    size_t len = 0;
    if (type == 's' || type == 'S' || type == 'c' || type == 'C') {
        int is_wide = (type == 's' || type == 'c') ? wide_s : !wide_s;
        if (mod == 'h')
            is_wide = 0;
        else if (mod == 'l')
            is_wide = 1;
        if (type == 'c' || type == 'C') {
            tmp[len++] = is_wide ? (WCHAR)arg : rl_cp1252_to_wc((unsigned char)arg);
        } else if (!arg) {
            for (const char *p = "(null)"; *p; p++)
                tmp[len++] = (unsigned char)*p;
        } else {
            for (size_t k = 0; len < 511 && (prec < 0 || (int)k < prec); k++) {
                WCHAR c = is_wide ? ((const WCHAR *)arg)[k] : rl_cp1252_to_wc(((const unsigned char *)arg)[k]);
                if (!c)
                    break;
                tmp[len++] = c;
            }
        }
    } else {
        char fmt[24], num[96], wstr[12] = "";
        if (width)
            snprintf(wstr, sizeof wstr, "%d", width);
        snprintf(fmt, sizeof fmt, "%%%s%s%s%c", flags, wstr, prec >= 0 ? ".*" : "",
                 type == 'p' ? 'X' : (char)type);
        if (type == 'd' || type == 'i')
            prec >= 0 ? snprintf(num, sizeof num, fmt, prec, (int)arg) : snprintf(num, sizeof num, fmt, (int)arg);
        else
            prec >= 0 ? snprintf(num, sizeof num, fmt, prec, (unsigned)arg) : snprintf(num, sizeof num, fmt, (unsigned)arg);
        for (const char *p = num; *p && len < 511; p++)
            tmp[len++] = (unsigned char)*p;
        width = 0;                               /* snprintf already padded */
    }
    for (int pad = width - (int)len; !left && pad > 0; pad--)
        wb_put(b, ' ');
    for (size_t k = 0; k < len; k++)
        wb_put(b, tmp[k]);
    for (int pad = width - (int)len; left && pad > 0; pad--)
        wb_put(b, ' ');
}

/* Expands %n inserts and escapes in a message definition into b. Sets
 * *no_crlf when the text ends with %0. */
static void expand_message(struct wbuf *b, const WCHAR *src, DWORD flags, const DWORD_PTR *argv,
                           int wide_s, int *no_crlf)
{
    for (size_t i = 0; src[i]; i++) {
        WCHAR c = src[i];
        if (c == '%') {
            WCHAR n = src[i + 1];
            if (n >= '1' && n <= '9') {
                int idx = n - '0';
                i += 1;
                if (src[i + 1] >= '0' && src[i + 1] <= '9')
                    idx = idx * 10 + (src[++i] - '0');
                const WCHAR *spec = NULL;
                size_t speclen = 0;
                if (src[i + 1] == '!') {
                    spec = src + i + 2;
                    const WCHAR *end = spec;
                    while (*end && *end != '!')
                        end++;
                    speclen = (size_t)(end - spec);
                    i += 2 + speclen;            /* lands on the closing '!' (or the end) */
                    if (!*end)
                        i--;
                }
                if (!argv) {
                    FIXME("FormatMessage: insert %%%d without arguments", idx);
                    continue;
                }
                static const WCHAR dflt[] = { 's', 0 };
                put_insert(b, spec ? spec : dflt, spec ? speclen : 1, argv[idx - 1], wide_s);
                continue;
            }
            switch (n) {
            case 0: return;                      /* lone '%' at the end */
            case '0': *no_crlf = 1; return;
            case 'n': wb_put(b, '\r'); wb_put(b, '\n'); break;
            case 'r': wb_put(b, '\r'); break;
            case 't': wb_put(b, '\t'); break;
            default: wb_put(b, n); break;        /* %%, "% ", %., %! */
            }
            i++;
        } else if ((c == '\r' || c == '\n') && (flags & FORMAT_MESSAGE_MAX_WIDTH_MASK)) {
            /* A width limit means "ignore regular line breaks". */
            if (c == '\r' && src[i + 1] == '\n')
                i++;
            wb_put(b, ' ');
        } else {
            wb_put(b, c);
        }
    }
}

static void *local_alloc(size_t bytes)
{
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", "LocalAlloc", 0);
    if (e)
        return ((HLOCAL (WINAPI *)(UINT, SIZE_T))e->addr)(LMEM_ZEROINIT, bytes);
    FIXME("FormatMessage: kernel32!LocalAlloc is not available, using malloc");
    return calloc(1, bytes);
}

static DWORD format_message(int wide, DWORD flags, LPCVOID source, DWORD id, DWORD lang,
                            void *buffer, DWORD nsize, void *args)
{
    int from_string = !!(flags & FORMAT_MESSAGE_FROM_STRING);
    int from_system = !!(flags & FORMAT_MESSAGE_FROM_SYSTEM);
    int from_module = !!(flags & FORMAT_MESSAGE_FROM_HMODULE);
    int alloc = !!(flags & FORMAT_MESSAGE_ALLOCATE_BUFFER);
    if ((from_string && (from_system || from_module)) || (from_string && !source) ||
        !buffer) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }

    /* The template, as UTF-16. */
    WCHAR *tmpl = NULL;
    if (from_string) {
        if (wide) {
            tmpl = rl_wcsdup(source);
        } else {
            size_t n = strlen(source) + 1;
            tmpl = malloc(n * sizeof(WCHAR));
            if (tmpl)
                rl_a2w(source, -1, tmpl, n);
        }
    } else if (from_system) {
        const char *text = sys_message(id);
        if (text) {
            size_t n = strlen(text) + 1;
            tmpl = malloc(n * sizeof(WCHAR));
            if (tmpl)
                rl_a2w(text, -1, tmpl, n);
        } else {
            if (!alloc && nsize)
                wide ? (void)(((WCHAR *)buffer)[0] = 0) : (void)(((char *)buffer)[0] = 0);
            rl_set_last_error(ERROR_MR_MID_NOT_FOUND);
            return 0;
        }
    } else {
        /* Message-table resources of loaded modules are not parsed. */
        FIXME("FormatMessage: message tables (FROM_HMODULE) are not supported");
        rl_set_last_error(ERROR_RESOURCE_TYPE_NOT_FOUND);
        return 0;
    }
    if (!tmpl) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }

    struct wbuf b = { 0 };
    int no_crlf = 0;
    if (flags & FORMAT_MESSAGE_IGNORE_INSERTS) {
        for (const WCHAR *p = tmpl; *p; p++)
            wb_put(&b, *p);
    } else {
        const DWORD_PTR *argv = NULL;
        if (args)
            argv = (flags & FORMAT_MESSAGE_ARGUMENT_ARRAY) ? (const DWORD_PTR *)args
                                                           : *(const DWORD_PTR *const *)args;
        expand_message(&b, tmpl, flags, argv, wide, &no_crlf);
    }
    free(tmpl);
    /* System messages end with a line break unless the caller asked for one-line output. */
    if (from_system && !no_crlf && !(flags & FORMAT_MESSAGE_MAX_WIDTH_MASK)) {
        wb_put(&b, '\r');
        wb_put(&b, '\n');
    }
    if (b.fail || (!b.p && (b.p = calloc(1, sizeof(WCHAR))) == NULL)) {
        free(b.p);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    b.p[b.n] = 0;
    size_t len = b.n;

    DWORD result = 0;
    if (alloc) {
        size_t units = len + 1 > nsize ? len + 1 : nsize;
        void *mem = local_alloc(units * (wide ? sizeof(WCHAR) : 1));
        if (!mem) {
            rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        } else {
            if (wide)
                memcpy(mem, b.p, (len + 1) * sizeof(WCHAR));
            else
                rl_w2a(b.p, -1, mem, len + 1);
            *(void **)buffer = mem;
            result = (DWORD)len;
        }
    } else if (len + 1 > nsize) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    } else {
        if (wide)
            memcpy(buffer, b.p, (len + 1) * sizeof(WCHAR));
        else
            rl_w2a(b.p, -1, buffer, len + 1);
        result = (DWORD)len;
    }
    free(b.p);
    return result;
}

static DWORD WINAPI k32i_FormatMessageA(DWORD flags, LPCVOID source, DWORD id, DWORD lang,
                                        LPSTR buffer, DWORD size, void *args)
{
    return format_message(0, flags, source, id, lang, buffer, size, args);
}
RL_EXPORT("kernel32.dll", "FormatMessageA", k32i_FormatMessageA);

static DWORD WINAPI k32i_FormatMessageW(DWORD flags, LPCVOID source, DWORD id, DWORD lang,
                                        LPWSTR buffer, DWORD size, void *args)
{
    return format_message(1, flags, source, id, lang, buffer, size, args);
}
RL_EXPORT("kernel32.dll", "FormatMessageW", k32i_FormatMessageW);
