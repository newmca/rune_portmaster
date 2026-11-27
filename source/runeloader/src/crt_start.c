/* msvcr90: process startup and shutdown support. Every game module carries a
 * statically linked CRT startup that calls these (_initterm, __getmainargs,
 * __dllonexit, ...), plus errno, locks, signal and thread helpers. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

/* ---- errno ---- */

__thread int crt_errno;
static __thread int crt_doserrno;

void crt_set_errno_host(int e)
{
    switch (e) {
    case ENOTEMPTY: crt_errno = CRT_ENOTEMPTY; break;
    case ENAMETOOLONG: crt_errno = CRT_ENAMETOOLONG; break;
    case EILSEQ: crt_errno = CRT_EILSEQ; break;
    case EROFS: crt_errno = CRT_EACCES; break;
    default: crt_errno = (e > 0 && e <= CRT_ERANGE) ? e : CRT_EINVAL; break;
    }
}

static int *CDECL crt_errno_fn(void) { return &crt_errno; }
RL_EXPORT("msvcr90.dll", "_errno", crt_errno_fn);

static unsigned long *CDECL crt_doserrno_fn(void) { return (unsigned long *)&crt_doserrno; }
RL_EXPORT("msvcr90.dll", "__doserrno", crt_doserrno_fn);

static int CDECL crt_get_errno(int *out)
{
    if (!out) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    *out = crt_errno;
    return 0;
}
RL_EXPORT("msvcr90.dll", "_get_errno", crt_get_errno);

static int CDECL crt_set_errno(int v)
{
    crt_errno = v;
    return 0;
}
RL_EXPORT("msvcr90.dll", "_set_errno", crt_set_errno);

/* ---- Heap helper ---- */

void *crt_alloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p)
        rl_fatal("msvcr90: out of memory allocating %u bytes", (unsigned)n);
    return p;
}

/* ---- _lock/_unlock: recursive mutexes, one per lock number ---- */

#define CRT_NLOCKS 128
static pthread_mutex_t crt_locks[CRT_NLOCKS];
static pthread_once_t crt_locks_once = PTHREAD_ONCE_INIT;

static void init_locks(void)
{
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    for (int i = 0; i < CRT_NLOCKS; i++)
        pthread_mutex_init(&crt_locks[i], &attr);
    pthread_mutexattr_destroy(&attr);
}

static void CDECL crt_lock(int n)
{
    pthread_once(&crt_locks_once, init_locks);
    if (n < 0 || n >= CRT_NLOCKS)
        rl_fatal("msvcr90: _lock(%d) out of range", n);
    pthread_mutex_lock(&crt_locks[n]);
}
RL_EXPORT("msvcr90.dll", "_lock", crt_lock);

static void CDECL crt_unlock(int n)
{
    pthread_once(&crt_locks_once, init_locks);
    if (n < 0 || n >= CRT_NLOCKS)
        rl_fatal("msvcr90: _unlock(%d) out of range", n);
    pthread_mutex_unlock(&crt_locks[n]);
}
RL_EXPORT("msvcr90.dll", "_unlock", crt_unlock);

/* ---- _initterm ---- */

typedef void (CDECL *crt_pvfv)(void);
typedef int (CDECL *crt_pifv)(void);

static void CDECL crt_initterm(crt_pvfv *begin, crt_pvfv *end)
{
    for (; begin < end; begin++)
        if (*begin)
            (*begin)();
}
RL_EXPORT("msvcr90.dll", "_initterm", crt_initterm);

static int CDECL crt_initterm_e(crt_pifv *begin, crt_pifv *end)
{
    for (; begin < end; begin++) {
        if (!*begin)
            continue;
        int r = (*begin)();
        if (r)
            return r;
    }
    return 0;
}
RL_EXPORT("msvcr90.dll", "_initterm_e", crt_initterm_e);

/* ---- onexit / atexit / exit ---- */

static pthread_mutex_t exit_lock = PTHREAD_MUTEX_INITIALIZER;
static crt_pvfv *exit_fns;
static size_t exit_count, exit_cap;

