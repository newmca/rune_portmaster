/* Assembly side of structured exception handling: context capture and
 * restore, the RaiseException and RtlUnwind entry points, the protected
 * handler call, the C __try helper and the signal trampoline.
 *
 * RtlCaptureContext, RtlUnwind and the handler call follow Wine's
 * dlls/ntdll/signal_i386.c (RtlCaptureContext, RtlUnwind, EXC_CallHandler /
 * call_exception_handler); runeloader reuses them under the LGPL.
 *
 * CONTEXT field offsets (win32.h struct _CONTEXT, sizeof == 0x2cc). */
#define CTX_FLAGS 0x00
#define CTX_FLOAT 0x1c
#define CTX_GS    0x8c
#define CTX_FS    0x90
#define CTX_ES    0x94
#define CTX_DS    0x98
#define CTX_EDI   0x9c
#define CTX_ESI   0xa0
#define CTX_EBX   0xa4
#define CTX_EDX   0xa8
#define CTX_ECX   0xac
#define CTX_EAX   0xb0
#define CTX_EBP   0xb4
#define CTX_EIP   0xb8
#define CTX_CS    0xbc
#define CTX_EFL   0xc0
#define CTX_ESP   0xc4
#define CTX_SS    0xc8
#define CTX_SIZE  0x2d0        /* sizeof(CONTEXT) rounded up to 16 */

    .text

/* void WINAPI rl_capture_context(CONTEXT *ctx)
 * The caller's registers; Ebp/Eip/Esp describe the caller's frame as if
 * the caller had returned (Wine's RtlCaptureContext). Returns ctx in eax. */
    .globl rl_capture_context
    .type rl_capture_context, @function
rl_capture_context:
    pushl %eax
    movl 8(%esp), %eax           /* ctx */
    movl $0x00010007, CTX_FLAGS(%eax)   /* CONTROL|INTEGER|SEGMENTS */
    movl %edi, CTX_EDI(%eax)
    movl %esi, CTX_ESI(%eax)
    movl %ebx, CTX_EBX(%eax)
    movl %edx, CTX_EDX(%eax)
    movl %ecx, CTX_ECX(%eax)
    xorl %edx, %edx
    movw %gs, %dx
    movl %edx, CTX_GS(%eax)
    movw %fs, %dx
    movl %edx, CTX_FS(%eax)
    movw %es, %dx
    movl %edx, CTX_ES(%eax)
    movw %ds, %dx
    movl %edx, CTX_DS(%eax)
    movw %cs, %dx
    movl %edx, CTX_CS(%eax)
    movw %ss, %dx
    movl %edx, CTX_SS(%eax)
    movl 0(%ebp), %edx
    movl %edx, CTX_EBP(%eax)     /* caller's saved ebp */
    movl 4(%ebp), %edx
    movl %edx, CTX_EIP(%eax)     /* caller's return address */
    leal 8(%ebp), %edx
    movl %edx, CTX_ESP(%eax)
    pushfl
    popl CTX_EFL(%eax)
    movl CTX_EDX(%eax), %edx     /* keep edx intact for the caller */
    popl CTX_EAX(%eax)           /* original eax */
    ret $4
    .size rl_capture_context, .-rl_capture_context

/* void rl_restore_context(CONTEXT *ctx)  -- cdecl, never returns.
 * The target EIP and EFLAGS are parked just below the target ESP, then
 * popped from there; the memory below a stack pointer is free to use. */
    .globl rl_restore_context
    .type rl_restore_context, @function
rl_restore_context:
    movl 4(%esp), %eax           /* ctx */
    testb $0x08, CTX_FLAGS(%eax) /* CONTEXT_FLOATING_POINT */
    jz 1f
    frstor CTX_FLOAT(%eax)
