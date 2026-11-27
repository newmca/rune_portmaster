/* Structured exception handling: the SEH dispatcher, RaiseException,
 * RtlUnwind, the unhandled-exception path, RtlCaptureContext, and the
 * POSIX-signal to Windows-exception bridge.
 *
 * The dispatch/unwind logic is ported from Wine (dlls/ntdll/signal_i386.c:
 * call_stack_handlers, dispatch_exception, __regs_RtlUnwind, EXC_CallHandler
 * and the raise/unwind nested handlers). runeloader reuses it under the
 * LGPL-2.1-or-later. */
#define _GNU_SOURCE
#include "seh.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ucontext.h>

/* ---- Per-thread exception state ---- */
static __thread struct rl_seh_tls seh_tls;
struct rl_seh_tls *rl_seh_tls(void) { return &seh_tls; }

/* ---- Internal dispatch results ---- */
enum {
    RL_DISP_CONTINUE,       /* a handler asked to resume execution */
    RL_DISP_UNHANDLED,      /* chain exhausted, nobody handled it */
    RL_DISP_NONCONTINUABLE, /* continue requested for a non-continuable exc */
    RL_DISP_BADDISP,        /* a handler returned garbage */
};

/* Nested frame built by rl_call_exception_handler: an SEH registration
 * followed by the handler's own frame (so the nested handler can report it
 * through *dispatch). */
typedef struct {
    EXCEPTION_REGISTRATION_RECORD frame;
    EXCEPTION_REGISTRATION_RECORD *prev_frame;
} exc_nested_frame;

extern EXCEPTION_DISPOSITION rl_call_exception_handler(
    EXCEPTION_RECORD *rec, EXCEPTION_REGISTRATION_RECORD *frame, CONTEXT *ctx,
    EXCEPTION_REGISTRATION_RECORD **dispatch, PEXCEPTION_ROUTINE handler,
    PEXCEPTION_ROUTINE nested_handler);

/* Handler run while another handler is executing (search phase). */
static EXCEPTION_DISPOSITION CDECL raise_nested_handler(
    EXCEPTION_RECORD *rec, EXCEPTION_REGISTRATION_RECORD *frame, CONTEXT *ctx,
    void *dispatch)
{
    if (rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND))
        return ExceptionContinueSearch;
    *(EXCEPTION_REGISTRATION_RECORD **)dispatch = ((exc_nested_frame *)frame)->prev_frame;
    return ExceptionNestedException;
}

/* Handler run while an unwind handler is executing. */
static EXCEPTION_DISPOSITION CDECL unwind_nested_handler(
    EXCEPTION_RECORD *rec, EXCEPTION_REGISTRATION_RECORD *frame, CONTEXT *ctx,
    void *dispatch)
{
    if (!(rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)))
        return ExceptionContinueSearch;
    *(EXCEPTION_REGISTRATION_RECORD **)dispatch = ((exc_nested_frame *)frame)->prev_frame;
    return ExceptionCollidedUnwind;
}

static int is_valid_frame(const void *frame)
{
    TEB *teb = rl_teb();
    const void *lo, *hi;
    if ((uintptr_t)frame & 3)
        return 0;
    lo = teb->rl ? teb->rl->stack_lo : NULL;
    hi = teb->rl ? teb->rl->stack_hi : NULL;
    if (!lo || !hi) {        /* fall back to the TEB's own bounds */
        lo = teb->StackLimit;
        hi = teb->StackBase;
    }
    /* The core extends the main thread's stack_hi to the true top of the
     * initial stack (rl_main_stack_top), so main()'s own frames pass. */
    return (const void *)frame >= lo && (const void **)frame < (const void **)hi - 1;
}

/* ---- Top-level (unhandled) exception filter ---- */
static LPTOP_LEVEL_EXCEPTION_FILTER top_filter;

static LPTOP_LEVEL_EXCEPTION_FILTER WINAPI k32_SetUnhandledExceptionFilter(
    LPTOP_LEVEL_EXCEPTION_FILTER filter)
{
    LPTOP_LEVEL_EXCEPTION_FILTER old = top_filter;
    top_filter = filter;
    return old;
}
RL_EXPORT("kernel32.dll", "SetUnhandledExceptionFilter", k32_SetUnhandledExceptionFilter);