static int add_exit_fn(crt_pvfv fn)
{
    int ok = 1;
    pthread_mutex_lock(&exit_lock);
    if (exit_count == exit_cap) {
        size_t ncap = exit_cap ? exit_cap * 2 : 32;
        crt_pvfv *n = realloc(exit_fns, ncap * sizeof *n);
        if (n) {
            exit_fns = n;
            exit_cap = ncap;
        }
    }
    if (exit_count < exit_cap)
        exit_fns[exit_count++] = fn;
    else
        ok = 0;
    pthread_mutex_unlock(&exit_lock);
    return ok;
}

void crt_run_exit_handlers(void)
{
    /* Handlers may register more handlers: run until the table is empty. */
    for (;;) {
        crt_pvfv fn = NULL;
        pthread_mutex_lock(&exit_lock);
        if (exit_count)
            fn = exit_fns[--exit_count];
        pthread_mutex_unlock(&exit_lock);
        if (!fn)
            break;
        fn();
    }
}

static crt_pvfv CDECL crt_onexit(crt_pvfv fn)
{
    return add_exit_fn(fn) ? fn : NULL;
}
RL_EXPORT("msvcr90.dll", "_onexit", crt_onexit);

static int CDECL crt_atexit(crt_pvfv fn)
{
    return add_exit_fn(fn) ? 0 : -1;
}
RL_EXPORT("msvcr90.dll", "atexit", crt_atexit);

/* A DLL's CRT keeps its own table of exit functions in memory it allocated
 * with _malloc_crt (= malloc) and passes the begin/end pointers here to
 * append (semantics of Wine's __dllonexit): *end is one past the last entry. */
static crt_pvfv CDECL crt_dllonexit(crt_pvfv fn, crt_pvfv **pbegin, crt_pvfv **pend)
{
    if (!pbegin || !*pbegin || !pend || !*pend)
        return NULL;
    ptrdiff_t len = *pend - *pbegin;
    if (++len <= 0)
        return NULL;
    crt_pvfv *tab = realloc(*pbegin, (size_t)len * sizeof *tab);
    if (!tab)
        return NULL;
    *pbegin = tab;
    *pend = tab + len;
    tab[len - 1] = fn;
    return fn;
}
RL_EXPORT("msvcr90.dll", "__dllonexit", crt_dllonexit);

static void CDECL crt_cexit(void)
{
    /* The table is emptied as it runs, so a second call does nothing. */
    crt_run_exit_handlers();
    crt_flush_all();
}
RL_EXPORT("msvcr90.dll", "_cexit", crt_cexit);

static void CDECL crt_c_exit(void)
{
}
RL_EXPORT("msvcr90.dll", "_c_exit", crt_c_exit);

static RL_NORETURN void CDECL crt_exit(int code)
{
    crt_cexit();
    rl_exit_process((UINT)code);
}
RL_EXPORT("msvcr90.dll", "exit", crt_exit);

static RL_NORETURN void CDECL crt_exit_nohandlers(int code)
{
    rl_exit_process((UINT)code);
}
RL_EXPORT("msvcr90.dll", "_exit", crt_exit_nohandlers);

static RL_NORETURN void CDECL crt_abort(void)
{
    ERR("abort() called: abnormal program termination");
    crt_flush_all();
    rl_exit_process(3);
}
RL_EXPORT("msvcr90.dll", "abort", crt_abort);

/* ---- Command line and environment ---- */

static int crt_argc;
static char **crt_argv;
static WCHAR **crt_wargv;
static char **crt_envp;
static WCHAR **crt_wenvp;

static int is_cmd_space(char c) { return c == ' ' || c == '\t'; }

/* Splits a command line with the MSVC rules (stdargv.c from VS2005 on):
 * the program name ends at the next quote if quoted, else at whitespace,
 * without escapes. Arguments: 2n backslashes + quote -> n backslashes and
 * the quote toggles quoting, 2n+1 backslashes + quote -> n backslashes and a
 * literal quote, a quote right after a closing-candidate quote inside quotes
 * is a literal quote, other backslashes are literal. */
