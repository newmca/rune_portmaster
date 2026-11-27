/* msvcr90: the printf formatting engine and the string-buffer members of
 * the printf family. MSVC 2008 semantics, not glibc's:
 *  - %s/%c follow the width of the function (wide in the w* functions),
 *    %S/%C the opposite, %hs/%hc always narrow, %ls/%lc/%ws/%wc always wide;
 *  - %p prints eight upper-case hex digits;
 *  - floating point is converted from 17 significant digits (the CRT never
 *    prints more), rounded half away from zero, with three exponent digits
 *    and "1.#INF00"/"1.#QNAN0"/"-1.#IND00" for infinities and NaNs;
 *  - the zero flag also pads strings. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MSVCR "msvcr90.dll"

enum { F_LEFT = 1, F_PLUS = 2, F_SPACE = 4, F_ALT = 8, F_ZERO = 16 };
enum { SZ_DEFAULT, SZ_H, SZ_L, SZ_64, SZ_W };

static inline unsigned fget(const void *f, int wide, size_t i)
{
    return wide ? ((const WCHAR *)f)[i] : ((const unsigned char *)f)[i];
}

static inline void out(crt_sink *s, unsigned ch)
{
    s->put(s, ch);
    s->count++;
}

static void out_n(crt_sink *s, unsigned ch, long n)
{
    while (n-- > 0)
        out(s, ch);
}

/* A character of the argument's width as the output's width. */
static unsigned conv_out(unsigned ch, int arg_wide, int out_wide)
{
    if (arg_wide == out_wide)
        return ch;
    if (out_wide)
        return rl_cp1252_to_wc((unsigned char)ch);
    int c = rl_wc_to_cp1252((WCHAR)ch);
    return c < 0 ? '?' : (unsigned)c;
}

/* prefix, zeros, body, with width padding. */
static void emit_field(crt_sink *s, int flags, int width, const char *prefix, long zeros,
                       const char *body, size_t blen, int zero_ok)
{
    size_t plen = strlen(prefix);
    long total = (long)(plen + (size_t)zeros + blen);
    long padn = width > total ? width - total : 0;
    if (!(flags & F_LEFT)) {
        if ((flags & F_ZERO) && zero_ok)
            zeros += padn;
        else
            out_n(s, ' ', padn);
        padn = 0;
    }
    for (size_t i = 0; i < plen; i++)
        out(s, (unsigned char)prefix[i]);
    out_n(s, '0', zeros);
    for (size_t i = 0; i < blen; i++)
        out(s, (unsigned char)body[i]);
    out_n(s, ' ', padn);
}

/* ---- Floating point ---- */

#define NDIG 17
#define MAX_PREC 512

/* 17 significant decimal digits of v >= 0 (the most the CRT ever prints)
 * and the decimal point position: v = 0.d0d1d2... * 10^decpt. */
static void get_digits(double v, char d[NDIG + 1], int *decpt)
{
    if (v == 0) {
        memset(d, '0', NDIG);
        d[NDIG] = 0;
        *decpt = 1;
        return;
    }
    char tmp[48];
    snprintf(tmp, sizeof tmp, "%.16e", v);
    d[0] = tmp[0];
    memcpy(d + 1, tmp + 2, NDIG - 1);
    d[NDIG] = 0;
    *decpt = atoi(strchr(tmp, 'e') + 1) + 1;
}

/* Rounds the digit string to n digits (half up), zero-filling the rest; a
 * carry out of the first digit moves the decimal point. */
static void round_digits(char *d, int *decpt, int n)
{
    if (n >= NDIG)
        return;
    int up = d[n] >= '5';
    for (int i = n; i < NDIG; i++)
        d[i] = '0';
    if (!up)
        return;
    int i = n - 1;
    while (i >= 0 && d[i] == '9')
        d[i--] = '0';
    if (i >= 0) {
        d[i]++;
    } else {
        d[0] = '1';
        (*decpt)++;
    }
}

static char *emit_f(char *o, const char *d, int decpt, int p, int alt)
{
    if (decpt <= 0)
        *o++ = '0';
    else
        for (int i = 0; i < decpt; i++)
            *o++ = i < NDIG ? d[i] : '0';
    if (p > 0 || alt)
        *o++ = '.';
    for (int i = 0; i < p; i++) {
        int idx = decpt + i;
        *o++ = (idx >= 0 && idx < NDIG) ? d[idx] : '0';
    }
    return o;
}