static LONG WINAPI k32_UnhandledExceptionFilter(EXCEPTION_POINTERS *ptrs)
{
    char buf[128];
    EXCEPTION_RECORD *rec = ptrs ? ptrs->ExceptionRecord : NULL;
    ERR("unhandled exception %08x at %s", rec ? rec->ExceptionCode : 0,
        rec ? rl_addr_desc(rec->ExceptionAddress, buf, sizeof buf) : "?");
    return EXCEPTION_EXECUTE_HANDLER;
}
RL_EXPORT("kernel32.dll", "UnhandledExceptionFilter", k32_UnhandledExceptionFilter);

/* ---- The chain walk ---- */
static int call_stack_handlers(EXCEPTION_RECORD *rec, CONTEXT *ctx)
{
    EXCEPTION_REGISTRATION_RECORD *frame, *dispatch, *nested = NULL;
    TEB *teb = rl_teb();

    frame = teb->ExceptionList;
    while (frame != SEH_CHAIN_END) {
        if (!is_valid_frame(frame)) {
            rec->ExceptionFlags |= EXCEPTION_STACK_INVALID;
            break;
        }
        EXCEPTION_DISPOSITION res = rl_call_exception_handler(
            rec, frame, ctx, &dispatch, frame->Handler, raise_nested_handler);

        if (frame == nested) {
            nested = NULL;
            rec->ExceptionFlags &= ~EXCEPTION_NESTED_CALL;
        }
        switch (res) {
        case ExceptionContinueExecution:
            if (!(rec->ExceptionFlags & EXCEPTION_NONCONTINUABLE))
                return RL_DISP_CONTINUE;
            return RL_DISP_NONCONTINUABLE;
        case ExceptionContinueSearch:
            break;
        case ExceptionNestedException:
            if (nested < dispatch)
                nested = dispatch;
            rec->ExceptionFlags |= EXCEPTION_NESTED_CALL;
            break;
        default:
            return RL_DISP_BADDISP;
        }
        frame = frame->Next;
    }
    return RL_DISP_UNHANDLED;
}

/* Decode the C++ exception type name for logging (implemented in crt_eh.c;
 * weak so seh.c links even in isolation). */
const char *rl_cxx_exception_name(const EXCEPTION_RECORD *rec, char *buf, size_t n)
    __attribute__((weak));
const char *rl_cxx_exception_name(const EXCEPTION_RECORD *rec, char *buf, size_t n)
{
    (void)rec;
    if (n)
        buf[0] = 0;
    return buf;
}

static RL_NORETURN void unhandled(EXCEPTION_RECORD *rec, CONTEXT *ctx)
{
    char addr[128], type[160];

    if (top_filter) {
        EXCEPTION_POINTERS ptrs = { rec, ctx };
        LONG r = top_filter(&ptrs);
        if (r == EXCEPTION_CONTINUE_EXECUTION)
            rl_restore_context(ctx);
        /* EXECUTE_HANDLER / CONTINUE_SEARCH both mean "nobody recovered". */
    }

    ERR("unhandled exception %08x at %s (flags %08x)", rec->ExceptionCode,
        rl_addr_desc(rec->ExceptionAddress, addr, sizeof addr), rec->ExceptionFlags);
    if (rec->ExceptionCode == CXX_EXCEPTION) {
        rl_cxx_exception_name(rec, type, sizeof type);
        if (type[0])
            ERR("  C++ exception, thrown type %s", type);
    }
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2)
        ERR("  %s at %p",
            rec->ExceptionInformation[0] == 1 ? "write" :
            rec->ExceptionInformation[0] == 8 ? "execute" : "read",
            (void *)rec->ExceptionInformation[1]);
    for (DWORD i = 0; i < rec->NumberParameters && i < EXCEPTION_MAXIMUM_PARAMETERS; i++)
        ERR("  info[%u] = %08lx", i, (unsigned long)rec->ExceptionInformation[i]);
    rl_dump_recent_calls();
    rl_exit_process(rec->ExceptionCode);
}

/* Core dispatcher (declared in rl.h). Never returns if a handler resumes. */
void rl_raise_exception(EXCEPTION_RECORD *rec, CONTEXT *ctx)
{
    switch (call_stack_handlers(rec, ctx)) {
    case RL_DISP_CONTINUE:
        rl_restore_context(ctx);   /* noreturn */
    case RL_DISP_NONCONTINUABLE:
        ERR("noncontinuable exception %08x continued", rec->ExceptionCode);
        break;
    case RL_DISP_BADDISP:
        ERR("exception handler returned an invalid disposition");
        break;
    default:
        break;
    }
    unhandled(rec, ctx);
}