void crt_parse_cmdline(const char *cl, int *pargc, char ***pargv)
{
    size_t len = strlen(cl);
    char **argv = crt_alloc((len / 2 + 3) * sizeof *argv + len + 2);
    char *dst = (char *)(argv + len / 2 + 3);
    int argc = 0;
    const char *p = cl;

    argv[argc++] = dst;
    if (*p == '"') {
        for (p++; *p && *p != '"'; p++)
            *dst++ = *p;
        if (*p)
            p++;
    } else {
        for (; *p && !is_cmd_space(*p); p++)
            *dst++ = *p;
    }
    *dst++ = 0;

    for (;;) {
        while (is_cmd_space(*p))
            p++;
        if (!*p)
            break;
        argv[argc++] = dst;
        int inquote = 0;
        for (;;) {
            int nslash = 0;
            while (*p == '\\') {
                nslash++;
                p++;
            }
            if (*p == '"') {
                if (nslash % 2 == 0) {
                    while (nslash > 1) {
                        *dst++ = '\\';
                        nslash -= 2;
                    }
                    if (inquote && p[1] == '"') {
                        *dst++ = '"';
                        p += 2;
                    } else {
                        inquote = !inquote;
                        p++;
                    }
                } else {
                    for (nslash /= 2; nslash > 0; nslash--)
                        *dst++ = '\\';
                    *dst++ = '"';
                    p++;
                }
                continue;
            }
            while (nslash-- > 0)
                *dst++ = '\\';
            if (!*p || (!inquote && is_cmd_space(*p)))
                break;
            *dst++ = *p++;
        }
        *dst++ = 0;
    }
    argv[argc] = NULL;
    *pargc = argc;
    *pargv = argv;
}

static pthread_once_t args_once = PTHREAD_ONCE_INIT;

static void build_args(void)
{
    const char *cl = rl_cmdline_a ? rl_cmdline_a : "";
    crt_parse_cmdline(cl, &crt_argc, &crt_argv);

    crt_wargv = crt_alloc((size_t)(crt_argc + 1) * sizeof *crt_wargv);
    for (int i = 0; i < crt_argc; i++)
        crt_wargv[i] = rl_utf82w_dup(crt_argv[i]);
    crt_wargv[crt_argc] = NULL;

    size_t ne = 0;
    while (environ && environ[ne])
        ne++;
    crt_envp = crt_alloc((ne + 1) * sizeof *crt_envp);
    crt_wenvp = crt_alloc((ne + 1) * sizeof *crt_wenvp);
    for (size_t i = 0; i < ne; i++) {
        crt_envp[i] = environ[i];
        crt_wenvp[i] = rl_utf82w_dup(environ[i]);
    }
    crt_envp[ne] = NULL;
    crt_wenvp[ne] = NULL;
}

typedef struct { int newmode; } crt_startupinfo;

static int CDECL crt_getmainargs(int *pargc, char ***pargv, char ***penv, int dowildcard,
                                 crt_startupinfo *si)
{
    pthread_once(&args_once, build_args);
    *pargc = crt_argc;
    *pargv = crt_argv;
    *penv = crt_envp;
    return 0;
}
RL_EXPORT("msvcr90.dll", "__getmainargs", crt_getmainargs);

static int CDECL crt_wgetmainargs(int *pargc, WCHAR ***pargv, WCHAR ***penv, int dowildcard,
                                  crt_startupinfo *si)
{
    pthread_once(&args_once, build_args);
    *pargc = crt_argc;
    *pargv = crt_wargv;
    *penv = crt_wenvp;
    return 0;
}
RL_EXPORT("msvcr90.dll", "__wgetmainargs", crt_wgetmainargs);

static int *CDECL crt_p_argc(void)
{
    pthread_once(&args_once, build_args);
    return &crt_argc;
}
RL_EXPORT("msvcr90.dll", "__p___argc", crt_p_argc);

static char ***CDECL crt_p_argv(void)
{
    pthread_once(&args_once, build_args);
    return &crt_argv;
}
RL_EXPORT("msvcr90.dll", "__p___argv", crt_p_argv);

static WCHAR ***CDECL crt_p_wargv(void)
{
    pthread_once(&args_once, build_args);
    return &crt_wargv;
}
RL_EXPORT("msvcr90.dll", "__p___wargv", crt_p_wargv);

/* The command line variables are the loader's own: they are set before any
 * game code runs, so the game reads the real strings through the export. */