static char *emit_e(char *o, const char *d, int decpt, int p, int alt, int upper)
{
    int zero = 1;
    for (int i = 0; i < NDIG; i++)
        if (d[i] != '0')
            zero = 0;
    *o++ = d[0];
    if (p > 0 || alt)
        *o++ = '.';
    for (int i = 1; i <= p; i++)
        *o++ = i < NDIG ? d[i] : '0';
    int e = zero ? 0 : decpt - 1;
    *o++ = upper ? 'E' : 'e';
    *o++ = e < 0 ? '-' : '+';
    o += sprintf(o, "%03d", e < 0 ? -e : e);
    return o;
}

/* Strips trailing fraction zeros (and a bare '.') from a %g result,
 * keeping any exponent. */
static char *strip_zeros(char *start, char *end)
{
    char *e = memchr(start, 'e', (size_t)(end - start));
    if (!e)
        e = memchr(start, 'E', (size_t)(end - start));
    char *mant_end = e ? e : end;
    if (!memchr(start, '.', (size_t)(mant_end - start)))
        return end;
    char *z = mant_end;
    while (z > start && z[-1] == '0')
        z--;
    if (z > start && z[-1] == '.')
        z--;
    if (e) {
        memmove(z, e, (size_t)(end - e));
        return z + (end - e);
    }
    return z;
}

static size_t fmt_special(char *out_, uint64_t bits, int conv, int prec)
{
    uint64_t mant = bits & 0xfffffffffffffULL;
    const char *name;
    if (!mant)
        name = "#INF";
    else if ((bits >> 63) && mant == 0x8000000000000ULL)
        name = "#IND";
    else if (mant & 0x8000000000000ULL)
        name = "#QNAN";
    else
        name = "#SNAN";
    char *o = out_;
    *o++ = '1';
    if (conv == 'g' || conv == 'G') {
        *o++ = '.';
        o += sprintf(o, "%s", name);
        return (size_t)(o - out_);
    }
    if (prec < 0)
        prec = 6;
    if (prec > 0) {
        *o++ = '.';
        size_t nl = strlen(name);
        for (int i = 0; i < prec; i++)
            *o++ = (size_t)i < nl ? name[i] : '0';
    }
    if (conv == 'e' || conv == 'E')
        o += sprintf(o, "%c+000", conv);
    return (size_t)(o - out_);
}

/* Formats |v| (or the special value) for %e %E %f %F %g %G %a %A into out_
 * (at least 1100 bytes); *neg gets the sign. */
static size_t fmt_double(char *out_, double v, int conv, int prec, int alt, int *neg)
{
    uint64_t bits;
    memcpy(&bits, &v, sizeof bits);
    *neg = (int)(bits >> 63);
    if (((bits >> 52) & 0x7ff) == 0x7ff)
        return fmt_special(out_, bits, conv, prec);
    v = fabs(v);

    if (conv == 'a' || conv == 'A') {
        char fmtbuf[16];
        snprintf(fmtbuf, sizeof fmtbuf, "%%%s%s%c", alt ? "#" : "", prec >= 0 ? ".*" : "", conv);
        return (size_t)(prec >= 0 ? snprintf(out_, 1100, fmtbuf, prec, v) : snprintf(out_, 1100, fmtbuf, v));
    }

    char d[NDIG + 1];
    int decpt;
    get_digits(v, d, &decpt);
    int p = prec < 0 ? 6 : (prec > MAX_PREC ? MAX_PREC : prec);
    char *o = out_;

    switch (conv) {
    case 'f':
    case 'F': {
        int n = decpt + p;
        if (n < 0)
            memset(d, '0', NDIG);
        else
            round_digits(d, &decpt, n);
        o = emit_f(o, d, decpt, p, alt);
        break;
    }
    case 'e':
    case 'E':
        round_digits(d, &decpt, p + 1);
        o = emit_e(o, d, decpt, p, alt, conv == 'E');
        break;
    default: {   /* g, G */
        int P = prec < 0 ? 6 : (prec == 0 ? 1 : (prec > MAX_PREC ? MAX_PREC : prec));
        round_digits(d, &decpt, P);
        int x = decpt - 1;
        if (x < -4 || x >= P)
            o = emit_e(o, d, decpt, P - 1, alt, conv == 'G');
        else
            o = emit_f(o, d, decpt, P - 1 - x, alt);
        if (!alt)
            o = strip_zeros(out_, o);
        break;
    }
    }
    return (size_t)(o - out_);
}