1:
    movl CTX_ESP(%eax), %ecx     /* target esp */
    movl CTX_EIP(%eax), %edx
    movl %edx, -4(%ecx)
    movl CTX_EFL(%eax), %edx
    movl %edx, -8(%ecx)
    movl CTX_EDI(%eax), %edi
    movl CTX_ESI(%eax), %esi
    movl CTX_EBX(%eax), %ebx
    movl CTX_EBP(%eax), %ebp
    movl CTX_EDX(%eax), %edx
    leal -8(%ecx), %esp
    movl CTX_ECX(%eax), %ecx
    movl CTX_EAX(%eax), %eax
    popfl
    ret
    .size rl_restore_context, .-rl_restore_context

/* void WINAPI rl_RaiseException(code, flags, nargs, args)
 * The context describes the caller right after RaiseException returned
 * (stdcall: 16 bytes of arguments popped). Returns only if a handler
 * continues execution, through rl_restore_context. */
    .globl rl_RaiseException
    .type rl_RaiseException, @function
rl_RaiseException:
    pushl %ebp
    movl %esp, %ebp
    subl $CTX_SIZE, %esp
    pushl %esp
    call rl_capture_context      /* eax = ctx = esp */
    movl 4(%ebp), %edx
    movl %edx, CTX_EIP(%eax)
    movl 0(%ebp), %edx
    movl %edx, CTX_EBP(%eax)
    leal 24(%ebp), %edx
    movl %edx, CTX_ESP(%eax)
    pushl %eax                   /* ctx */
    pushl 20(%ebp)               /* args */
    pushl 16(%ebp)               /* nargs */
    pushl 12(%ebp)               /* flags */
    pushl 8(%ebp)                /* code */
    call seh_raise_dispatch      /* never returns */
    ud2
    .size rl_RaiseException, .-rl_RaiseException

/* void WINAPI rl_RtlUnwind(end_frame, target_ip, rec, retval)
 * Keeps ebx/esi/edi/ebp for the caller (MSVC handlers rely on it) and
 * returns retval in eax. */
    .globl rl_RtlUnwind
    .type rl_RtlUnwind, @function
rl_RtlUnwind:
    pushl %ebp
    movl %esp, %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    subl $CTX_SIZE, %esp
    pushl %esp
    call rl_capture_context      /* eax = ctx */
    movl 4(%ebp), %edx
    movl %edx, CTX_EIP(%eax)
    movl 0(%ebp), %edx
    movl %edx, CTX_EBP(%eax)
    leal 24(%ebp), %edx
    movl %edx, CTX_ESP(%eax)
    pushl %eax                   /* ctx */
    pushl 20(%ebp)               /* retval */
    pushl 16(%ebp)               /* rec */
    pushl 12(%ebp)               /* target_ip */
    pushl 8(%ebp)                /* end_frame */
    call seh_unwind_dispatch
    movl 20(%ebp), %eax
    leal -12(%ebp), %esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret $16
    .size rl_RtlUnwind, .-rl_RtlUnwind

/* EXCEPTION_DISPOSITION rl_call_exception_handler(rec, frame, ctx, dispatch,
 *                                                 handler, nested_handler)
 * Calls handler(rec, frame, ctx, dispatch) under a nested registration
 * { Next, nested_handler, frame } so that an exception raised (or an unwind
 * started) inside the handler is recognised as nested. */
    .globl rl_call_exception_handler
    .type rl_call_exception_handler, @function
rl_call_exception_handler:
    pushl %ebp
    movl %esp, %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    pushl 12(%ebp)               /* prevFrame = frame */
    pushl 28(%ebp)               /* Handler = nested_handler */
    pushl %fs:0                  /* Next */
    movl %esp, %fs:0             /* nested frame at ebp-24 */
    pushl 20(%ebp)
    pushl 16(%ebp)
    pushl 12(%ebp)
    pushl 8(%ebp)
    cld
    call *24(%ebp)
    movl -24(%ebp), %ecx
    movl %ecx, %fs:0
    leal -12(%ebp), %esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
    .size rl_call_exception_handler, .-rl_call_exception_handler

    .section .note.GNU-stack,"",@progbits
