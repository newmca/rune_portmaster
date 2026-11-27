/* msvcr90: the x87 register-convention math entry points (_CI*, _ftol).
 *
 * MSVC code calls these with the operand(s) in ST0 (and ST1) and takes the
 * result in ST0; values it still needs stay on the x87 stack below, so the
 * entry points must not use more than a few extra stack slots. Only eax,
 * ecx and edx may be clobbered. Two operands: the first C argument is in
 * ST1, the second in ST0 (checked against Rune's appAtan2 in Core.dll, which
 * pushes Y then X).
 *
 * Most are done with the x87 instructions themselves, as msvcrt does. The
 * ones with too many special cases for that (pow, and exp outside a safe
 * range) save the whole x87 state, call the host libm on an empty stack and
 * restore the state, so libm's own x87 use can never overflow the stack the
 * caller has partly filled. */

    .text

/* ---- helpers ---- */

/* Reduces the angle in ST0 modulo 2*pi (fprem1) after fsin/fcos/fptan
 * reported an operand beyond +-2^63 (C2 set). Leaves the reduced angle in
 * ST0. */
    .macro REDUCE_ANGLE
    fldpi
    fadd %st(0), %st
    fxch %st(1)
9:  fprem1
    fnstsw %ax
    testb $4, %ah
    jnz 9b
    fstp %st(1)
    .endm

/* Spills the operand(s), calls a libm function on an empty x87 stack and
 * puts the result back. NARGS is 1 (operand in ST0) or 2 (ST1, ST0).
 *
 * Every live register is popped to memory (fstpt keeps all 80 bits) and
 * reloaded afterwards; the number of live registers comes from TOP in the
 * status word, since x87 code keeps strict stack discipline. Not
 * fnsave/frstor: box64 (v0.4.4) saves zeros and an inverted tag word with
 * fnsave, so the caller's values would be lost.
 * Frame: [0] arg1 [8] arg2 [16] result [32] spilled registers (8 x 10
 * bytes, ST0 first) [112] their count. libm runs under the caller's
 * control word. */
    .macro SPILL_CALL name, cfunc, nargs
    .globl \name
    .type \name, @function
\name:
    pushl %ebp
    movl %esp, %ebp
    andl $-16, %esp
    subl $128, %esp
    fnstsw %ax
    movzwl %ax, %ecx
    shrl $11, %ecx
    negl %ecx
    andl $7, %ecx               /* live = (8 - TOP) mod 8 ... */
    jnz 1f
    movl $8, %ecx               /* ... and a full stack wraps to 0 */
1:  movl %ecx, 112(%esp)
    leal 32(%esp), %edx
2:  fstpt (%edx)
    addl $10, %edx
    decl %ecx
    jnz 2b
    .if \nargs == 1
    fldt 32(%esp)               /* ST0 */
    fstpl (%esp)
    .else
    fldt 42(%esp)               /* ST1: the first argument */
    fstpl (%esp)
    fldt 32(%esp)               /* ST0: the second */
    fstpl 8(%esp)
    .endif
    call \cfunc
    fstpl 16(%esp)
    /* Reload what lay below the operand(s), deepest register first. */
    movl 112(%esp), %ecx
    leal (%ecx,%ecx,4), %edx    /* count * 10 */
    leal 22(%esp,%edx,2), %edx  /* &spill[count - 1] = 32 + 10*count - 10 */
    subl $\nargs, %ecx
    jle 4f
3:  fldt (%edx)
    subl $10, %edx
    decl %ecx
    jnz 3b
4:  fldl 16(%esp)
    movl %ebp, %esp
    popl %ebp
    ret
    .size \name, . - \name
    .endm

    SPILL_CALL crt_CIpow, pow, 2
    SPILL_CALL crt_ci_exp_spill, exp, 1

/* ---- trigonometry ---- */

    .globl crt_CIsin
    .type crt_CIsin, @function
crt_CIsin:
    fsin
    fnstsw %ax
    testb $4, %ah
    jz 1f
    REDUCE_ANGLE
    fsin
1:  ret
    .size crt_CIsin, . - crt_CIsin

    .globl crt_CIcos
    .type crt_CIcos, @function
crt_CIcos:
    fcos
    fnstsw %ax
    testb $4, %ah
    jz 1f
    REDUCE_ANGLE
    fcos