/* ---- The engine ---- */

static void emit_string(crt_sink *s, int flags, int width, int prec, const void *str,
                        int arg_wide, int out_wide)
{
    size_t len = 0;
    if (prec < 0)
        while (fget(str, arg_wide, len))
            len++;
    else
        while ((int)len < prec && fget(str, arg_wide, len))
            len++;
    long padn = width > (long)len ? width - (long)len : 0;
    if (!(flags & F_LEFT))
        out_n(s, (flags & F_ZERO) ? '0' : ' ', padn);
    for (size_t i = 0; i < len; i++)
        out(s, conv_out(fget(str, arg_wide, i), arg_wide, out_wide));
    if (flags & F_LEFT)
        out_n(s, ' ', padn);
}

int crt_format(crt_sink *s, const void *fmt, int fw, va_list ap)
{
    size_t i = 0;
    unsigned c;
    static const char null_narrow[] = "(null)";
    static const WCHAR null_wide[] = { '(', 'n', 'u', 'l', 'l', ')', 0 };

    while ((c = fget(fmt, fw, i)) != 0) {
        if (c != '%') {
            out(s, c);
            i++;
            continue;
        }
        i++;
        int flags = 0, width = 0, prec = -1, size = SZ_DEFAULT;
        for (;; i++) {
            c = fget(fmt, fw, i);
            if (c == '-') flags |= F_LEFT;
            else if (c == '+') flags |= F_PLUS;
            else if (c == ' ') flags |= F_SPACE;
            else if (c == '#') flags |= F_ALT;
            else if (c == '0') flags |= F_ZERO;
            else break;
        }
        if (c == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                flags |= F_LEFT;
                width = -width;
            }
            c = fget(fmt, fw, ++i);
        } else {
            while (c >= '0' && c <= '9') {
                width = width * 10 + (int)(c - '0');
                c = fget(fmt, fw, ++i);
            }
        }
        if (c == '.') {
            prec = 0;
            c = fget(fmt, fw, ++i);
            if (c == '*') {
                prec = va_arg(ap, int);   /* negative: as if absent */
                c = fget(fmt, fw, ++i);
            } else {
                while (c >= '0' && c <= '9') {
                    prec = prec * 10 + (int)(c - '0');
                    c = fget(fmt, fw, ++i);
                }
            }
        }
        for (;; c = fget(fmt, fw, ++i)) {
            if (c == 'h') size = SZ_H;
            else if (c == 'l') size = (size == SZ_L) ? SZ_64 : SZ_L;
            else if (c == 'L') size = SZ_64;
            else if (c == 'w') size = SZ_W;
            else if (c == 'I') {
                if (fget(fmt, fw, i + 1) == '6' && fget(fmt, fw, i + 2) == '4') {
                    size = SZ_64;
                    i += 2;
                } else if (fget(fmt, fw, i + 1) == '3' && fget(fmt, fw, i + 2) == '2') {
                    size = SZ_DEFAULT;
                    i += 2;
                }
            } else break;
        }
        if (!c)
            break;
        i++;

        switch (c) {
        case '%':
            out(s, '%');
            break;

        case 'c':
        case 'C': {
            int arg_wide = (c == 'c') ? fw : !fw;
            if (size == SZ_H) arg_wide = 0;
            else if (size == SZ_L || size == SZ_W) arg_wide = 1;
            unsigned ch = (unsigned)va_arg(ap, int);
            ch &= arg_wide ? 0xffff : 0xff;
            long padn = width > 1 ? width - 1 : 0;
            if (!(flags & F_LEFT))
                out_n(s, (flags & F_ZERO) ? '0' : ' ', padn);
            out(s, conv_out(ch, arg_wide, fw));
            if (flags & F_LEFT)
                out_n(s, ' ', padn);
            break;
        }

        case 's':
        case 'S': {
            int arg_wide = (c == 's') ? fw : !fw;
            if (size == SZ_H) arg_wide = 0;
            else if (size == SZ_L || size == SZ_W) arg_wide = 1;
            const void *str = va_arg(ap, const void *);
            if (!str) {
                arg_wide = fw;
                str = fw ? (const void *)null_wide : (const void *)null_narrow;
            }
            emit_string(s, flags, width, prec, str, arg_wide, fw);
            break;
        }

        case 'd':
        case 'i':
        case 'u':
        case 'o':
        case 'x':
        case 'X':
        case 'p': {
            int is_signed = (c == 'd' || c == 'i');
            unsigned long long v;
            int neg = 0;
            if (c == 'p') {
                v = (uintptr_t)va_arg(ap, void *);
            } else if (size == SZ_64) {
                v = va_arg(ap, unsigned long long);
            } else {
                unsigned u = va_arg(ap, unsigned);
                if (size == SZ_H)
                    v = is_signed ? (unsigned long long)(long long)(short)u : (unsigned short)u;
                else
                    v = is_signed ? (unsigned long long)(long long)(int)u : u;
            }
            if (is_signed && (long long)v < 0) {
                neg = 1;
                v = 0 - v;
            }
            unsigned radix = (c == 'o') ? 8 : (c == 'u' || c == 'd' || c == 'i') ? 10 : 16;
            const char *alpha = (c == 'X' || c == 'p') ? "0123456789ABCDEF" : "0123456789abcdef";
            char tmp[72], digits[72];
            size_t n = 0, nd = 0;
            do {
                tmp[n++] = alpha[v % radix];
                v /= radix;
            } while (v);
            int is_zero = (n == 1 && tmp[0] == '0');
            while (n)
                digits[nd++] = tmp[--n];
            digits[nd] = 0;

            const char *prefix = "";
            long zeros = 0;
            int zero_ok = 1;
            if (c == 'p') {
                zeros = nd < 8 ? 8 - (long)nd : 0;
            } else {
                if (prec >= 0) {
                    zero_ok = 0;
                    if (prec == 0 && is_zero)
                        nd = 0;
                    if ((long)nd < prec)
                        zeros = prec - (long)nd;
                }
                if (is_signed) {
                    if (neg) prefix = "-";
                    else if (flags & F_PLUS) prefix = "+";
                    else if (flags & F_SPACE) prefix = " ";
                } else if ((flags & F_ALT) && !is_zero) {
                    if (c == 'x') prefix = "0x";
                    else if (c == 'X') prefix = "0X";
                }
                if (c == 'o' && (flags & F_ALT) && zeros == 0 && (nd == 0 || digits[0] != '0'))
                    zeros = 1;
            }
            emit_field(s, flags, width, prefix, zeros, digits, nd, zero_ok);
            break;
        }

        case 'e':
        case 'E':
        case 'f':
        case 'F':
        case 'g':
        case 'G':
        case 'a':
        case 'A': {
            double v = va_arg(ap, double);
            char buf[1200];
            int neg;
            size_t n = fmt_double(buf, v, (int)c, prec, flags & F_ALT, &neg);
            const char *prefix = neg ? "-" : (flags & F_PLUS) ? "+" : (flags & F_SPACE) ? " " : "";
            /* Infinities and NaNs are never zero padded. */
            int special = (n > 2 && buf[1] == '.' && buf[2] == '#');
            emit_field(s, flags, width, prefix, 0, buf, n, !special);
            break;
        }

        case 'n': {
            int *p = va_arg(ap, int *);
            if (p)
                *p = (int)s->count;
            break;
        }

        default:
            /* Unknown conversion: print it literally. */
            out(s, c);
            break;
        }
    }
    return (int)s->count;
}

