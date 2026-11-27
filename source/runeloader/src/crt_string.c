/* msvcr90: string, character-class and number conversion functions.
 * Wide strings are UTF-16 (16-bit WCHAR): never glibc's wcs* functions. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MSVCR "msvcr90.dll"

/* ---- Memory and narrow strings (host libc, realigned entry points) ---- */

static void *CDECL crt_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
RL_EXPORT(MSVCR, "memcpy", crt_memcpy);

static void *CDECL crt_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
RL_EXPORT(MSVCR, "memmove", crt_memmove);

static void *CDECL crt_memset(void *d, int c, size_t n) { return memset(d, c, n); }
RL_EXPORT(MSVCR, "memset", crt_memset);

static void *CDECL crt_memchr(const void *s, int c, size_t n) { return memchr(s, c, n); }
RL_EXPORT(MSVCR, "memchr", crt_memchr);

static int CDECL crt_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
RL_EXPORT(MSVCR, "memcmp", crt_memcmp);

/* The _s variants report errors by return value (after the invalid
 * parameter handler, which this runtime treats as non-fatal). */
static int CDECL crt_memmove_s(void *d, size_t dsize, const void *s, size_t n)
{
    if (!n)
        return 0;
    if (!d || !s) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    if (dsize < n) {
        crt_errno = CRT_ERANGE;
        return CRT_ERANGE;
    }
    memmove(d, s, n);
    return 0;
}
RL_EXPORT(MSVCR, "memmove_s", crt_memmove_s);

static int CDECL crt_memcpy_s(void *d, size_t dsize, const void *s, size_t n)
{
    if (!n)
        return 0;
    if (!d) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    if (!s || dsize < n) {
        memset(d, 0, dsize);
        crt_errno = s ? CRT_ERANGE : CRT_EINVAL;
        return crt_errno;
    }
    memcpy(d, s, n);
    return 0;
}
RL_EXPORT(MSVCR, "memcpy_s", crt_memcpy_s);

static size_t CDECL crt_strlen(const char *s) { return strlen(s); }
RL_EXPORT(MSVCR, "strlen", crt_strlen);

static char *CDECL crt_strcpy(char *d, const char *s) { return strcpy(d, s); }
RL_EXPORT(MSVCR, "strcpy", crt_strcpy);

static char *CDECL crt_strcat(char *d, const char *s) { return strcat(d, s); }
RL_EXPORT(MSVCR, "strcat", crt_strcat);

static int CDECL crt_strcmp(const char *a, const char *b) { return strcmp(a, b); }
RL_EXPORT(MSVCR, "strcmp", crt_strcmp);

static int CDECL crt_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
RL_EXPORT(MSVCR, "strncmp", crt_strncmp);

static char *CDECL crt_strncpy(char *d, const char *s, size_t n) { return strncpy(d, s, n); }
RL_EXPORT(MSVCR, "strncpy", crt_strncpy);

static char *CDECL crt_strchr(const char *s, int c) { return strchr(s, c); }
RL_EXPORT(MSVCR, "strchr", crt_strchr);

static char *CDECL crt_strrchr(const char *s, int c) { return strrchr(s, c); }
RL_EXPORT(MSVCR, "strrchr", crt_strrchr);

static char *CDECL crt_strstr(const char *a, const char *b) { return strstr(a, b); }
RL_EXPORT(MSVCR, "strstr", crt_strstr);

static size_t CDECL crt_strspn(const char *a, const char *b) { return strspn(a, b); }
RL_EXPORT(MSVCR, "strspn", crt_strspn);

static size_t CDECL crt_strcspn(const char *a, const char *b) { return strcspn(a, b); }
RL_EXPORT(MSVCR, "strcspn", crt_strcspn);

static char *CDECL crt_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d)
        memcpy(d, s, n);
    return d;
}
RL_EXPORT(MSVCR, "_strdup", crt_strdup);

static int CDECL crt_stricmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z')
            ca += 32;
        if (cb >= 'A' && cb <= 'Z')
            cb += 32;
        if (ca != cb || !ca)
            return ca - cb;
    }
}
RL_EXPORT(MSVCR, "_stricmp", crt_stricmp);
RL_EXPORT(MSVCR, "stricmp", crt_stricmp);

static int CDECL crt_strnicmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z')
            ca += 32;
        if (cb >= 'A' && cb <= 'Z')
            cb += 32;
        if (ca != cb || !ca)
            return ca - cb;
    }
    return 0;
}
RL_EXPORT(MSVCR, "_strnicmp", crt_strnicmp);

