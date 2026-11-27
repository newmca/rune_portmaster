/* Entry points of the thunks core_pe.c generates. Each thunk is
 *   push <api index>; call <hook>
 * so at hook entry: [esp] = return into the thunk, [esp+4] = api index,
 * [esp+8] = the game's return address, [esp+12] = the call's arguments. */
    .text

    .globl rl_unimpl_hook
    .type rl_unimpl_hook, @function
rl_unimpl_hook:
    movl 4(%esp), %eax
    movl 8(%esp), %edx
    andl $-16, %esp
    subl $8, %esp
    pushl %edx
    pushl %eax
    call rl_unimplemented
    ud2

/* Logs the call, then returns into the thunk (popping the index), which
 * jumps to the implementation with the game's stack untouched. */
    .globl rl_trace_hook
    .type rl_trace_hook, @function
rl_trace_hook:
    pushal
    pushfl
    movl %esp, %ebp
    leal 48(%esp), %eax
    movl 44(%esp), %edx
    movl 40(%esp), %ecx
    andl $-16, %esp
    subl $4, %esp
    pushl %eax
    pushl %edx
    pushl %ecx
    call rl_trace_call
    movl %ebp, %esp
    popfl
    popal
    ret $4

    .section .note.GNU-stack,"",@progbits