/* ---- Buffer sinks and the sprintf family ---- */

static void bufsink_put(crt_sink *s, unsigned ch)
{
    crt_bufsink *b = (crt_bufsink *)s;
    if (s->count >= b->cap)
        return;
    if (b->wide)
        ((WCHAR *)b->buf)[s->count] = (WCHAR)ch;
    else
        ((char *)b->buf)[s->count] = (char)ch;
}

void crt_bufsink_init(crt_bufsink *b, void *buf, size_t cap, int wide)
{
    b->base.put = bufsink_put;
    b->base.count = 0;
    b->buf = buf;
    b->cap = cap;
    b->wide = wide;
}

static void store_nul(void *buf, size_t pos, int wide)
{
    if (wide)
        ((WCHAR *)buf)[pos] = 0;
    else
        ((char *)buf)[pos] = 0;
}

/* _vsnprintf/_vsnwprintf: the result is terminated only if it fits with
 * room to spare; if it does not fit, count characters are written and -1
 * is returned. */
int crt_vsnprintf_msvc(void *buf, size_t count, const void *fmt, int wide, va_list ap)
{
    crt_bufsink b;
    crt_bufsink_init(&b, buf, count, wide);
    int n = crt_format(&b.base, fmt, wide, ap);
    if (n < 0)
        return -1;
    if ((size_t)n < count) {
        store_nul(buf, (size_t)n, wide);
        return n;
    }
    return (size_t)n == count ? n : -1;
}

