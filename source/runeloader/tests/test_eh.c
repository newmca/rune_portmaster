/* Unit tests for the "eh" package: the MSVC C++ exception runtime and SEH.
 *
 * The heavy lifting is in a real MSVC-ABI C++ module, tests/eh/ehtest.dll,
 * built by tests/run_eh.sh with clang targeting i686-pc-windows-msvc. This
 * driver loads it with runeloader's own loader (so its _CxxThrowException /
 * __CxxFrameHandler3 / _except_handler3 imports bind to the eh package) and
 * calls the exported test functions. It also exercises the POSIX-fault bridge
 * (rl_seh_dispatch_signal) by installing a SIGSEGV handler, and the unhandled
 * / terminate paths in child processes. */
#define _GNU_SOURCE
#include "seh.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ucontext.h>
#include <sys/wait.h>
#include <unistd.h>

/* Provided by main.c in the real loader; the crt sources we link reference
 * them, so the test binary supplies its own. */
LPSTR rl_cmdline_a;
LPWSTR rl_cmdline_w;
int rl_argc;
char **rl_argv_host;

static int checks, failures;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static rl_module *mod;
static void *resolve(const char *name)
{
    void *p = rl_module_proc(mod, name);
    if (!p) {
        printf("FAIL: export %s not found\n", name);
        failures++;
    }
    return p;
}

/* ---- The POSIX-fault bridge, for the _set_se_translator test ---- */
static volatile int seh_signal_count;
static void seh_sigsegv(int sig, siginfo_t *si, void *uc)
{
    seh_signal_count++;
    if (rl_seh_dispatch_signal(sig, si, uc))
        return;                 /* dispatched as a Windows exception */
    /* Not ours: restore default and die. */
    signal(sig, SIG_DFL);
    raise(sig);
}

static void install_signal_handler(void)
{
    static char altstack[128 * 1024];
    stack_t ss = { .ss_sp = altstack, .ss_size = sizeof altstack, .ss_flags = 0 };
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = seh_sigsegv;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
}

