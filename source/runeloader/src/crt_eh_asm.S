/* Assembly entry points for the MSVC C++ exception runtime.
 *
 * The compiler-generated per-function handler does
 *     mov eax, offset FuncInfo ; jmp __CxxFrameHandler3
 * so __CxxFrameHandler{,2,3} take the function descriptor in EAX and the
 * four standard handler arguments on the stack. The call helpers run catch
 * funclets, filters, unwind funclets and copy constructors with EBP pointing
 * at the owning frame. Ported from Wine's dlls/msvcrt/except_i386.c
 * (call_handler, call_filter, call_finally_block, continue_after_catch,
 * call_copy_ctor, __CxxFrameHandler); reused under the LGPL. */
    .text

/* DWORD __CxxFrameHandler3(rec, frame, ctx, dispatch)  -- descr in EAX. */
    .globl rl_cxx_frame_handler3
    .globl rl_cxx_frame_handler2
    .globl rl_cxx_frame_handler
    .type rl_cxx_frame_handler3, @function
rl_cxx_frame_handler3:
rl_cxx_frame_handler2:
rl_cxx_frame_handler:
    pushl $0               /* nested_frame = NULL */
    pushl %eax             /* descr */
    pushl 24(%esp)         /* dispatch */
    pushl 24(%esp)         /* ctx */
    pushl 24(%esp)         /* frame */
    pushl 24(%esp)         /* rec */
    call rl_cxx_frame_handler_c
    addl $24, %esp
    ret
    .size rl_cxx_frame_handler3, .-rl_cxx_frame_handler3

/* void rl_call_copy_ctor(void *func, void *this, void *src, int has_vbase) */
    .globl rl_call_copy_ctor
    .type rl_call_copy_ctor, @function
rl_call_copy_ctor:
    pushl %ebp
    movl %esp, %ebp
    movl 12(%ebp), %ecx        /* this -> thiscall register */
    movl 20(%ebp), %eax        /* has_vbase */
    testl %eax, %eax
    je 1f
    pushl $1
    pushl 16(%ebp)             /* src */
    call *8(%ebp)
    jmp 2f
1:
    pushl 16(%ebp)             /* src */
    call *8(%ebp)
2:
    movl %ebp, %esp
    popl %ebp
    ret
    .size rl_call_copy_ctor, .-rl_call_copy_ctor

/* void rl_continue_after_catch(cxx_exception_frame *frame, void *addr) */
    .globl rl_continue_after_catch
    .type rl_continue_after_catch, @function
rl_continue_after_catch:
    movl 4(%esp), %edx         /* frame */
    movl 8(%esp), %eax         /* addr */
    movl -4(%edx), %esp        /* restore esp saved below the registration */
    leal 12(%edx), %ebp        /* ebp = &frame->ebp */
    jmp *%eax
    .size rl_continue_after_catch, .-rl_continue_after_catch

/* void rl_call_finally_block(void *code, void *base_ptr) */
    .globl rl_call_finally_block
    .type rl_call_finally_block, @function
rl_call_finally_block:
    movl 8(%esp), %ebp
    jmp *4(%esp)
    .size rl_call_finally_block, .-rl_call_finally_block

/* int rl_call_filter(int (*func)(PEXCEPTION_POINTERS), void *arg, void *ebp) */
    .globl rl_call_filter
    .type rl_call_filter, @function
rl_call_filter:
    pushl %ebp
    pushl 12(%esp)             /* arg */
    movl 20(%esp), %ebp        /* ebp */
    call *12(%esp)             /* func */
    popl %ebp
    popl %ebp
    ret
    .size rl_call_filter, .-rl_call_filter

/* void *rl_call_handler(void *(*func)(void), void *ebp) */
    .globl rl_call_handler
    .type rl_call_handler, @function
rl_call_handler:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 24(%esp), %ebp        /* ebp */
    call *20(%esp)             /* func */
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
    .size rl_call_handler, .-rl_call_handler

    .section .note.GNU-stack,"",@progbits
