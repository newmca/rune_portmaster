/* msvcr90: the scanf engine (string sources) behind sscanf and swscanf.
 * In the wide functions %s/%c/%[ store WCHAR, %S/%C narrow; narrow functions
 * the opposite; %hs/%hc always narrow, %ls/%lc/%ws/%wc always wide. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define MSVCR "msvcr90.dll"

typedef struct {
    const void *p;
    int wide;
    size_t pos;
} source;

enum { SZ_DEFAULT, SZ_H, SZ_L, SZ_64, SZ_W };

/* Input character k positions ahead, or -1 at the terminator. */
static int peek_at(const source *s, size_t k)
{
    for (size_t i = 0; i <= k; i++) {
        unsigned c = s->wide ? ((const WCHAR *)s->p)[s->pos + i] : ((const unsigned char *)s->p)[s->pos + i];
        if (!c)
            return -1;
        if (i == k)
            return (int)c;
    }
    return -1;
}

static int peek(const source *s) { return peek_at(s, 0); }

static unsigned fget(const void *f, int wide, size_t i)
{
    return wide ? ((const WCHAR *)f)[i] : ((const unsigned char *)f)[i];
}

static int is_space(int c)
{
    return c >= 0 && crt_is_wspace((unsigned)c);
}

static void skip_space(source *s)
{
    while (is_space(peek(s)))
        s->pos++;
}

static int digit_val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 99;
}

/* A character of the source's width as the destination's width. */
static unsigned store_conv(unsigned ch, int src_wide, int dst_wide)
{
    if (src_wide == dst_wide)
        return ch;
    if (dst_wide)
        return rl_cp1252_to_wc((unsigned char)ch);
    int c = rl_wc_to_cp1252((WCHAR)ch);
    return c < 0 ? '?' : (unsigned)c;
}

static void store_char(void *dst, size_t i, unsigned ch, int dst_wide)
{
    if (dst_wide)
        ((WCHAR *)dst)[i] = (WCHAR)ch;
    else
        ((char *)dst)[i] = (char)ch;
}

/* Parses the set after '[' in the format starting at *pi; fills a 65536-bit
 * (for wide) membership test lazily by scanning the format on each use. */
typedef struct {
    const void *fmt;
    int wide;
    size_t start, end;   /* characters of the set, excluding '^' and the closing ']' */
    int negate;
} charset;

static void parse_set(const void *fmt, int fw, size_t *pi, charset *cs)
{
    size_t i = *pi;
    cs->fmt = fmt;
    cs->wide = fw;
    cs->negate = 0;
    if (fget(fmt, fw, i) == '^') {
        cs->negate = 1;
        i++;
    }
    cs->start = i;
    if (fget(fmt, fw, i) == ']')   /* a leading ']' is a member */
        i++;
    while (fget(fmt, fw, i) && fget(fmt, fw, i) != ']')
        i++;
    cs->end = i;
    *pi = fget(fmt, fw, i) ? i + 1 : i;
}

static int in_set(const charset *cs, unsigned ch)
{
    int hit = 0;
    for (size_t i = cs->start; i < cs->end; i++) {
        unsigned a = fget(cs->fmt, cs->wide, i);
        if (i + 2 < cs->end && fget(cs->fmt, cs->wide, i + 1) == '-') {
            unsigned b = fget(cs->fmt, cs->wide, i + 2);
            if (a <= b ? (ch >= a && ch <= b) : (ch >= b && ch <= a))
                hit = 1;
            i += 2;
        } else if (a == ch) {
            hit = 1;
        }
    }
    return hit != cs->negate;
}

/* Reads an integer field; returns 0 if there are no digits. */
static int scan_integer(source *s, int conv, size_t width, unsigned long long *out)
{
    size_t used = 0;
    int neg = 0, base = conv == 'o' ? 8 : (conv == 'x' || conv == 'X' || conv == 'p') ? 16 : conv == 'i' ? 0 : 10;
    unsigned long long v = 0;
    int c = peek(s);

    if ((c == '-' || c == '+') && used < width) {
        neg = c == '-';
        s->pos++;
        used++;
    }
    c = peek(s);
    if ((base == 0 || base == 16) && c == '0' && (width == (size_t)-1 || width - used >= 3) && (peek_at(s, 1) | 0x20) == 'x' &&
        digit_val(peek_at(s, 2)) < 16) {
        s->pos += 2;
        used += 2;
        base = 16;
    } else if (base == 0) {
        base = c == '0' ? 8 : 10;
    }
    int any = 0;
    while (used < width) {
        int d = digit_val(peek(s));
        if (d >= base)
            break;
        v = v * (unsigned)base + (unsigned)d;
        any = 1;
        s->pos++;
        used++;
    }
    *out = neg ? 0 - v : v;
    return any;
}