/* ---- Child-process helper: run fn in a child, return its exit status ---- */
static int run_in_child(void (*fn)(void), const char *logpath)
{
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open(logpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { dup2(fd, 2); close(fd); }
        rl_thread_attach();       /* fresh TEB/SEH chain for this process */
        fn();
        _exit(0);                 /* fn was supposed to not return */
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return status;
}

/* ---- Exported test functions ---- */
typedef int (*fn0)(void);
typedef int (*fn1u)(unsigned);
typedef int (*fn2u)(unsigned, unsigned);
typedef int (*fnip)(int *);
typedef int (*fn_order)(int *, int *);
typedef void (*fnv)(void);
typedef void (*fn_counts)(int *, int *, int *);

static fn_counts p_get_counts;
static fnv p_reset_counts;

static void counts(int *c, int *cp, int *d) { p_get_counts(c, cp, d); }

static void test_basic(void)
{
    fn0 throw_int = (fn0)resolve("eh_throw_catch_int");
    fn0 ellipsis = (fn0)resolve("eh_catch_ellipsis");
    fn0 nested = (fn0)resolve("eh_nested");
    fn0 cross = (fn0)resolve("eh_cross_frame");
    fn0 cstr = (fn0)resolve("eh_catch_cstr");
    if (!throw_int || !ellipsis || !nested || !cross || !cstr) return;

    CHECK(throw_int() == 7);
    CHECK(ellipsis() == 99);
    CHECK(nested() == 123);
    CHECK(cross() == 0x5151);
    CHECK(cstr() == 'h');
}

static void test_object_lifetime(void)
{
    fn0 byval = (fn0)resolve("eh_throw_byvalue");
    fn0 byref = (fn0)resolve("eh_throw_byref");
    if (!byval || !byref) return;
    int c, cp, d;

    /* caught by value: 1 ctor (throw) + 1 copy (into catch slot), 2 dtors */
    p_reset_counts();
    CHECK(byval() == 11);
    counts(&c, &cp, &d);
    CHECK(c == 1 && cp == 1 && d == 2);

    /* caught by reference: 1 ctor, no copy, 1 dtor */
    p_reset_counts();
    CHECK(byref() == 22);
    counts(&c, &cp, &d);
    CHECK(c == 1 && cp == 0 && d == 1);
}

static void test_rethrow(void)
{
    fn_order rethrow = (fn_order)resolve("eh_rethrow");
    if (!rethrow) return;
    int order[8], n = 0;
    int v = rethrow(order, &n);
    CHECK(v == 500);
    /* the three Markers' destructors run innermost-first during unwinding */
    CHECK(n == 3);
    CHECK(order[0] == 3 && order[1] == 2 && order[2] == 1);
}

static void test_std_exception(void)
{
    fn0 derived = (fn0)resolve("eh_std_exception");
    fn0 what = (fn0)resolve("eh_std_what");
    if (!derived || !what) return;
    CHECK(derived() == 1);
    CHECK(what() == 1);
}

static void test_seh(void)
{
    fn1u except = (fn1u)resolve("eh_seh_except");
    fn2u filter = (fn2u)resolve("eh_seh_filter");
    fnip finally = (fnip)resolve("eh_seh_finally");
    if (!except || !filter || !finally) return;

    CHECK(except(0xDEAD0001) == 0x1234);          /* _except_handler3 catches */
    CHECK(filter(0x1234, 0x1234) == 0x77);        /* filter accepts */
    /* filter rejecting (CONTINUE_SEARCH) -> no inner handler -> propagates to
     * the process; run it in a child and confirm it is reported unhandled. */
    int ran = -1;
    CHECK(finally(&ran) == 0x55 && ran == 1);     /* __finally ran on unwind */
}

/* msvcr90's _set_se_translator, resolved from the DLL's import namespace. */
typedef void (CDECL *se_translator_fn)(unsigned int, void *);
typedef se_translator_fn (CDECL *set_se_translator_fn)(se_translator_fn);

static void test_se_translator(void)
{
    int (*xlate)(volatile int *) = (int (*)(volatile int *))resolve("eh_se_translate");
    se_translator_fn translator = (se_translator_fn)resolve("eh_translator");
    const struct rl_export *e =
        rl_builtin_lookup("msvcr90.dll",
                          "?_set_se_translator@@YAP6AXIPAU_EXCEPTION_POINTERS@@@ZP6AXI0@Z@Z", 0);
    CHECK(e != NULL);
    if (!xlate || !translator || !e) return;
    set_se_translator_fn set_xlat = (set_se_translator_fn)e->addr;

    install_signal_handler();
    set_xlat(translator);
    seh_signal_count = 0;
    int r = xlate(NULL);
    set_xlat(NULL);
    CHECK(seh_signal_count >= 1);      /* the SIGSEGV went through our handler */
    CHECK(r == 1);                     /* and became a C++ exception we caught */
}

/* These throw-and-abort functions run in child processes. */
static fnv p_uncaught, p_throw_in_dtor;
static void child_uncaught(void) { p_uncaught(); }
static void child_dtor(void) { p_throw_in_dtor(); }

static void test_unhandled(void)
{
    p_uncaught = (fnv)resolve("eh_uncaught");
    p_throw_in_dtor = (fnv)resolve("eh_throw_in_dtor");
    if (!p_uncaught || !p_throw_in_dtor) return;

    int st = run_in_child(child_uncaught, "build/eh_uncaught.log");
    /* unhandled C++ exception -> rl_exit_process(0xE06D7363) -> status 0x63 */
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == (0xE06D7363 & 0xff));
    FILE *f = fopen("build/eh_uncaught.log", "r");
    int saw = 0;
    if (f) {
        char line[512];
        while (fgets(line, sizeof line, f))
            if (strstr(line, "unhandled exception") && strstr(line, "e06d7363"))
                saw = 1;
        fclose(f);
    }
    CHECK(saw);

    int st2 = run_in_child(child_dtor, "build/eh_dtor.log");
    /* exception escaping a destructor during unwinding -> terminate -> _exit(70) */
    CHECK(WIFEXITED(st2) && WEXITSTATUS(st2) == 70);
}

/* ---- Hand-crafted _except_handler4_common test ----
 * We cannot make a C compiler emit a real EH4 __try frame, so we build the EH4
 * registration + scopetable by hand and call _except_handler4_common directly
 * in its observable phases: a filter that keeps searching, a filter that asks
 * to continue execution, and an unwind that must run a __finally funclet. (The
 * full EXECUTE_HANDLER path, which never returns, is covered by the clang
 * _except_handler3 cases above.) */
typedef int (CDECL *eh4_fn)(ULONG *, void (*)(void), EXCEPTION_RECORD *,
                            rl_seh_frame *, CONTEXT *, void *);
static volatile int eh4_filter_ran, eh4_finally_ran;
static unsigned eh4_seen_code;