RL_EXPORT_DATA("msvcr90.dll", "_acmdln", rl_cmdline_a);
RL_EXPORT_DATA("msvcr90.dll", "_wcmdln", rl_cmdline_w);

static int crt_adjust_fdiv;
RL_EXPORT_DATA("msvcr90.dll", "_adjust_fdiv", crt_adjust_fdiv);

/* ---- Misc startup state ---- */

static int crt_fmode, crt_commode, crt_app_type;
static void *crt_usermatherr;

static int *CDECL crt_p_fmode(void) { return &crt_fmode; }
RL_EXPORT("msvcr90.dll", "__p__fmode", crt_p_fmode);

static int *CDECL crt_p_commode(void) { return &crt_commode; }
RL_EXPORT("msvcr90.dll", "__p__commode", crt_p_commode);

static void CDECL crt_set_app_type(int type) { crt_app_type = type; }
RL_EXPORT("msvcr90.dll", "__set_app_type", crt_set_app_type);

static void CDECL crt_setusermatherr(void *handler) { crt_usermatherr = handler; }
RL_EXPORT("msvcr90.dll", "__setusermatherr", crt_setusermatherr);

/* Per-thread locales do not exist here; the requested mode is only
 * remembered so _configthreadlocale(0) reports what the caller set. */
static int crt_threadlocale;
static int CDECL crt_configthreadlocale(int mode)
{
    int old = crt_threadlocale;
    if (mode != 0)
        crt_threadlocale = mode;
    return old;
}
RL_EXPORT("msvcr90.dll", "_configthreadlocale", crt_configthreadlocale);

/* Pointers are not encoded: the identity keeps every module consistent. */
static void *CDECL crt_encode_pointer(void *p) { return p; }
RL_EXPORT("msvcr90.dll", "_encode_pointer", crt_encode_pointer);
static void *CDECL crt_decode_pointer(void *p) { return p; }
RL_EXPORT("msvcr90.dll", "_decode_pointer", crt_decode_pointer);
static void *CDECL crt_encoded_null(void) { return crt_encode_pointer(NULL); }
RL_EXPORT("msvcr90.dll", "_encoded_null", crt_encoded_null);

static void CDECL crt_debugger_hook(int unused) { }
RL_EXPORT("msvcr90.dll", "_crt_debugger_hook", crt_debugger_hook);

static void *CDECL crt_malloc_crt(size_t n) { return malloc(n); }
RL_EXPORT("msvcr90.dll", "_malloc_crt", crt_malloc_crt);

/* ---- Fatal runtime errors ---- */

static RL_NORETURN void CDECL crt_amsg_exit(int n)
{
    const char *what = "";
    switch (n) {
    case 2: what = " (floating point support not loaded)"; break;
    case 8: what = " (not enough space for arguments)"; break;
    case 9: what = " (not enough space for environment)"; break;
    case 16: what = " (not enough space for thread data)"; break;
    case 25: what = " (unable to initialize heap)"; break;
    case 30: what = " (CRT not initialized)"; break;
    case 31: what = " (attempt to initialize the CRT more than once)"; break;
    case 33: what = " (attempt to use MSIL code from this assembly during native code initialization)"; break;
    }
    rl_fatal("runtime error R60%02d%s", n, what);
}
RL_EXPORT("msvcr90.dll", "_amsg_exit", crt_amsg_exit);

typedef void (CDECL *crt_invalid_handler)(const WCHAR *, const WCHAR *, const WCHAR *, unsigned, uintptr_t);
static crt_invalid_handler crt_invalid_param_handler;
static void *crt_purecall_handler;

static void CDECL crt_invalid_parameter_noinfo(void)
{
    if (crt_invalid_param_handler) {
        crt_invalid_param_handler(NULL, NULL, NULL, 0, 0);
        return;
    }
    char where[96];
    rl_addr_desc(__builtin_return_address(0), where, sizeof where);
    rl_fatal("msvcr90: invalid parameter passed to a C runtime function (called from %s)", where);
}
RL_EXPORT("msvcr90.dll", "_invalid_parameter_noinfo", crt_invalid_parameter_noinfo);