1:  ret
    .size crt_CIcos, . - crt_CIcos

    .globl crt_CItan
    .type crt_CItan, @function
crt_CItan:
    fptan
    fnstsw %ax
    testb $4, %ah
    jnz 1f
    fstp %st(0)                 /* fptan pushes 1.0 after the tangent */
    ret
1:  REDUCE_ANGLE
    fptan
    fstp %st(0)
    ret
    .size crt_CItan, . - crt_CItan

    .globl crt_CIatan
    .type crt_CIatan, @function
crt_CIatan:
    fld1
    fpatan
    ret
    .size crt_CIatan, . - crt_CIatan

    .globl crt_CIatan2
    .type crt_CIatan2, @function
crt_CIatan2:
    fpatan                      /* atan(ST1 / ST0), quadrant from the signs */
    ret
    .size crt_CIatan2, . - crt_CIatan2

/* acos(x) = atan2(sqrt(1 - x*x), x), asin(x) = atan2(x, sqrt(1 - x*x)) */
    .globl crt_CIacos
    .type crt_CIacos, @function
crt_CIacos:
    fld %st(0)
    fmul %st(0), %st
    fld1
    fsubp %st, %st(1)           /* ST0 = 1 - x*x (the AT&T assembler swaps these two forms) */
    fsqrt
    fxch %st(1)
    fpatan
    ret
    .size crt_CIacos, . - crt_CIacos

    .globl crt_CIasin
    .type crt_CIasin, @function
crt_CIasin:
    fld %st(0)
    fmul %st(0), %st
    fld1
    fsubp %st, %st(1)
    fsqrt
    fpatan
    ret
    .size crt_CIasin, . - crt_CIasin

/* ---- exp, logarithms, sqrt, fmod ---- */

/* e^x = 2^(x*log2(e)) split into an integer and a fractional power of two.
 * Beyond |x| = 700 and for NaN the host exp is used. */
    .globl crt_CIexp
    .type crt_CIexp, @function
crt_CIexp:
    fld %st(0)
    fabs
    fldl crt_exp_limit
    fcomip %st(1), %st
    fstp %st(0)
    jp crt_ci_exp_spill
    jb crt_ci_exp_spill
    fldl2e
    fmulp %st, %st(1)
    fld %st(0)
    frndint
    fxch %st(1)
    fsub %st(1), %st            /* ST0 = y - round(y), ST1 = round(y) */
    f2xm1
    fld1
    faddp %st, %st(1)
    fscale
    fstp %st(1)
    ret
    .size crt_CIexp, . - crt_CIexp

    .globl crt_CIlog
    .type crt_CIlog, @function
crt_CIlog:
    fldln2
    fxch %st(1)
    fyl2x
    ret
    .size crt_CIlog, . - crt_CIlog

    .globl crt_CIlog10
    .type crt_CIlog10, @function
crt_CIlog10:
    fldlg2
    fxch %st(1)
    fyl2x
    ret
    .size crt_CIlog10, . - crt_CIlog10

    .globl crt_CIsqrt
    .type crt_CIsqrt, @function
crt_CIsqrt:
    fsqrt
    ret
    .size crt_CIsqrt, . - crt_CIsqrt

/* fmod(ST1, ST0): fprem truncates, which is exactly fmod. */
    .globl crt_CIfmod
    .type crt_CIfmod, @function
crt_CIfmod:
    fxch %st(1)                 /* ST0 = dividend, ST1 = divisor */
1:  fprem
    fnstsw %ax
    testb $4, %ah
    jnz 1b
    fstp %st(1)
    ret
    .size crt_CIfmod, . - crt_CIfmod

/* ---- _ftol ---- */

/* ST0 -> 64-bit integer by truncation in EDX:EAX, popping ST0. The
 * rounding mode is forced to "chop" around fistp and restored. */
    .globl crt_ftol
    .type crt_ftol, @function
crt_ftol:
    subl $12, %esp
    fnstcw 8(%esp)
    movzwl 8(%esp), %eax
    orl $0x0c00, %eax
    movw %ax, 10(%esp)
    fldcw 10(%esp)
    fistpll (%esp)
    fldcw 8(%esp)
    movl (%esp), %eax
    movl 4(%esp), %edx
    addl $12, %esp
    ret
    .size crt_ftol, . - crt_ftol

    .section .rodata
    .align 8
crt_exp_limit:
    .double 700.0

    .section .note.GNU-stack,"",@progbits
