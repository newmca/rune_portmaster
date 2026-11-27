/* msvcr90: math functions and the floating point control word. The x87
 * register-convention entry points (_CI*, _ftol) are in crt_x87.S. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <math.h>
#include <string.h>

#define MSVCR "msvcr90.dll"

/* ---- x87 register-convention entry points (crt_x87.S) ---- */

#define ASM_EXPORT(name)                          \
    extern void crt_##name(void);                 \
    RL_EXPORT(MSVCR, "_" #name, crt_##name)

ASM_EXPORT(CIsin);
ASM_EXPORT(CIcos);
ASM_EXPORT(CItan);
ASM_EXPORT(CIexp);
ASM_EXPORT(CIlog);
ASM_EXPORT(CIlog10);
ASM_EXPORT(CIacos);
ASM_EXPORT(CIasin);
ASM_EXPORT(CIpow);
ASM_EXPORT(CIfmod);
ASM_EXPORT(CIsqrt);
ASM_EXPORT(CIatan);
ASM_EXPORT(CIatan2);

extern void crt_ftol(void);
RL_EXPORT(MSVCR, "_ftol", crt_ftol);
/* The /arch:SSE2 name of the same helper (operand still in ST0). */
RL_EXPORT(MSVCR, "_ftol2", crt_ftol);
RL_EXPORT(MSVCR, "_ftol2_sse", crt_ftol);

/* ---- Plain functions: cdecl, doubles on the stack, result in ST0 ---- */

#define MATH1(name) \
    static double CDECL crt_m_##name(double x) { return name(x); } \
    RL_EXPORT(MSVCR, #name, crt_m_##name)
#define MATH2(name) \
    static double CDECL crt_m_##name(double x, double y) { return name(x, y); } \
    RL_EXPORT(MSVCR, #name, crt_m_##name)
#define MATHF1(name) \
    static float CDECL crt_m_##name(float x) { return name(x); } \
    RL_EXPORT(MSVCR, #name, crt_m_##name)
#define MATHF2(name) \
    static float CDECL crt_m_##name(float x, float y) { return name(x, y); } \
    RL_EXPORT(MSVCR, #name, crt_m_##name)

MATH1(sqrt); MATH1(sin); MATH1(cos); MATH1(tan); MATH1(asin); MATH1(acos); MATH1(atan);
MATH1(exp); MATH1(log); MATH1(log10); MATH1(fabs); MATH1(ceil); MATH1(floor);
MATH1(sinh); MATH1(cosh); MATH1(tanh);
MATH2(atan2); MATH2(pow); MATH2(fmod);
MATHF1(sqrtf); MATHF1(sinf); MATHF1(cosf); MATHF1(tanf); MATHF1(asinf); MATHF1(acosf);
MATHF1(atanf); MATHF1(expf); MATHF1(logf); MATHF1(log10f); MATHF1(fabsf); MATHF1(ceilf);
MATHF1(floorf);
MATHF2(atan2f); MATHF2(powf); MATHF2(fmodf);

static double CDECL crt_ldexp(double x, int e) { return ldexp(x, e); }
RL_EXPORT(MSVCR, "ldexp", crt_ldexp);

static double CDECL crt_frexp(double x, int *e) { return frexp(x, e); }
RL_EXPORT(MSVCR, "frexp", crt_frexp);

static double CDECL crt_modf(double x, double *ip) { return modf(x, ip); }
RL_EXPORT(MSVCR, "modf", crt_modf);

static double CDECL crt_hypot(double x, double y) { return hypot(x, y); }
RL_EXPORT(MSVCR, "_hypot", crt_hypot);

static double CDECL crt_copysign(double x, double y) { return copysign(x, y); }
RL_EXPORT(MSVCR, "_copysign", crt_copysign);

static int CDECL crt_isnan(double x) { return isnan(x) ? 1 : 0; }
RL_EXPORT(MSVCR, "_isnan", crt_isnan);

static int CDECL crt_finite(double x) { return isfinite(x) ? 1 : 0; }
RL_EXPORT(MSVCR, "_finite", crt_finite);

/* ---- Floating point control word ---- */

#define MCW_EM 0x0008001fu
#define EM_INEXACT 0x01u
#define EM_UNDERFLOW 0x02u
#define EM_OVERFLOW 0x04u
#define EM_ZERODIVIDE 0x08u
#define EM_INVALID 0x10u
#define EM_DENORMAL 0x00080000u
#define MCW_RC 0x0300u
#define MCW_PC 0x30000u
#define PC_53 0x10000u
#define PC_24 0x20000u
#define MCW_IC 0x40000u
#define MCW_ALL (MCW_EM | MCW_RC | MCW_PC | MCW_IC)
#define MCW_DN 0x03000000u   /* SSE denormal control: accepted, not applied */

/* x87 control word bits: IM 0x01, DM 0x02, ZM 0x04, OM 0x08, UM 0x10,
 * PM 0x20, PC 8-9 (00 = 24 bit, 10 = 53, 11 = 64), RC 10-11, IC 12. */
static unsigned x87_to_msvc(unsigned cw)
{
    unsigned r = 0;
    if (cw & 0x01) r |= EM_INVALID;
    if (cw & 0x02) r |= EM_DENORMAL;
    if (cw & 0x04) r |= EM_ZERODIVIDE;
    if (cw & 0x08) r |= EM_OVERFLOW;
    if (cw & 0x10) r |= EM_UNDERFLOW;
    if (cw & 0x20) r |= EM_INEXACT;
    r |= (cw & 0xc00) >> 2;
    switch (cw & 0x300) {
    case 0x000: r |= PC_24; break;
    case 0x200: r |= PC_53; break;
    default: break;   /* 64 bit: _PC_64 is 0 */
    }
    if (cw & 0x1000) r |= MCW_IC;
    return r;
}

static unsigned msvc_to_x87(unsigned m, unsigned old_cw)
{
    unsigned cw = old_cw & ~0x1f3fu;   /* keep the reserved bits */
    if (m & EM_INVALID) cw |= 0x01;
    if (m & EM_DENORMAL) cw |= 0x02;
    if (m & EM_ZERODIVIDE) cw |= 0x04;
    if (m & EM_OVERFLOW) cw |= 0x08;
    if (m & EM_UNDERFLOW) cw |= 0x10;
    if (m & EM_INEXACT) cw |= 0x20;
    cw |= (m & MCW_RC) << 2;
    switch (m & MCW_PC) {
    case PC_24: cw |= 0x000; break;
    case PC_53: cw |= 0x200; break;
    default: cw |= 0x300; break;
    }
    if (m & MCW_IC) cw |= 0x1000;
    return cw;
}

static unsigned read_cw(void)
{
    unsigned short cw;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    return cw;
}

static void write_cw(unsigned cw)
{
    unsigned short w = (unsigned short)cw;
    __asm__ volatile("fldcw %0" ::"m"(w));
}

/* Applies the masked bits of newval and returns the resulting control word
 * (MSVC returns the new value, not the previous one). */
static unsigned control87(unsigned newval, unsigned mask)
{
    unsigned old_cw = read_cw();
    unsigned cur = x87_to_msvc(old_cw);
    mask &= MCW_ALL;
    if (mask) {
        cur = (cur & ~mask) | (newval & mask);
        write_cw(msvc_to_x87(cur, old_cw));
        cur = x87_to_msvc(read_cw());
    }
    return cur;
}

static unsigned CDECL crt_control87(unsigned newval, unsigned mask) { return control87(newval, mask); }
RL_EXPORT(MSVCR, "_control87", crt_control87);

/* _controlfp never changes the denormal exception mask. */
static unsigned CDECL crt_controlfp(unsigned newval, unsigned mask)
{
    return control87(newval, mask & ~EM_DENORMAL);
}
RL_EXPORT(MSVCR, "_controlfp", crt_controlfp);

static int CDECL crt_controlfp_s(unsigned *cur, unsigned newval, unsigned mask)
{
    if ((newval & mask) & ~(MCW_ALL | MCW_DN)) {
        if (cur)
            *cur = control87(0, 0);
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    unsigned r = control87(newval, mask & ~EM_DENORMAL);
    if (cur)
        *cur = r;
    return 0;
}
RL_EXPORT(MSVCR, "_controlfp_s", crt_controlfp_s);

/* x87 part in *x86_cw; there is no SSE control word here (see the report). */
static int CDECL crt_control87_2(unsigned newval, unsigned mask, unsigned *x86_cw, unsigned *sse2_cw)
{
    unsigned r = control87(newval, mask);
    if (x86_cw)
        *x86_cw = r;
    if (sse2_cw)
        *sse2_cw = 0;
    return 1;
}
RL_EXPORT(MSVCR, "__control87_2", crt_control87_2);

static unsigned CDECL crt_clearfp(void)
{
    unsigned short sw;
    __asm__ volatile("fnstsw %0; fnclex" : "=m"(sw));
    unsigned r = 0;
    if (sw & 0x01) r |= EM_INVALID;
    if (sw & 0x02) r |= EM_DENORMAL;
    if (sw & 0x04) r |= EM_ZERODIVIDE;
    if (sw & 0x08) r |= EM_OVERFLOW;
    if (sw & 0x10) r |= EM_UNDERFLOW;
    if (sw & 0x20) r |= EM_INEXACT;
    return r;
}
RL_EXPORT(MSVCR, "_clearfp", crt_clearfp);

static void CDECL crt_fpreset(void)
{
    __asm__ volatile("fninit");
}
RL_EXPORT(MSVCR, "_fpreset", crt_fpreset);