static RL_NORETURN void CDECL crt_invoke_watson(const WCHAR *expr, const WCHAR *func,
                                                const WCHAR *file, unsigned line, uintptr_t res)
{
    char where[96];
    rl_addr_desc(__builtin_return_address(0), where, sizeof where);
    char *e = expr ? rl_w2utf8_dup(expr) : NULL;
    char *f = func ? rl_w2utf8_dup(func) : NULL;
    char *fi = file ? rl_w2utf8_dup(file) : NULL;
    rl_fatal("msvcr90: _invoke_watson (called from %s) expression=%s function=%s file=%s line=%u",
             where, e ? e : "-", f ? f : "-", fi ? fi : "-", line);
}
RL_EXPORT("msvcr90.dll", "_invoke_watson", crt_invoke_watson);

static crt_invalid_handler CDECL crt_set_invalid_parameter_handler(crt_invalid_handler h)
{
    crt_invalid_handler old = crt_invalid_param_handler;
    crt_invalid_param_handler = h;
    return old;
}
RL_EXPORT("msvcr90.dll", "_set_invalid_parameter_handler", crt_set_invalid_parameter_handler);

static void *CDECL crt_set_purecall_handler(void *h)
{
    void *old = crt_purecall_handler;
    crt_purecall_handler = h;
    return old;
}
RL_EXPORT("msvcr90.dll", "_set_purecall_handler", crt_set_purecall_handler);

static unsigned CDECL crt_set_abort_behavior(unsigned flags, unsigned mask) { return 0; }
RL_EXPORT("msvcr90.dll", "_set_abort_behavior", crt_set_abort_behavior);

static int CDECL crt_set_error_mode(int mode) { return 0; }
RL_EXPORT("msvcr90.dll", "_set_error_mode", crt_set_error_mode);

/* ---- signal: handlers are stored, never delivered ---- */

#define CRT_NSIG 23
#define CRT_SIG_ERR ((void *)-1)
static void *crt_sig_handlers[CRT_NSIG];

/* The signals MSVC knows: SIGINT 2, SIGILL 4, SIGABRT_COMPAT 6, SIGFPE 8,
 * SIGSEGV 11, SIGTERM 15, SIGBREAK 21, SIGABRT 22. */
static void *CDECL crt_signal(int sig, void *handler)
{
    static const unsigned valid = (1u << 2) | (1u << 4) | (1u << 6) | (1u << 8) | (1u << 11) |
                                  (1u << 15) | (1u << 21) | (1u << 22);
    if (sig <= 0 || sig >= CRT_NSIG || !(valid & (1u << sig))) {
        crt_errno = CRT_EINVAL;
        return CRT_SIG_ERR;
    }
    void *old = crt_sig_handlers[sig];
    crt_sig_handlers[sig] = handler;
    return old;
}
RL_EXPORT("msvcr90.dll", "signal", crt_signal);

/* ---- Threads: through kernel32 (another package) at call time ---- */

typedef HANDLE (WINAPI *create_thread_fn)(LPSECURITY_ATTRIBUTES, SIZE_T,
                                          DWORD (WINAPI *)(LPVOID), LPVOID, DWORD, LPDWORD);
typedef void (WINAPI *exit_thread_fn)(DWORD);

static uintptr_t CDECL crt_beginthreadex(void *security, unsigned stack_size,
                                         unsigned (WINAPI *start)(void *), void *arg,
                                         unsigned flags, unsigned *thrdaddr)
{
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", "CreateThread", 0);
    if (!e) {
        crt_errno = CRT_EINVAL;
        return 0;
    }
    DWORD tid = 0;
    HANDLE h = ((create_thread_fn)e->addr)(security, stack_size, (DWORD(WINAPI *)(LPVOID))start,
                                           arg, flags, &tid);
    if (!h) {
        crt_errno = 11;   /* EAGAIN */
        return 0;
    }
    if (thrdaddr)
        *thrdaddr = tid;
    return (uintptr_t)h;
}
RL_EXPORT("msvcr90.dll", "_beginthreadex", crt_beginthreadex);

static RL_NORETURN void CDECL crt_endthreadex(unsigned code)
{
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", "ExitThread", 0);
    if (e)
        ((exit_thread_fn)e->addr)(code);
    rl_fatal("_endthreadex: kernel32!ExitThread is not available");
}
RL_EXPORT("msvcr90.dll", "_endthreadex", crt_endthreadex);
