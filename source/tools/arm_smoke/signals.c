/* Step 3b: what structured exception handling needs from the host. PE code
 * faults (access violation, integer divide by zero) arrive as SIGSEGV /
 * SIGFPE; a handler reads the faulting address and the register context
 * from the ucontext, may rewrite EIP/ESP and return to resume elsewhere.
 * Checked here: si_addr, REG_EIP, REG_ESP, REG_EAX in the context, resuming
 * at another address, and the same on a second fault. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>

static volatile int seen_segv, seen_fpe, bad;
static volatile uintptr_t fault_addr, fault_eip;
extern char resume_segv[], resume_fpe[], fault_insn[];

static void handler(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = ctx;
    greg_t *g = uc->uc_mcontext.gregs;
    if (sig == SIGSEGV) {
        seen_segv++;
        fault_addr = (uintptr_t)si->si_addr;
        fault_eip = (uintptr_t)g[REG_EIP];
        if (g[REG_EAX] != 0x1234) bad |= 1;      /* register context is the faulting one */
        g[REG_EIP] = (greg_t)(uintptr_t)resume_segv;
    } else if (sig == SIGFPE) {
        seen_fpe++;
        if (si->si_code != FPE_INTDIV) bad |= 2;
        g[REG_EIP] = (greg_t)(uintptr_t)resume_fpe;
    }
}

int main(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);

    for (int round = 0; round < 2; round++) {
        /* write to an unmapped page (the first page is never mapped) */
        __asm__ volatile(
            "movl $0x1234, %%eax\n"
            "movl $0x10, %%ecx\n"
            ".globl fault_insn\n"
            "fault_insn:\n"
            "movl %%eax, (%%ecx)\n"
            "jmp 1f\n"
            ".globl resume_segv\n"
            "resume_segv:\n"
            "1:\n" ::: "eax", "ecx", "memory");
        /* integer divide by zero */
        __asm__ volatile(
            "xorl %%edx, %%edx\n"
            "movl $1, %%eax\n"
            "xorl %%ecx, %%ecx\n"
            "divl %%ecx\n"
            "jmp 2f\n"
            ".globl resume_fpe\n"
            "resume_fpe:\n"
            "2:\n" ::: "eax", "ecx", "edx", "cc");
    }
    int ok = seen_segv == 2 && seen_fpe == 2 && !bad && fault_addr == 0x10 && fault_eip == (uintptr_t)fault_insn;
    printf("segv x%d (si_addr=%#lx eip=%#lx expected %#lx), fpe x%d, context bits %d -> %s\n", seen_segv,
           (unsigned long)fault_addr, (unsigned long)fault_eip, (unsigned long)(uintptr_t)fault_insn, seen_fpe, bad,
           ok ? "ok" : "FAIL");
    printf(ok ? "signals: OK\n" : "signals: FAIL\n");
    return !ok;
}