/* The _s functions fail (buffer emptied, ERANGE) if output plus terminator
 * does not fit. */
static int vsprintf_s_common(void *buf, size_t size, const void *fmt, int wide, va_list ap)
{
    if (!buf || !size || !fmt) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    crt_bufsink b;
    crt_bufsink_init(&b, buf, size - 1, wide);
    int n = crt_format(&b.base, fmt, wide, ap);
    if (n < 0 || (size_t)n >= size) {
        store_nul(buf, 0, wide);
        crt_errno = n < 0 ? CRT_EINVAL : CRT_ERANGE;
        return -1;
    }
    store_nul(buf, (size_t)n, wide);
    return n;
}

static int vsprintf_unbounded(void *buf, const void *fmt, int wide, va_list ap)
{
    crt_bufsink b;
    crt_bufsink_init(&b, buf, (size_t)-1 / 4, wide);
    int n = crt_format(&b.base, fmt, wide, ap);
    if (n >= 0)
        store_nul(buf, (size_t)n, wide);
    return n;
}

static int vcount(const void *fmt, int wide, va_list ap)
{
    crt_bufsink b;
    crt_bufsink_init(&b, NULL, 0, wide);
    return crt_format(&b.base, fmt, wide, ap);
}

#define VA_BODY(last, call)       \
    va_list ap;                   \
    va_start(ap, last);           \
    int r = call;                 \
    va_end(ap);                   \
    return r

/* narrow */
static int CDECL crt_sprintf(char *buf, const char *fmt, ...) { VA_BODY(fmt, vsprintf_unbounded(buf, fmt, 0, ap)); }
RL_EXPORT(MSVCR, "sprintf", crt_sprintf);
static int CDECL crt_vsprintf(char *buf, const char *fmt, void *args)
{
    return vsprintf_unbounded(buf, fmt, 0, crt_va_from_ptr(args));
}
RL_EXPORT(MSVCR, "vsprintf", crt_vsprintf);
static int CDECL crt_snprintf(char *buf, size_t n, const char *fmt, ...) { VA_BODY(fmt, crt_vsnprintf_msvc(buf, n, fmt, 0, ap)); }
RL_EXPORT(MSVCR, "_snprintf", crt_snprintf);
static int CDECL crt_vsnprintf(char *buf, size_t n, const char *fmt, void *args)
{
    return crt_vsnprintf_msvc(buf, n, fmt, 0, crt_va_from_ptr(args));
}
RL_EXPORT(MSVCR, "_vsnprintf", crt_vsnprintf);
static int CDECL crt_sprintf_s(char *buf, size_t size, const char *fmt, ...) { VA_BODY(fmt, vsprintf_s_common(buf, size, fmt, 0, ap)); }
RL_EXPORT(MSVCR, "sprintf_s", crt_sprintf_s);
static int CDECL crt_vsprintf_s(char *buf, size_t size, const char *fmt, void *args)
{
    return vsprintf_s_common(buf, size, fmt, 0, crt_va_from_ptr(args));
}
RL_EXPORT(MSVCR, "vsprintf_s", crt_vsprintf_s);
static int CDECL crt_scprintf(const char *fmt, ...) { VA_BODY(fmt, vcount(fmt, 0, ap)); }
RL_EXPORT(MSVCR, "_scprintf", crt_scprintf);
static int CDECL crt_vscprintf(const char *fmt, void *args) { return vcount(fmt, 0, crt_va_from_ptr(args)); }
RL_EXPORT(MSVCR, "_vscprintf", crt_vscprintf);