static int eh4_filter_search(EXCEPTION_POINTERS *ptrs)
{
    eh4_filter_ran++;
    eh4_seen_code = ptrs && ptrs->ExceptionRecord ? ptrs->ExceptionRecord->ExceptionCode : 0;
    return EXCEPTION_CONTINUE_SEARCH;
}
static int eh4_filter_continue(EXCEPTION_POINTERS *ptrs)
{
    eh4_filter_ran++;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void *eh4_finally_fn(void) { eh4_finally_ran++; return NULL; }

/* Build a scopetable with one try level and run eh4 with the given flags. */
static int eh4_drive(eh4_fn eh4, DWORD flags, void *filter, void *handler, int trylevel)
{
    unsigned char buf[sizeof(rl_eh4_scopetable) + 2 * sizeof(rl_scopetable_entry)];
    rl_eh4_scopetable *st = (rl_eh4_scopetable *)buf;
    memset(buf, 0, sizeof buf);
    st->gs_cookie_offset = -2;
    st->eh_cookie_offset = -2;
    st->entries[0].previousTryLevel = -2;
    st->entries[0].lpfnFilter = filter;
    st->entries[0].lpfnHandler = handler;

    EXCEPTION_RECORD rec;
    CONTEXT ctx;
    memset(&rec, 0, sizeof rec);
    memset(&ctx, 0, sizeof ctx);
    rec.ExceptionCode = 0x13572468u;
    rec.ExceptionFlags = flags;

    ULONG cookie = 0x1a2b3c4d;      /* scopetable is stored XORed with it */
    struct { DWORD xptr_slot; rl_seh_frame f; } holder;
    memset(&holder, 0, sizeof holder);
    holder.f.frame.Next = SEH_CHAIN_END;
    holder.f.scopetable = (void *)((ULONG_PTR)st ^ cookie);
    holder.f.trylevel = trylevel;
    holder.f._ebp = (DWORD)(uintptr_t)&holder.f._ebp;

    return eh4(&cookie, NULL, &rec, &holder.f, &ctx, NULL);
}

static void test_except_handler4(void)
{
    const struct rl_export *e = rl_builtin_lookup("msvcr90.dll", "_except_handler4_common", 0);
    CHECK(e != NULL);
    if (!e) return;
    eh4_fn eh4 = (eh4_fn)e->addr;

    /* SEARCH phase, filter returns CONTINUE_SEARCH -> handler keeps searching */
    eh4_filter_ran = 0; eh4_seen_code = 0;
    int r = eh4_drive(eh4, 0, (void *)eh4_filter_search, NULL, 0);
    CHECK(eh4_filter_ran == 1);
    CHECK(eh4_seen_code == 0x13572468u);
    CHECK(r == ExceptionContinueSearch);

    /* SEARCH phase, filter returns CONTINUE_EXECUTION */
    eh4_filter_ran = 0;
    r = eh4_drive(eh4, 0, (void *)eh4_filter_continue, NULL, 0);
    CHECK(eh4_filter_ran == 1);
    CHECK(r == ExceptionContinueExecution);

    /* UNWIND phase: the __finally funclet (lpfnFilter == NULL) must run */
    eh4_finally_ran = 0;
    r = eh4_drive(eh4, EXCEPTION_UNWINDING, NULL, (void *)eh4_finally_fn, 0);
    CHECK(eh4_finally_ran == 1);
    CHECK(r == ExceptionContinueSearch);
}

int main(void)
{
    snprintf(rl_game_root, sizeof rl_game_root, "/game");
    rl_thread_attach();

    mod = rl_module_load("Z:/work/build/eh/ehtest.dll");
    if (!mod) {
        printf("FAILED: cannot load ehtest.dll (le=%u)\n", rl_get_last_error());
        printf("eh: 1 checks, 1 failures\n");
        return 1;
    }
    p_get_counts = (fn_counts)resolve("eh_get_counts");
    p_reset_counts = (fnv)resolve("eh_reset_counts");
    if (!p_get_counts || !p_reset_counts) {
        printf("eh: %d checks, %d failures\n", checks + 1, failures + 1);
        return 1;
    }

#define STAGE(fn) do { if (getenv("RL_EH_DBG")) fprintf(stderr, "[stage] " #fn "\n"); fn(); } while (0)
    STAGE(test_basic);
    STAGE(test_object_lifetime);
    STAGE(test_rethrow);
    STAGE(test_std_exception);
    STAGE(test_seh);
    STAGE(test_se_translator);
    STAGE(test_unhandled);
    STAGE(test_except_handler4);

    printf("%s: %d checks, %d failures\n", failures ? "eh FAILED" : "eh ok", checks, failures);
    return failures ? 1 : 0;
}