/* Called from the rl_RaiseException asm thunk with the captured context. */
void CDECL seh_raise_dispatch(DWORD code, DWORD flags, DWORD nargs,
                              const ULONG_PTR *args, CONTEXT *ctx)
{
    EXCEPTION_RECORD rec;

    memset(&rec, 0, sizeof rec);
    rec.ExceptionCode = code;
    rec.ExceptionFlags = flags & (EXCEPTION_NONCONTINUABLE | EXCEPTION_UNWINDING |
                                  EXCEPTION_EXIT_UNWIND | EXCEPTION_STACK_INVALID |
                                  EXCEPTION_NESTED_CALL | EXCEPTION_TARGET_UNWIND |
                                  EXCEPTION_COLLIDED_UNWIND);
    rec.ExceptionRecord = NULL;
    rec.ExceptionAddress = (void *)ctx->Eip;
    if (args && nargs) {
        if (nargs > EXCEPTION_MAXIMUM_PARAMETERS)
            nargs = EXCEPTION_MAXIMUM_PARAMETERS;
        rec.NumberParameters = nargs;
        for (DWORD i = 0; i < nargs; i++)
            rec.ExceptionInformation[i] = args[i];
    }
    rl_raise_exception(&rec, ctx);
    /* rl_raise_exception does not return. */
    rl_fatal("seh_raise_dispatch: dispatcher returned");
}

RL_EXPORT("kernel32.dll", "RaiseException", rl_RaiseException);

/* ---- RtlUnwind ---- */
void CDECL seh_unwind_dispatch(EXCEPTION_REGISTRATION_RECORD *end_frame, void *target_ip,
                              EXCEPTION_RECORD *rec, void *retval, CONTEXT *ctx)
{
    EXCEPTION_RECORD record;
    EXCEPTION_REGISTRATION_RECORD *frame, *dispatch;
    TEB *teb = rl_teb();

    (void)target_ip;
    if (!rec) {
        memset(&record, 0, sizeof record);
        record.ExceptionCode = STATUS_UNWIND;
        record.ExceptionAddress = (void *)ctx->Eip;
        rec = &record;
    }
    rec->ExceptionFlags |= EXCEPTION_UNWINDING | (end_frame ? 0 : EXCEPTION_EXIT_UNWIND);
    ctx->Eax = (DWORD)(uintptr_t)retval;

    frame = teb->ExceptionList;
    while (frame != SEH_CHAIN_END && frame != end_frame) {
        if (end_frame && frame > end_frame)
            rl_fatal("RtlUnwind: target frame %p above current frame %p", end_frame, frame);
        if (!is_valid_frame(frame))
            rl_fatal("RtlUnwind: invalid frame %p", frame);
        EXCEPTION_DISPOSITION res = rl_call_exception_handler(
            rec, frame, ctx, &dispatch, frame->Handler, unwind_nested_handler);
        switch (res) {
        case ExceptionContinueSearch:
            break;
        case ExceptionCollidedUnwind:
            frame = dispatch;
            break;
        default:
            rl_fatal("RtlUnwind: invalid disposition %d", res);
        }
        teb->ExceptionList = frame->Next;   /* unlink this frame */
        frame = frame->Next;
    }
}

RL_EXPORT("kernel32.dll", "RtlUnwind", rl_RtlUnwind);
RL_EXPORT("ntdll.dll", "RtlUnwind", rl_RtlUnwind);
RL_EXPORT("kernel32.dll", "RtlCaptureContext", rl_capture_context);
RL_EXPORT("ntdll.dll", "RtlCaptureContext", rl_capture_context);

/* ---- POSIX fault bridge ---- */
static DWORD fault_to_code(int sig, const siginfo_t *si, DWORD *info0)
{
    *info0 = 0;
    switch (sig) {
    case SIGSEGV:
    case SIGBUS:
        return EXCEPTION_ACCESS_VIOLATION;
    case SIGILL:
        return EXCEPTION_ILLEGAL_INSTRUCTION;
    case SIGFPE:
        switch (si->si_code) {
        case FPE_INTDIV: return EXCEPTION_INT_DIVIDE_BY_ZERO;
        case FPE_INTOVF: return EXCEPTION_INT_OVERFLOW;
        case FPE_FLTDIV: return EXCEPTION_FLT_DIVIDE_BY_ZERO;
        case FPE_FLTOVF: return EXCEPTION_FLT_OVERFLOW;
        case FPE_FLTUND: return EXCEPTION_FLT_UNDERFLOW;
        case FPE_FLTRES: return EXCEPTION_FLT_INEXACT_RESULT;
        case FPE_FLTINV: return EXCEPTION_FLT_INVALID_OPERATION;
        default:         return EXCEPTION_INT_DIVIDE_BY_ZERO;
        }
    default:
        return EXCEPTION_ACCESS_VIOLATION;
    }
}