static char *CDECL crt_strlwr(char *s)
{
    for (char *p = s; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 32;
    return s;
}
RL_EXPORT(MSVCR, "_strlwr", crt_strlwr);

static char *CDECL crt_strupr(char *s)
{
    for (char *p = s; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p -= 32;
    return s;
}
RL_EXPORT(MSVCR, "_strupr", crt_strupr);

static int CDECL crt_strcpy_s(char *d, size_t dsize, const char *s)
{
    if (!d || !dsize) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    if (!s) {
        d[0] = 0;
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    size_t n = strlen(s);
    if (n >= dsize) {
        d[0] = 0;
        crt_errno = CRT_ERANGE;
        return CRT_ERANGE;
    }
    memcpy(d, s, n + 1);
    return 0;
}
RL_EXPORT(MSVCR, "strcpy_s", crt_strcpy_s);

static int CDECL crt_strcat_s(char *d, size_t dsize, const char *s)
{
    if (!d || !dsize || !s) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    size_t dl = strnlen(d, dsize);
    if (dl == dsize) {
        d[0] = 0;
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    size_t n = strlen(s);
    if (dl + n >= dsize) {
        d[0] = 0;
        crt_errno = CRT_ERANGE;
        return CRT_ERANGE;
    }
    memcpy(d + dl, s, n + 1);
    return 0;
}
RL_EXPORT(MSVCR, "strcat_s", crt_strcat_s);

/* ---- Character classes: the "C" locale, as setlocale reports ---- */

#define CLASS_FN(name, expr)                                          \
    static int CDECL crt_##name(int c) { return (expr) ? 1 : 0; }     \
    RL_EXPORT(MSVCR, #name, crt_##name)

CLASS_FN(isalpha, (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
CLASS_FN(isdigit, c >= '0' && c <= '9');
CLASS_FN(isalnum, (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'));
CLASS_FN(isspace, c == ' ' || (c >= 9 && c <= 13));
CLASS_FN(isupper, c >= 'A' && c <= 'Z');
CLASS_FN(islower, c >= 'a' && c <= 'z');
CLASS_FN(ispunct, c > 32 && c < 127 && !isalnum(c));
CLASS_FN(isprint, c >= 32 && c < 127);
CLASS_FN(isgraph, c > 32 && c < 127);
CLASS_FN(iscntrl, (c >= 0 && c < 32) || c == 127);
CLASS_FN(isxdigit, (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
CLASS_FN(__isascii, (unsigned)c < 128);
CLASS_FN(isleadbyte, 0);
CLASS_FN(_ismbblead, 0);
CLASS_FN(_ismbbtrail, 0);

static int CDECL crt_tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
RL_EXPORT(MSVCR, "tolower", crt_tolower);
RL_EXPORT(MSVCR, "_tolower", crt_tolower);

static int CDECL crt_toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
RL_EXPORT(MSVCR, "toupper", crt_toupper);
RL_EXPORT(MSVCR, "_toupper", crt_toupper);

/* ---- Wide strings ---- */

static size_t CDECL crt_wcslen(const WCHAR *s) { return rl_wcslen(s); }
RL_EXPORT(MSVCR, "wcslen", crt_wcslen);

static WCHAR *CDECL crt_wcscpy(WCHAR *d, const WCHAR *s) { return rl_wcscpy(d, s); }
RL_EXPORT(MSVCR, "wcscpy", crt_wcscpy);

static WCHAR *CDECL crt_wcscat(WCHAR *d, const WCHAR *s)
{
    rl_wcscpy(d + rl_wcslen(d), s);
    return d;
}
RL_EXPORT(MSVCR, "wcscat", crt_wcscat);

static int CDECL crt_wcscmp(const WCHAR *a, const WCHAR *b) { return rl_wcscmp(a, b); }
RL_EXPORT(MSVCR, "wcscmp", crt_wcscmp);

static int CDECL crt_wcsncmp(const WCHAR *a, const WCHAR *b, size_t n)
{
    for (; n; n--, a++, b++)
        if (*a != *b || !*a)
            return (int)*a - (int)*b;
    return 0;
}
RL_EXPORT(MSVCR, "wcsncmp", crt_wcsncmp);

static int CDECL crt_wcsicmp(const WCHAR *a, const WCHAR *b) { return rl_wcsicmp(a, b); }
RL_EXPORT(MSVCR, "_wcsicmp", crt_wcsicmp);

static int CDECL crt_wcsnicmp(const WCHAR *a, const WCHAR *b, size_t n)
{
    for (; n; n--, a++, b++) {
        WCHAR ca = rl_towlower(*a), cb = rl_towlower(*b);
        if (ca != cb || !ca)
            return (int)ca - (int)cb;
    }
    return 0;
}
RL_EXPORT(MSVCR, "_wcsnicmp", crt_wcsnicmp);

/* Unlike rl_wcsncpy_z, wcsncpy does not terminate on truncation but pads
 * the rest of the buffer with zeros. */
static WCHAR *CDECL crt_wcsncpy(WCHAR *d, const WCHAR *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i]; i++)
        d[i] = s[i];
    for (; i < n; i++)
        d[i] = 0;
    return d;
}
RL_EXPORT(MSVCR, "wcsncpy", crt_wcsncpy);

static WCHAR *CDECL crt_wcsncat(WCHAR *d, const WCHAR *s, size_t n)
{
    WCHAR *p = d + rl_wcslen(d);
    for (; n && *s; n--)
        *p++ = *s++;
    *p = 0;
    return d;
}
RL_EXPORT(MSVCR, "wcsncat", crt_wcsncat);

static WCHAR *CDECL crt_wcschr(const WCHAR *s, WCHAR c)
{
    for (;; s++) {
        if (*s == c)
            return (WCHAR *)s;
        if (!*s)
            return NULL;
    }
}
RL_EXPORT(MSVCR, "wcschr", crt_wcschr);

static WCHAR *CDECL crt_wcsrchr(const WCHAR *s, WCHAR c)
{
    const WCHAR *last = NULL;
    for (;; s++) {
        if (*s == c)
            last = s;
        if (!*s)
            return (WCHAR *)last;
    }
}
RL_EXPORT(MSVCR, "wcsrchr", crt_wcsrchr);

static WCHAR *CDECL crt_wcsstr(const WCHAR *s, const WCHAR *find)
{
    if (!*find)
        return (WCHAR *)s;
    size_t fl = rl_wcslen(find);
    for (; *s; s++)
        if (*s == *find && !crt_wcsncmp(s, find, fl))
            return (WCHAR *)s;
    return NULL;
}
RL_EXPORT(MSVCR, "wcsstr", crt_wcsstr);

static WCHAR *CDECL crt_wcsdup(const WCHAR *s) { return rl_wcsdup(s); }
RL_EXPORT(MSVCR, "_wcsdup", crt_wcsdup);

static WCHAR *CDECL crt_wcsupr(WCHAR *s)
{
    for (WCHAR *p = s; *p; p++)
        *p = rl_towupper(*p);
    return s;
}
RL_EXPORT(MSVCR, "_wcsupr", crt_wcsupr);

static WCHAR *CDECL crt_wcslwr(WCHAR *s)
{
    for (WCHAR *p = s; *p; p++)
        *p = rl_towlower(*p);
    return s;
}
RL_EXPORT(MSVCR, "_wcslwr", crt_wcslwr);

static int CDECL crt_wcscpy_s(WCHAR *d, size_t dsize, const WCHAR *s)
{
    if (!d || !dsize) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    if (!s) {
        d[0] = 0;
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    size_t n = rl_wcslen(s);
    if (n >= dsize) {
        d[0] = 0;
        crt_errno = CRT_ERANGE;
        return CRT_ERANGE;
    }
    memcpy(d, s, (n + 1) * sizeof(WCHAR));
    return 0;
}
RL_EXPORT(MSVCR, "wcscpy_s", crt_wcscpy_s);

static unsigned CDECL crt_towlower(unsigned c) { return c > 0xffff ? c : rl_towlower((WCHAR)c); }
RL_EXPORT(MSVCR, "towlower", crt_towlower);

static unsigned CDECL crt_towupper(unsigned c) { return c > 0xffff ? c : rl_towupper((WCHAR)c); }
RL_EXPORT(MSVCR, "towupper", crt_towupper);

int crt_is_wspace(unsigned c)
{
    return c == ' ' || (c >= 9 && c <= 13) || c == 0x85 || c == 0xa0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x3000;
}

static int wc_is_alpha(unsigned c)
{
    if (c < 0x80)
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return c <= 0xffff && rl_towupper((WCHAR)c) != rl_towlower((WCHAR)c);
}

static int CDECL crt_iswalpha(unsigned c) { return wc_is_alpha(c); }
RL_EXPORT(MSVCR, "iswalpha", crt_iswalpha);

static int CDECL crt_iswdigit(unsigned c) { return c >= '0' && c <= '9'; }
RL_EXPORT(MSVCR, "iswdigit", crt_iswdigit);

static int CDECL crt_iswalnum(unsigned c) { return wc_is_alpha(c) || (c >= '0' && c <= '9'); }
RL_EXPORT(MSVCR, "iswalnum", crt_iswalnum);

static int CDECL crt_iswspace(unsigned c) { return crt_is_wspace(c); }
RL_EXPORT(MSVCR, "iswspace", crt_iswspace);

static int CDECL crt_iswupper(unsigned c) { return c <= 0xffff && rl_towlower((WCHAR)c) != c; }
RL_EXPORT(MSVCR, "iswupper", crt_iswupper);

static int CDECL crt_iswlower(unsigned c) { return c <= 0xffff && rl_towupper((WCHAR)c) != c; }
RL_EXPORT(MSVCR, "iswlower", crt_iswlower);

static int CDECL crt_iswpunct(unsigned c)
{
    return c > 32 && c < 127 && !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'));
}
RL_EXPORT(MSVCR, "iswpunct", crt_iswpunct);

static int CDECL crt_iswxdigit(unsigned c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
RL_EXPORT(MSVCR, "iswxdigit", crt_iswxdigit);

/* ---- Number parsing ---- */

static inline unsigned rd(const void *s, int wide, size_t i)
{
    return wide ? ((const WCHAR *)s)[i] : ((const unsigned char *)s)[i];
}

static int digit_value(unsigned c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    return 99;
}

static int is_space_any(unsigned c, int wide)
{
    return wide ? crt_is_wspace(c) : (c == ' ' || (c >= 9 && c <= 13));
}

unsigned long long crt_parse_integer(const void *s, int wide, const void **end, int base,
                                     int is_signed, int bits, int *overflow)
{
    size_t step = wide ? 2 : 1;
    size_t i = 0;
    int neg = 0, any = 0, over = 0;
    unsigned long long v = 0;

    *overflow = 0;
    while (is_space_any(rd(s, wide, i), wide))
        i++;
    unsigned c = rd(s, wide, i);
    if (c == '-' || c == '+') {
        neg = c == '-';
        i++;
    }
    if ((base == 0 || base == 16) && rd(s, wide, i) == '0' &&
        (rd(s, wide, i + 1) | 0x20) == 'x' && digit_value(rd(s, wide, i + 2)) < 16) {
        i += 2;
        base = 16;
    } else if (base == 0) {
        base = rd(s, wide, i) == '0' ? 8 : 10;
    }
    if (base < 2 || base > 36) {
        *end = s;
        crt_errno = CRT_EINVAL;
        return 0;
    }
    for (;; i++) {
        int d = digit_value(rd(s, wide, i));
        if (d >= base)
            break;
        any = 1;
        if (v > (ULLONG_MAX - (unsigned)d) / (unsigned)base)
            over = 1;
        else
            v = v * (unsigned)base + (unsigned)d;
    }
    *end = any ? (const char *)s + i * step : s;
    if (!any)
        return 0;

    unsigned long long mask = bits == 64 ? ULLONG_MAX : ((1ULL << bits) - 1);
    if (is_signed) {
        unsigned long long limit = 1ULL << (bits - 1);   /* |INT_MIN| */
        if (over || (!neg && v >= limit) || (neg && v > limit)) {
            *overflow = 1;
            return neg ? limit : limit - 1;   /* caller negates via two's complement below */
        }
        return neg ? (0 - v) & mask : v;
    }
    if (over || v > mask) {
        *overflow = 1;
        return mask;
    }
    return neg ? (0 - v) & mask : v;
}

double crt_parse_double(const void *s, int wide, const void **end)
{
    size_t step = wide ? 2 : 1;
    size_t i = 0, n = 0;
    while (is_space_any(rd(s, wide, i), wide))
        i++;
    size_t start = i;
    unsigned c = rd(s, wide, i);
    if (c == '-' || c == '+')
        i++;
    size_t digits = 0;
    while (rd(s, wide, i) >= '0' && rd(s, wide, i) <= '9')
        i++, digits++;
    if (rd(s, wide, i) == '.') {
        i++;
        while (rd(s, wide, i) >= '0' && rd(s, wide, i) <= '9')
            i++, digits++;
    }
    if (!digits) {
        *end = s;
        return 0;
    }
    if ((rd(s, wide, i) | 0x20) == 'e') {
        size_t j = i + 1;
        c = rd(s, wide, j);
        if (c == '-' || c == '+')
            j++;
        if (rd(s, wide, j) >= '0' && rd(s, wide, j) <= '9') {
            while (rd(s, wide, j) >= '0' && rd(s, wide, j) <= '9')
                j++;
            i = j;
        }
    }
    *end = (const char *)s + i * step;

    n = i - start;
    char stack[128];
    char *buf = n < sizeof stack ? stack : malloc(n + 1);
    if (!buf)
        return 0;
    for (size_t k = 0; k < n; k++)
        buf[k] = (char)rd(s, wide, start + k);
    buf[n] = 0;
    int saved = errno;
    errno = 0;
    double r = strtod(buf, NULL);
    if (errno == ERANGE)
        crt_errno = CRT_ERANGE;
    errno = saved;
    if (buf != stack)
        free(buf);
    return r;
}

#define LONG_FN(name, wide, is_signed, bits, rettype)                                          \
    static rettype CDECL crt_##name(const void *s, void **end, int base)                       \
    {                                                                                          \
        const void *e;                                                                         \
        int over;                                                                              \
        unsigned long long v = crt_parse_integer(s, wide, &e, base, is_signed, bits, &over);   \
        if (end)                                                                               \
            *end = (void *)e;                                                                  \
        if (over)                                                                              \
            crt_errno = CRT_ERANGE;                                                            \
        return (rettype)v;                                                                     \
    }                                                                                          \
    RL_EXPORT(MSVCR, #name, crt_##name)

LONG_FN(strtol, 0, 1, 32, long);
LONG_FN(strtoul, 0, 0, 32, unsigned long);
LONG_FN(wcstol, 1, 1, 32, long);
LONG_FN(wcstoul, 1, 0, 32, unsigned long);
LONG_FN(_strtoi64, 0, 1, 64, int64_t);
LONG_FN(_strtoui64, 0, 0, 64, uint64_t);
LONG_FN(_wcstoi64, 1, 1, 64, int64_t);
LONG_FN(_wcstoui64, 1, 0, 64, uint64_t);

#define ATOI_FN(name, wide, bits, rettype)                                                     \
    static rettype CDECL crt_##name(const void *s)                                             \
    {                                                                                          \
        const void *e;                                                                         \
        int over;                                                                              \
        unsigned long long v = crt_parse_integer(s, wide, &e, 10, 1, bits, &over);             \
        if (over)                                                                              \
            crt_errno = CRT_ERANGE;                                                            \
        return (rettype)v;                                                                     \
    }                                                                                          \
    RL_EXPORT(MSVCR, #name, crt_##name)

ATOI_FN(atoi, 0, 32, int);
ATOI_FN(atol, 0, 32, long);
ATOI_FN(_wtoi, 1, 32, int);
ATOI_FN(_wtol, 1, 32, long);
ATOI_FN(_atoi64, 0, 64, int64_t);
ATOI_FN(_wtoi64, 1, 64, int64_t);

static double CDECL crt_strtod(const char *s, char **end)
{
    const void *e;
    double v = crt_parse_double(s, 0, &e);
    if (end)
        *end = (char *)e;
    return v;
}
RL_EXPORT(MSVCR, "strtod", crt_strtod);

static double CDECL crt_wcstod(const WCHAR *s, WCHAR **end)
{
    const void *e;
    double v = crt_parse_double(s, 1, &e);
    if (end)
        *end = (WCHAR *)e;
    return v;
}
RL_EXPORT(MSVCR, "wcstod", crt_wcstod);

static double CDECL crt_atof(const char *s)
{
    const void *e;
    return crt_parse_double(s, 0, &e);
}
RL_EXPORT(MSVCR, "atof", crt_atof);

static double CDECL crt_wtof(const WCHAR *s)
{
    const void *e;
    return crt_parse_double(s, 1, &e);
}
RL_EXPORT(MSVCR, "_wtof", crt_wtof);

/* ---- Integer to string ---- */

/* Digits of v in radix, lower case, into buf (at least 65 chars); returns
 * the length including a leading '-' when neg. */
static size_t radix_digits(char *buf, unsigned long long v, int neg, int radix)
{
    char tmp[72];
    size_t n = 0;
    do {
        unsigned d = (unsigned)(v % (unsigned)radix);
        tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= (unsigned)radix;
    } while (v);
    size_t len = 0;
    if (neg)
        buf[len++] = '-';
    while (n)
        buf[len++] = tmp[--n];
    buf[len] = 0;
    return len;
}

/* radix 10 prints signed values with a sign, other radixes treat the value
 * as unsigned (of the argument's width). */
static char *itoa_common(unsigned long long uv, int is_signed, int bits, char *out, int radix)
{
    if (radix < 2 || radix > 36) {
        out[0] = 0;
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    int neg = 0;
    if (is_signed && radix == 10) {
        long long sv = bits == 64 ? (long long)uv : (long long)(int32_t)uv;
        if (sv < 0) {
            neg = 1;
            uv = (unsigned long long)-sv;
        } else {
            uv = (unsigned long long)sv;
        }
    } else if (bits == 32) {
        uv &= 0xffffffffu;
    }
    radix_digits(out, uv, neg, radix);
    return out;
}

static WCHAR *itow_common(unsigned long long uv, int is_signed, int bits, WCHAR *out, int radix)
{
    char tmp[72];
    if (!itoa_common(uv, is_signed, bits, tmp, radix)) {
        out[0] = 0;
        return NULL;
    }
    size_t i = 0;
    for (; tmp[i]; i++)
        out[i] = (unsigned char)tmp[i];
    out[i] = 0;
    return out;
}

static char *CDECL crt_itoa(int v, char *buf, int radix) { return itoa_common((unsigned)v, 1, 32, buf, radix); }
RL_EXPORT(MSVCR, "_itoa", crt_itoa);
static char *CDECL crt_ltoa(long v, char *buf, int radix) { return itoa_common((unsigned long)v, 1, 32, buf, radix); }
RL_EXPORT(MSVCR, "_ltoa", crt_ltoa);
static char *CDECL crt_ultoa(unsigned long v, char *buf, int radix) { return itoa_common(v, 0, 32, buf, radix); }
RL_EXPORT(MSVCR, "_ultoa", crt_ultoa);
static char *CDECL crt_i64toa(int64_t v, char *buf, int radix) { return itoa_common((uint64_t)v, 1, 64, buf, radix); }
RL_EXPORT(MSVCR, "_i64toa", crt_i64toa);
static char *CDECL crt_ui64toa(uint64_t v, char *buf, int radix) { return itoa_common(v, 0, 64, buf, radix); }
RL_EXPORT(MSVCR, "_ui64toa", crt_ui64toa);

static WCHAR *CDECL crt_itow(int v, WCHAR *buf, int radix) { return itow_common((unsigned)v, 1, 32, buf, radix); }
RL_EXPORT(MSVCR, "_itow", crt_itow);
static WCHAR *CDECL crt_ltow(long v, WCHAR *buf, int radix) { return itow_common((unsigned long)v, 1, 32, buf, radix); }
RL_EXPORT(MSVCR, "_ltow", crt_ltow);
static WCHAR *CDECL crt_ultow(unsigned long v, WCHAR *buf, int radix) { return itow_common(v, 0, 32, buf, radix); }
RL_EXPORT(MSVCR, "_ultow", crt_ultow);
static WCHAR *CDECL crt_i64tow(int64_t v, WCHAR *buf, int radix) { return itow_common((uint64_t)v, 1, 64, buf, radix); }
RL_EXPORT(MSVCR, "_i64tow", crt_i64tow);
static WCHAR *CDECL crt_ui64tow(uint64_t v, WCHAR *buf, int radix) { return itow_common(v, 0, 64, buf, radix); }
RL_EXPORT(MSVCR, "_ui64tow", crt_ui64tow);

static int CDECL crt_abs(int v) { return v < 0 ? -v : v; }
RL_EXPORT(MSVCR, "abs", crt_abs);
static long CDECL crt_labs(long v) { return v < 0 ? -v : v; }
RL_EXPORT(MSVCR, "labs", crt_labs);
static int64_t CDECL crt_abs64(int64_t v) { return v < 0 ? -v : v; }
RL_EXPORT(MSVCR, "_abs64", crt_abs64);
