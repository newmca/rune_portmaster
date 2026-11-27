/* Fatal signal reports: the faulting instruction and an EBP-chain backtrace,
 * each address given as module+offset so it can be looked up in the game's
 * DLLs, plus the most recent calls into runeloader when tracing. */
#define _GNU_SOURCE
#include "rl.h"

#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/ucontext.h>
#include <unistd.h>

static int readable(const void *p)
{
    /* write() fails with EFAULT on unmapped memory instead of faulting. */
    int fds[2];
    if (pipe(fds))
        return 0;
    int ok = write(fds[1], p, 4) == 4;
    close(fds[0]);
    close(fds[1]);
    return ok;
}

static void report(int sig, siginfo_t *si, void *uc_)
{
    ucontext_t *uc = uc_;
    greg_t *r = uc->uc_mcontext.gregs;
    char a[128], b[128];
    ERR("fatal signal %d (%s) at %s, fault address %p", sig, strsignal(sig),
        rl_addr_desc((void *)r[REG_EIP], a, sizeof a), si->si_addr);
    ERR("eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x",
        (unsigned)r[REG_EAX], (unsigned)r[REG_EBX], (unsigned)r[REG_ECX],
        (unsigned)r[REG_EDX], (unsigned)r[REG_ESI], (unsigned)r[REG_EDI]);
    ERR("ebp=%08x esp=%08x fs=%04x", (unsigned)r[REG_EBP], (unsigned)r[REG_ESP], (unsigned)r[REG_FS]);

    uint32_t *fp = (uint32_t *)r[REG_EBP];
    for (int i = 0; i < 32 && fp && readable(fp) && readable(fp + 1); i++) {
        void *ret = (void *)(uintptr_t)fp[1];
        ERR("  #%d %s", i, rl_addr_desc(ret, b, sizeof b));
        uint32_t *next = (uint32_t *)(uintptr_t)fp[0];
        if (next <= fp)
            break;
        fp = next;
    }
    /* Return addresses on the stack, for frames without EBP chains. */
    uint32_t *sp = (uint32_t *)r[REG_ESP];
    int shown = 0;
    for (int i = 0; i < 512 && shown < 24 && readable(sp + i); i++) {
        rl_module *m = rl_module_by_addr((void *)(uintptr_t)sp[i]);
        if (m && !m->builtin) {
            ERR("  stack[%d] %s", i, rl_addr_desc((void *)(uintptr_t)sp[i], b, sizeof b));
            shown++;
        }
    }
    rl_dump_recent_calls();
    fflush(stderr);
}

static int seh_signals = 1;   /* RL_SEH_SIGNALS=0: faults end the process */

/* seh.c; weak so unit tests can link the core without it. */
int rl_seh_dispatch_signal(int sig, void *siginfo, void *ucontext) __attribute__((weak));

static void handler(int sig, siginfo_t *si, void *uc)
{
    static volatile int in_handler, dispatched;
    if (sig != SIGABRT && seh_signals && dispatched < 64 && rl_seh_dispatch_signal) {
        /* Windows code may catch its own faults (__try/__except, the
         * launcher's crash handler), so hand them over as Windows
         * exceptions; the report stays in the log either way. The cap
         * stops a handler that faults itself from looping forever. */
        WARN("fault in game code, raising it as a Windows exception:");
        report(sig, si, uc);
        dispatched++;
        if (rl_seh_dispatch_signal && rl_seh_dispatch_signal(sig, si, uc))
            return;
        in_handler = 1;   /* already reported */
    }
    if (!in_handler) {
        in_handler = 1;
        report(sig, si, uc);
    }
    signal(sig, SIG_DFL);
    _exit(128 + sig);
}

void rl_crash_init(void)
{
    const char *e = getenv("RL_SEH_SIGNALS");
    if (e && !strcmp(e, "0"))
        seh_signals = 0;
    static char altstack[256 * 1024];
    stack_t ss = { .ss_sp = altstack, .ss_size = sizeof altstack, .ss_flags = 0 };
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
        sigaction(sigs[i], &sa, NULL);
}