static void context_from_ucontext(CONTEXT *ctx, const ucontext_t *uc)
{
    const greg_t *r = uc->uc_mcontext.gregs;
    memset(ctx, 0, sizeof *ctx);
    ctx->ContextFlags = CONTEXT_FULL | CONTEXT_FLOATING_POINT;
    ctx->Edi = (DWORD)r[REG_EDI];
    ctx->Esi = (DWORD)r[REG_ESI];
    ctx->Ebx = (DWORD)r[REG_EBX];
    ctx->Edx = (DWORD)r[REG_EDX];
    ctx->Ecx = (DWORD)r[REG_ECX];
    ctx->Eax = (DWORD)r[REG_EAX];
    ctx->Ebp = (DWORD)r[REG_EBP];
    ctx->Eip = (DWORD)r[REG_EIP];
    ctx->Esp = (DWORD)r[REG_ESP];
    ctx->EFlags = (DWORD)r[REG_EFL];
    ctx->SegCs = (WORD)r[REG_CS];
    ctx->SegSs = (WORD)r[REG_SS];
    ctx->SegDs = (WORD)r[REG_DS];
    ctx->SegEs = (WORD)r[REG_ES];
    ctx->SegFs = (WORD)r[REG_FS];
    ctx->SegGs = (WORD)r[REG_GS];
    if (uc->uc_mcontext.fpregs)
        memcpy(&ctx->FloatSave, uc->uc_mcontext.fpregs, sizeof(FLOATING_SAVE_AREA));
}

int rl_seh_dispatch_signal(int sig, void *siginfo, void *ucontext)
{
    siginfo_t *si = siginfo;
    ucontext_t *uc = ucontext;
    greg_t *r = uc->uc_mcontext.gregs;
    void *fault_eip = (void *)(uintptr_t)r[REG_EIP];

    /* Only convert faults that happened in a loaded PE module and on a thread
     * that has a TEB (otherwise there is no SEH chain to dispatch on). */
    if (!rl_thread_has_teb() || !rl_module_by_addr(fault_eip))
        return 0;

    DWORD info0;
    DWORD code = fault_to_code(sig, si, &info0);

    /* Decide read/write/execute for an access violation from the page-fault
     * error code (i386: bit 1 = write, bit 4 = instruction fetch). */
    if (code == EXCEPTION_ACCESS_VIOLATION && sig == SIGSEGV) {
        unsigned err = (unsigned)r[REG_ERR];
        info0 = (err & 0x10) ? 8 : (err & 0x02) ? 1 : 0;
    }

    /* Build the exception record and context on the faulting thread's stack
     * and rewrite the ucontext so that returning from the signal handler
     * resumes in rl_raise_exception with those as arguments. */
    uintptr_t sp = (uintptr_t)r[REG_ESP];
    sp -= sizeof(CONTEXT);
    CONTEXT *ctx = (CONTEXT *)sp;
    sp -= sizeof(EXCEPTION_RECORD);
    EXCEPTION_RECORD *rec = (EXCEPTION_RECORD *)sp;

    context_from_ucontext(ctx, uc);
    memset(rec, 0, sizeof *rec);
    rec->ExceptionCode = code;
    rec->ExceptionFlags = 0;
    rec->ExceptionAddress = fault_eip;
    if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR) {
        rec->NumberParameters = 2;
        rec->ExceptionInformation[0] = info0;
        rec->ExceptionInformation[1] = (ULONG_PTR)si->si_addr;
    }

    sp &= ~(uintptr_t)0xf;
    sp -= 12;                                   /* ret, rec, ctx */
    ((void **)sp)[0] = (void *)rl_restore_context; /* dummy return target */
    ((void **)sp)[1] = rec;
    ((void **)sp)[2] = ctx;

    r[REG_ESP] = (greg_t)sp;
    r[REG_EIP] = (greg_t)(uintptr_t)rl_raise_exception;
    return 1;
}