/* _snprintf_s(buf, size, count, fmt, ...): count may be _TRUNCATE (-1). */
static int CDECL crt_snprintf_s(char *buf, size_t size, size_t count, const char *fmt, ...)
{
    if (!buf || !size) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    size_t limit = count == (size_t)-1 || count >= size ? size - 1 : count;
    va_list ap;
    va_start(ap, fmt);
    crt_bufsink b;
    crt_bufsink_init(&b, buf, limit, 0);
    int n = crt_format(&b.base, fmt, 0, ap);
    va_end(ap);
    if (n < 0 || (size_t)n > limit) {
        buf[limit] = 0;
        if (count != (size_t)-1 && count < size)
            return -1;
        crt_errno = CRT_STRUNCATE;
        return -1;
    }
    buf[n] = 0;
    return n;
}
RL_EXPORT(MSVCR, "_snprintf_s", crt_snprintf_s);

/* wide: swprintf and vswprintf are the old (buffer, format, ...) forms; the
 * ISO form VS2008 headers inline calls _swprintf_c/_vswprintf_c. */
static int CDECL crt_swprintf(WCHAR *buf, const WCHAR *fmt, ...) { VA_BODY(fmt, vsprintf_unbounded(buf, fmt, 1, ap)); }
RL_EXPORT(MSVCR, "swprintf", crt_swprintf);
RL_EXPORT(MSVCR, "_swprintf", crt_swprintf);
static int CDECL crt_vswprintf(WCHAR *buf, const WCHAR *fmt, void *args)
{
    return vsprintf_unbounded(buf, fmt, 1, crt_va_from_ptr(args));
}
RL_EXPORT(MSVCR, "vswprintf", crt_vswprintf);
RL_EXPORT(MSVCR, "_vswprintf", crt_vswprintf);
static int CDECL crt_snwprintf(WCHAR *buf, size_t n, const WCHAR *fmt, ...) { VA_BODY(fmt, crt_vsnprintf_msvc(buf, n, fmt, 1, ap)); }
RL_EXPORT(MSVCR, "_snwprintf", crt_snwprintf);
static int CDECL crt_vsnwprintf(WCHAR *buf, size_t n, const WCHAR *fmt, void *args)
{
    return crt_vsnprintf_msvc(buf, n, fmt, 1, crt_va_from_ptr(args));
}
RL_EXPORT(MSVCR, "_vsnwprintf", crt_vsnwprintf);
static int CDECL crt_swprintf_s(WCHAR *buf, size_t size, const WCHAR *fmt, ...) { VA_BODY(fmt, vsprintf_s_common(buf, size, fmt, 1, ap)); }
RL_EXPORT(MSVCR, "swprintf_s", crt_swprintf_s);
static int CDECL crt_vswprintf_s(WCHAR *buf, size_t size, const WCHAR *fmt, void *args)
{
    return vsprintf_s_common(buf, size, fmt, 1, crt_va_from_ptr(args));
}
RL_EXPORT(MSVCR, "vswprintf_s", crt_vswprintf_s);

/* _swprintf_c: count includes the terminator; truncated output is
 * terminated and reported as -1. */
static int vswprintf_c(WCHAR *buf, size_t size, const WCHAR *fmt, va_list ap)
{
    if (!buf || !size) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    crt_bufsink b;
    crt_bufsink_init(&b, buf, size - 1, 1);
    int n = crt_format(&b.base, fmt, 1, ap);
    if (n < 0 || (size_t)n >= size) {
        buf[size - 1] = 0;
        return -1;
    }
    buf[n] = 0;
    return n;
}
static int CDECL crt_swprintf_c(WCHAR *buf, size_t size, const WCHAR *fmt, ...) { VA_BODY(fmt, vswprintf_c(buf, size, fmt, ap)); }
RL_EXPORT(MSVCR, "_swprintf_c", crt_swprintf_c);
static int CDECL crt_vswprintf_c(WCHAR *buf, size_t size, const WCHAR *fmt, void *args)
{
    return vswprintf_c(buf, size, fmt, crt_va_from_ptr(args));
}
RL_EXPORT(MSVCR, "_vswprintf_c", crt_vswprintf_c);

static int CDECL crt_scwprintf(const WCHAR *fmt, ...) { VA_BODY(fmt, vcount(fmt, 1, ap)); }
RL_EXPORT(MSVCR, "_scwprintf", crt_scwprintf);
static int CDECL crt_vscwprintf(const WCHAR *fmt, void *args) { return vcount(fmt, 1, crt_va_from_ptr(args)); }
RL_EXPORT(MSVCR, "_vscwprintf", crt_vscwprintf);