static int scan_float(source *s, size_t width, double *out)
{
    char buf[512];
    size_t n = 0;
    if (width > sizeof buf - 1)
        width = sizeof buf - 1;
    int c;
    while (n < width && (c = peek_at(s, n)) >= 0 && c < 128 &&
           ((c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' || c == 'e' || c == 'E'))
        buf[n++] = (char)c;
    buf[n] = 0;
    const void *end;
    double v = crt_parse_double(buf, 0, &end);
    size_t used = (size_t)((const char *)end - buf);
    if (!used)
        return 0;
    s->pos += used;
    *out = v;
    return 1;
}

int crt_sscanf_engine(const void *src, int src_wide, const void *fmt, int fw, va_list ap)
{
    source s = { src, src_wide, 0 };
    int assigned = 0;
    size_t i = 0;
    unsigned c;

    while ((c = fget(fmt, fw, i)) != 0) {
        if (crt_is_wspace(c)) {
            skip_space(&s);
            i++;
            continue;
        }
        if (c != '%') {
            int in = peek(&s);
            if (in < 0)
                return assigned ? assigned : -1;
            if ((unsigned)in != c)
                return assigned;
            s.pos++;
            i++;
            continue;
        }
        i++;
        int suppress = 0, size = SZ_DEFAULT;
        size_t width = (size_t)-1;
        c = fget(fmt, fw, i);
        if (c == '*') {
            suppress = 1;
            c = fget(fmt, fw, ++i);
        }
        if (c >= '0' && c <= '9') {
            width = 0;
            while (c >= '0' && c <= '9') {
                width = width * 10 + (c - '0');
                c = fget(fmt, fw, ++i);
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
                    i += 2;
                }
            } else break;
        }
        if (!c)
            break;
        i++;

        if (c == '%') {
            skip_space(&s);
            int in = peek(&s);
            if (in < 0)
                return assigned ? assigned : -1;
            if (in != '%')
                return assigned;
            s.pos++;
            continue;
        }
        if (c == 'n') {
            if (!suppress)
                *va_arg(ap, int *) = (int)s.pos;
            continue;
        }

        charset cs = { 0 };
        if (c == '[')
            parse_set(fmt, fw, &i, &cs);
        if (c != 'c' && c != '[' && c != 'C')
            skip_space(&s);
        if (peek(&s) < 0)
            return assigned ? assigned : -1;

        switch (c) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': case 'p': {
            unsigned long long v;
            if (!scan_integer(&s, c, width, &v))
                return assigned;
            if (!suppress) {
                void *dst = va_arg(ap, void *);
                if (size == SZ_64)
                    *(uint64_t *)dst = v;
                else if (size == SZ_H)
                    *(uint16_t *)dst = (uint16_t)v;
                else
                    *(uint32_t *)dst = (uint32_t)v;
                assigned++;
            }
            break;
        }
        case 'e': case 'E': case 'f': case 'g': case 'G': {
            double v;
            if (!scan_float(&s, width, &v))
                return assigned;
            if (!suppress) {
                void *dst = va_arg(ap, void *);
                if (size == SZ_L || size == SZ_64)
                    *(double *)dst = v;
                else
                    *(float *)dst = (float)v;
                assigned++;
            }
            break;
        }
        case 's': case 'S': case 'c': case 'C': case '[': {
            int dst_wide = (c == 's' || c == 'c' || c == '[') ? fw : !fw;
            if (size == SZ_H) dst_wide = 0;
            else if (size == SZ_L || size == SZ_W) dst_wide = 1;
            int is_char = (c == 'c' || c == 'C');
            void *dst = suppress ? NULL : va_arg(ap, void *);
            size_t n = 0, limit = is_char && width == (size_t)-1 ? 1 : width;
            int in;
            while (n < limit && (in = peek(&s)) >= 0) {
                if (!is_char) {
                    if (c == '[' ? !in_set(&cs, (unsigned)in) : is_space(in))
                        break;
                }
                if (dst)
                    store_char(dst, n, store_conv((unsigned)in, src_wide, dst_wide), dst_wide);
                s.pos++;
                n++;
            }
            if (is_char ? n < limit : n == 0)
                return assigned;
            if (!is_char && dst)
                store_char(dst, n, 0, dst_wide);
            if (dst)
                assigned++;
            break;
        }
        default:
            return assigned;
        }
    }
    return assigned;
}

static int CDECL crt_sscanf(const char *str, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = crt_sscanf_engine(str, 0, fmt, 0, ap);
    va_end(ap);
    return r;
}
RL_EXPORT(MSVCR, "sscanf", crt_sscanf);

static int CDECL crt_swscanf(const WCHAR *str, const WCHAR *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = crt_sscanf_engine(str, 1, fmt, 1, ap);
    va_end(ap);
    return r;
}
RL_EXPORT(MSVCR, "swscanf", crt_swscanf);
