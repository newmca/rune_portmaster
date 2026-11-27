/* Unit tests for the msvcr90/msvcp90 package (src/crt_*.c, src/msvcp90.c).
 * Everything is called through the export registry with the calling
 * convention the game's modules use. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* main.c is not part of the unit test build. */
LPSTR rl_cmdline_a;
LPWSTR rl_cmdline_w;
int rl_argc;
char **rl_argv_host;

static int failures, checks;

#define CHECK(cond)                                                                   \
    do {                                                                              \
        checks++;                                                                     \
        if (!(cond)) {                                                                \
            failures++;                                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
        }                                                                             \
    } while (0)

#define CHECK_STR(got, want)                                                          \
    do {                                                                              \
        checks++;                                                                     \
        if (strcmp((got), (want))) {                                                  \
            failures++;                                                               \
            printf("FAIL %s:%d: got \"%s\" want \"%s\"\n", __FILE__, __LINE__, (got), (want)); \
        }                                                                             \
    } while (0)

#define W(s) ((const WCHAR *)u##s)

static void *R(const char *name)
{
    const struct rl_export *e = rl_builtin_lookup("msvcr90.dll", name, 0);
    if (!e) {
        printf("FAIL missing msvcr90 export %s\n", name);
        failures++;
        exit(1);
    }
    return e->addr;
}

static void *P(const char *name)
{
    const struct rl_export *e = rl_builtin_lookup("msvcp90.dll", name, 0);
    if (!e) {
        printf("FAIL missing msvcp90 export %s\n", name);
        failures++;
        exit(1);
    }
    return e->addr;
}

/* UTF-16 to a printable ASCII/UTF-8 string. */
static char *narrow(const WCHAR *w)
{
    static char bufs[4][512];
    static int n;
    char *b = bufs[n++ & 3];
    rl_w2utf8(w, b, 512);
    return b;
}

typedef int (CDECL *sprintf_fn)(char *, const char *, ...);
typedef int (CDECL *swprintf_fn)(WCHAR *, const WCHAR *, ...);
typedef int (CDECL *snprintf_fn)(char *, size_t, const char *, ...);
typedef int (CDECL *snwprintf_fn)(WCHAR *, size_t, const WCHAR *, ...);
typedef int (CDECL *vsnwprintf_fn)(WCHAR *, size_t, const WCHAR *, void *);
typedef int (CDECL *swscanf_fn)(const WCHAR *, const WCHAR *, ...);
typedef int (CDECL *sscanf_fn)(const char *, const char *, ...);

static int *errno_ptr(void) { return ((int *(CDECL *)(void))R("_errno"))(); }

/* ---- printf ---- */

static vsnwprintf_fn vsnw_under_test;

static int call_vsnw(WCHAR *buf, size_t n, const WCHAR *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rr = vsnw_under_test(buf, n, fmt, *(void **)&ap);
    va_end(ap);
    return rr;
}

static void test_printf(void)
{
    sprintf_fn sp = R("sprintf");
    swprintf_fn swp = R("swprintf");
    char b[2048];
    WCHAR w[2048];

    /* integers */
    sp(b, "%d|%5d|%-5d|%05d|%+d|% d|%i", 42, 42, 42, 42, 42, 42, -7);
    CHECK_STR(b, "42|   42|42   |00042|+42| 42|-7");
    sp(b, "%u|%x|%X|%#x|%#X|%o|%#o|%#x", -1, 255, 255, 255, 255, 8, 8, 0);
    CHECK_STR(b, "4294967295|ff|FF|0xff|0XFF|10|010|0");
    sp(b, "%I64d|%I64x|%lld|%I64u|%llX", 0x123456789LL, 0x123456789LL, -5LL, 0xffffffffffffffffULL, 0xabcdef0123ULL);
    CHECK_STR(b, "4886718345|123456789|-5|18446744073709551615|ABCDEF0123");
    sp(b, "%hd|%hu|%ld|%Id|%I32d", 65537, 65537, -3L, -4, 12345);
    CHECK_STR(b, "1|1|-3|-4|12345");
    sp(b, "%.5d|%.0d|%5.3d|%-6.3d|%+.3d|%08.3d", 42, 0, 42, 42, 7, 5);
    CHECK_STR(b, "00042||  042|042   |+007|     005");
    sp(b, "%*d|%-*d|%.*d|%*.*d", 6, 12, 6, 12, 4, 12, 7, 3, 9);
    CHECK_STR(b, "    12|12    |0012|    009");
    sp(b, "%5d%%|%c|%5c|%-5c|", 50, 'x', 'y', 'z');
    CHECK_STR(b, "   50%|x|    y|z    |");
    int n = 0;
    sp(b, "abc%ndef", &n);
    CHECK(n == 3);
    CHECK_STR(b, "abcdef");
    sp(b, "%p|%p", (void *)0x12ff7c, (void *)0);
    CHECK_STR(b, "0012FF7C|00000000");
    sp(b, "%12p|", (void *)0xabc);
    CHECK_STR(b, "    00000ABC|");

    /* strings */
    sp(b, "%s|%10s|%-10s|%.2s|%s", "abc", "abc", "abc", "abc", (char *)NULL);
    CHECK_STR(b, "abc|       abc|abc       |ab|(null)");
    sp(b, "%05s|%ls|%S|%ws", "ab", W("wide"), W("WIDE"), W("w2"));
    CHECK_STR(b, "000ab|wide|WIDE|w2");
    sp(b, "%hs|%C|%lc|%wc", "narrow", 0x263a, 0x41, 0x42);   /* U+263A has no ANSI form */
    CHECK_STR(b, "narrow|?|A|B");

    /* wide: %s/%c are wide, %S/%C narrow */
    swp(w, W("%s|%S|%c|%C|%hs|%ls"), W("wide"), "narrow", 0x41, 'B', "hs", W("ls"));
    CHECK_STR(narrow(w), "wide|narrow|A|B|hs|ls");
    swp(w, W("%s|%S"), (WCHAR *)NULL, (char *)NULL);
    CHECK_STR(narrow(w), "(null)|(null)");
    swp(w, W("%5s|%-5s|%.1s|%05d|%x"), W("ab"), W("ab"), W("ab"), 42, 0xbeef);
    CHECK_STR(narrow(w), "   ab|ab   |a|00042|beef");
    swp(w, W("%S"), "\xe9\x80");   /* cp1252: e-acute, euro */
    CHECK(w[0] == 0xe9 && w[1] == 0x20ac && w[2] == 0);
    swp(w, W("%c"), 0x20ac);
    CHECK(w[0] == 0x20ac);

    /* floating point */
    sp(b, "%5.2f|%f|%.0f|%.1f|%10.3f|%-10.3f|%010.3f|%+.1f|% .1f", 3.14159, 1.5, 0.5, 0.05, 2.0, 2.0, -3.14159, 2.0, 2.0);
    CHECK_STR(b, " 3.14|1.500000|1|0.1|     2.000|2.000     |-00003.142|+2.0| 2.0");
    sp(b, "%.0f|%.0f|%.0f|%.2f", 2.5, 3.5, 1e15, 0.005);
    CHECK_STR(b, "3|4|1000000000000000|0.01");   /* half away from zero, not banker's */
    sp(b, "%e|%E|%.2e|%.0e|%e", 1.0, 12345.6789, 0.000123456, 5.0, 0.0);
    CHECK_STR(b, "1.000000e+000|1.234568E+004|1.23e-004|5e+000|0.000000e+000");
    sp(b, "%g|%g|%g|%g|%g|%g|%G", 1e10, 100000.0, 1e6, 0.0001, 0.00001, 123456789.0, 1e-10);
    CHECK_STR(b, "1e+010|100000|1e+006|0.0001|1e-005|1.23457e+008|1E-010");
    sp(b, "%g|%g|%g|%.3g|%#g|%g", 0.0, 1.5, 100.0, 1234.5, 1.0, 1e100);
    CHECK_STR(b, "0|1.5|100|1.23e+003|1.00000|1e+100");
    sp(b, "%.20f", 0.1);
    CHECK_STR(b, "0.10000000000000001000");   /* 17 significant digits, then zeros */
    sp(b, "%.15f|%.17g", 0.1, 0.1);
    CHECK_STR(b, "0.100000000000000|0.10000000000000001");
    sp(b, "%f|%f", 1e22, 123456789012345678.0);
    CHECK_STR(b, "10000000000000000000000.000000|123456789012345680.000000");
    sp(b, "%e", 1e300);
    CHECK_STR(b, "1.000000e+300");
    sp(b, "%f|%.3f", 0.0, -0.0);
    CHECK_STR(b, "0.000000|-0.000");
    sp(b, "%lf|%Lf", 2.5, 2.5);
    CHECK_STR(b, "2.500000|2.500000");

    /* infinities and NaNs */
    union { double d; uint64_t u; } v;
    v.u = 0x7ff0000000000000ULL;
    sp(b, "%f|%e|%g|%.2f|%.0f", v.d, v.d, v.d, v.d, v.d);
    CHECK_STR(b, "1.#INF00|1.#INF00e+000|1.#INF|1.#I|1");
    v.u = 0xfff0000000000000ULL;
    sp(b, "%f|%10f|%-10f|", v.d, v.d, v.d);
    CHECK_STR(b, "-1.#INF00| -1.#INF00|-1.#INF00 |");
    v.u = 0x7ff8000000000000ULL;
    sp(b, "%f|%g", v.d, v.d);
    CHECK_STR(b, "1.#QNAN0|1.#QNAN");
    v.u = 0xfff8000000000000ULL;   /* x87 "real indefinite" */
    sp(b, "%f|%g", v.d, v.d);
    CHECK_STR(b, "-1.#IND00|-1.#IND");
    swp(w, W("%f|%e"), 1.0 / 3.0, 1.0 / 3.0);
    CHECK_STR(narrow(w), "0.333333|3.333333e-001");

    /* _vsnwprintf / _snwprintf / _snprintf truncation semantics */
    vsnwprintf_fn vsnw = R("_vsnwprintf");
    vsnw_under_test = vsnw;
    snwprintf_fn snw = R("_snwprintf");
    snprintf_fn snp = R("_snprintf");
    WCHAR tw[16];
    for (int i = 0; i < 16; i++)
        tw[i] = 0xaaaa;
    int r = snw(tw, 5, W("%d"), 123456);
    CHECK(r == -1);
    CHECK(tw[0] == '1' && tw[4] == '5' && tw[5] == 0xaaaa);   /* count chars, no terminator */
    for (int i = 0; i < 16; i++)
        tw[i] = 0xaaaa;
    r = snw(tw, 5, W("%d"), 12345);
    CHECK(r == 5 && tw[4] == '5' && tw[5] == 0xaaaa);          /* fits exactly: no terminator */
    r = snw(tw, 6, W("%d"), 12345);
    CHECK(r == 5 && tw[5] == 0);                                /* room for the terminator */
    r = snw(tw, 0, W("%d"), 1);
    CHECK(r == -1);
    r = snw(tw, 0, W(""));
    CHECK(r == 0);
    r = snw(NULL, 0, W("abc"));
    CHECK(r == -1);
    char tb[16];
    memset(tb, 'z', sizeof tb);
    r = snp(tb, 3, "%s", "abcdef");
    CHECK(r == -1 && !memcmp(tb, "abczzz", 6));
    r = snp(tb, 8, "%s", "abc");
    CHECK(r == 3 && !strcmp(tb, "abc"));
    {
        /* through a real va_list: the args pointer of a variadic caller */
        WCHAR out[32];
        r = call_vsnw(out, 32, W("%s=%d (%5.1f)"), W("x"), 7, 2.25);
        CHECK(r == 11);
        CHECK_STR(narrow(out), "x=7 (  2.3)");   /* 2.25 -> 2.3: half away from zero */
    }

    /* the _s and counting variants */
    {
        sprintf_fn sps = R("sprintf_s");
        int (CDECL *sps2)(char *, size_t, const char *, ...) = (void *)sps;
        char small[8];
        r = sps2(small, sizeof small, "%s", "toolongstring");
        CHECK(r == -1 && small[0] == 0);
        r = sps2(small, sizeof small, "%s", "ok");
        CHECK(r == 2 && !strcmp(small, "ok"));
        int (CDECL *scp)(const char *, ...) = R("_scprintf");
        CHECK(scp("%d-%s", 12, "abc") == 6);
        int (CDECL *scw)(const WCHAR *, ...) = R("_scwprintf");
        CHECK(scw(W("%s%d"), W("ab"), 123) == 5);
        int (CDECL *swc)(WCHAR *, size_t, const WCHAR *, ...) = R("_swprintf_c");
        r = swc(tw, 4, W("%s"), W("abcdef"));
        CHECK(r == -1 && tw[3] == 0);
    }
}

/* ---- scanf ---- */

static void test_scanf(void)
{
    swscanf_fn sw = R("swscanf");
    sscanf_fn ss = R("sscanf");
    int i = 0, j = 0, n = 0;
    float f = 0;
    double d = 0;
    WCHAR ws[64];
    char s[64];
    unsigned u = 0;
    short sh = 0;
    int64_t i64 = 0;

    int r = sw(W("12 abc 3.5"), W("%d %s %f"), &i, ws, &f);
    CHECK(r == 3 && i == 12 && f == 3.5f);
    CHECK_STR(narrow(ws), "abc");
    r = sw(W("0x1F 077 255"), W("%i %i %i"), &i, &j, &n);
    CHECK(r == 3 && i == 31 && j == 63 && n == 255);
    r = sw(W("ff 17 -5"), W("%x %o %d"), &u, &j, &i);
    CHECK(r == 3 && u == 255 && j == 15 && i == -5);
    r = sw(W("4294967295"), W("%u"), &u);
    CHECK(r == 1 && u == 4294967295u);
    r = sw(W("1,2"), W("%d,%d"), &i, &j);
    CHECK(r == 2 && i == 1 && j == 2);
    r = sw(W("abc"), W("%d"), &i);
    CHECK(r == 0);
    r = sw(W(""), W("%d"), &i);
    CHECK(r == -1);
    r = sw(W("   "), W("%d"), &i);
    CHECK(r == -1);
    r = sw(W("5"), W("%d %d"), &i, &j);
    CHECK(r == 1 && i == 5);
    r = sw(W("12345"), W("%2d%3d"), &i, &j);
    CHECK(r == 2 && i == 12 && j == 345);
    r = sw(W("123456 789"), W("%*d %d"), &i);
    CHECK(r == 1 && i == 789);
    r = sw(W("65537"), W("%hd"), &sh);
    CHECK(r == 1 && sh == 1);
    r = sw(W("123456789012"), W("%I64d"), &i64);
    CHECK(r == 1 && i64 == 123456789012LL);
    r = sw(W("2.5e2"), W("%lf"), &d);
    CHECK(r == 1 && d == 250.0);
    r = sw(W("-1.5E-1x"), W("%f%n"), &f, &n);
    CHECK(r == 1 && f == -0.15f && n == 7);
    r = sw(W("abc,def"), W("%[a-c]%*c%[^,]"), ws, ws + 10);
    CHECK(r == 2);
    CHECK_STR(narrow(ws), "abc");
    CHECK_STR(narrow(ws + 10), "def");
    r = sw(W("xyz"), W("%c%c"), ws, ws + 1);
    CHECK(r == 2 && ws[0] == 'x' && ws[1] == 'y');
    r = sw(W("  hello world"), W("%S %hs"), s, s + 20);   /* narrow targets in the wide function */
    CHECK(r == 2);
    CHECK_STR(s, "hello");
    CHECK_STR(s + 20, "world");
    r = sw(W("key=value"), W("%[^=]=%s"), ws, ws + 20);
    CHECK(r == 2);
    CHECK_STR(narrow(ws), "key");
    CHECK_STR(narrow(ws + 20), "value");
    r = sw(W("100%"), W("%d%%"), &i);
    CHECK(r == 1 && i == 100);
    r = sw(W("1 2 3 4"), W("%d %d"), &i, &j);
    CHECK(r == 2 && i == 1 && j == 2);

    /* narrow: %s/%c store bytes */
    r = ss("name 42", "%s %d", s, &i);
    CHECK(r == 2 && i == 42);
    CHECK_STR(s, "name");
    r = ss("ab", "%lc", ws);
    CHECK(r == 1 && ws[0] == 'a');
    r = ss("", "%s", s);
    CHECK(r == -1);
}

/* ---- strings and numbers ---- */

static void test_numbers(void)
{
    typedef unsigned long (CDECL *wcstoul_fn)(const WCHAR *, WCHAR **, int);
    wcstoul_fn wcstoul = R("wcstoul");
    WCHAR *end;
    const WCHAR *s;

    *errno_ptr() = 0;
    s = W("123");
    CHECK(wcstoul(s, &end, 10) == 123 && end == s + 3);
    s = W("0x1F");
    CHECK(wcstoul(s, &end, 0) == 31 && end == s + 4);
    CHECK(wcstoul(s, &end, 16) == 31 && end == s + 4);
    s = W("0X1f");
    CHECK(wcstoul(s, &end, 16) == 31 && end == s + 4);
    s = W("  42xyz");
    CHECK(wcstoul(s, &end, 10) == 42 && end == s + 4);
    s = W("-1");
    CHECK(wcstoul(s, &end, 10) == 0xffffffffu && end == s + 2 && *errno_ptr() == 0);
    s = W("+7");
    CHECK(wcstoul(s, &end, 10) == 7 && end == s + 2);
    s = W("0x");
    CHECK(wcstoul(s, &end, 0) == 0 && end == s + 1);   /* just the "0" */
    s = W("0x");
    CHECK(wcstoul(s, &end, 16) == 0 && end == s + 1);
    s = W("");
    CHECK(wcstoul(s, &end, 10) == 0 && end == s);
    s = W("xyz");
    CHECK(wcstoul(s, &end, 10) == 0 && end == s);
    s = W("   ");
    CHECK(wcstoul(s, &end, 10) == 0 && end == s);
    s = W("1012");
    CHECK(wcstoul(s, &end, 2) == 5 && end == s + 3);
    s = W("zz");
    CHECK(wcstoul(s, &end, 36) == 1295 && end == s + 2);
    s = W("0777");
    CHECK(wcstoul(s, &end, 0) == 0777 && end == s + 4);
    s = W("08");
    CHECK(wcstoul(s, &end, 0) == 0 && end == s + 1);   /* octal: stops at 8 */
    *errno_ptr() = 0;
    s = W("99999999999");
    CHECK(wcstoul(s, &end, 10) == ULONG_MAX && end == s + 11 && *errno_ptr() == 34);
    *errno_ptr() = 0;
    s = W("4294967295");
    CHECK(wcstoul(s, &end, 10) == 4294967295u && *errno_ptr() == 0);
    s = W("4294967296");
    CHECK(wcstoul(s, &end, 10) == ULONG_MAX && *errno_ptr() == 34);
    CHECK(wcstoul(s, NULL, 10) == ULONG_MAX);   /* NULL endptr is fine */

    long (CDECL *wcstol)(const WCHAR *, WCHAR **, int) = R("wcstol");
    *errno_ptr() = 0;
    CHECK(wcstol(W("-2147483648"), NULL, 10) == INT_MIN && *errno_ptr() == 0);
    CHECK(wcstol(W("2147483648"), NULL, 10) == INT_MAX && *errno_ptr() == 34);
    *errno_ptr() = 0;
    CHECK(wcstol(W("-2147483649"), NULL, 10) == INT_MIN && *errno_ptr() == 34);

    long (CDECL *strtol)(const char *, char **, int) = R("strtol");
    char *cend;
    const char *cs = "  -0x10zz";
    CHECK(strtol(cs, &cend, 16) == -16 && cend == cs + 7);
    unsigned long (CDECL *strtoul)(const char *, char **, int) = R("strtoul");
    CHECK(strtoul("ff", NULL, 16) == 255);

    int (CDECL *wtoi)(const WCHAR *) = R("_wtoi");
    CHECK(wtoi(W("  -42abc")) == -42);
    CHECK(wtoi(W("")) == 0);
    CHECK(((long (CDECL *)(const WCHAR *))R("_wtol"))(W("77")) == 77);
    CHECK(((int (CDECL *)(const char *))R("atoi"))("123xyz") == 123);
    CHECK(((int64_t(CDECL *)(const char *))R("_atoi64"))("-9000000000") == -9000000000LL);
    CHECK(((int64_t(CDECL *)(const WCHAR *))R("_wtoi64"))(W("9000000000")) == 9000000000LL);
    CHECK(((double (CDECL *)(const char *))R("atof"))("3.5e2xyz") == 350.0);
    CHECK(((double (CDECL *)(const char *))R("atof"))("  -.25") == -0.25);
    CHECK(((double (CDECL *)(const char *))R("atof"))("inf") == 0.0);   /* not MSVC syntax */
    CHECK(((double (CDECL *)(const char *))R("atof"))("") == 0.0);
    CHECK(((double (CDECL *)(const WCHAR *))R("_wtof"))(W("1.5")) == 1.5);
    {
        double (CDECL *wcstod)(const WCHAR *, WCHAR **) = R("wcstod");
        s = W("12.5e1 rest");
        CHECK(wcstod(s, &end) == 125.0 && end == s + 6);
        double (CDECL *strtod)(const char *, char **) = R("strtod");
        cs = "1e";
        CHECK(strtod(cs, &cend) == 1.0 && cend == cs + 1);
        cs = ".";
        CHECK(strtod(cs, &cend) == 0.0 && cend == cs);
    }

    char b[80];
    WCHAR wb[80];
    char *(CDECL *itoa)(int, char *, int) = R("_itoa");
    CHECK_STR(itoa(-255, b, 10), "-255");
    CHECK_STR(itoa(-255, b, 16), "ffffff01");
    CHECK_STR(itoa(255, b, 2), "11111111");
    CHECK_STR(itoa(0, b, 10), "0");
    CHECK_STR(((char *(CDECL *)(long, char *, int))R("_ltoa"))(123456, b, 10), "123456");
    CHECK_STR(((char *(CDECL *)(int64_t, char *, int))R("_i64toa"))(-5000000000LL, b, 10), "-5000000000");
    CHECK_STR(((char *(CDECL *)(uint64_t, char *, int))R("_ui64toa"))(0xfedcba9876543210ULL, b, 16), "fedcba9876543210");
    CHECK(((WCHAR *(CDECL *)(int, WCHAR *, int))R("_itow"))(-12, wb, 10) == wb);
    CHECK_STR(narrow(wb), "-12");
    CHECK_STR(narrow(((WCHAR *(CDECL *)(int64_t, WCHAR *, int))R("_i64tow"))(1LL << 40, wb, 10)), "1099511627776");
    CHECK(((int (CDECL *)(int))R("abs"))(-5) == 5);
    CHECK(((long (CDECL *)(long))R("labs"))(-5) == 5);
}

static void test_strings(void)
{
    int (CDECL *wcsicmp)(const WCHAR *, const WCHAR *) = R("_wcsicmp");
    CHECK(wcsicmp(W("Hello"), W("hELLO")) == 0);
    CHECK(wcsicmp(W("a"), W("B")) < 0);
    CHECK(wcsicmp(W("\u00c9a"), W("\u00e9A")) == 0);
    int (CDECL *wcsnicmp)(const WCHAR *, const WCHAR *, size_t) = R("_wcsnicmp");
    CHECK(wcsnicmp(W("HelloX"), W("helloY"), 5) == 0);
    CHECK(wcsnicmp(W("HelloX"), W("helloY"), 6) < 0);
    CHECK(wcsnicmp(W("a"), W("b"), 0) == 0);
    int (CDECL *stricmp)(const char *, const char *) = R("_stricmp");
    CHECK(stricmp("AbC", "aBc") == 0 && stricmp("abc", "abd") < 0 && stricmp("b", "A") > 0);
    CHECK(((int (CDECL *)(const char *, const char *, size_t))R("_strnicmp"))("ABCx", "abcy", 3) == 0);

    WCHAR b[16];
    WCHAR *(CDECL *wcsupr)(WCHAR *) = R("_wcsupr");
    rl_wcscpy(b, W("abc\u00e9z"));
    CHECK(wcsupr(b) == b);
    CHECK(b[0] == 'A' && b[3] == 0xc9 && b[4] == 'Z');
    WCHAR *(CDECL *wcslwr)(WCHAR *) = R("_wcslwr");
    wcslwr(b);
    CHECK(b[0] == 'a' && b[3] == 0xe9);

    WCHAR *(CDECL *wcsncpy)(WCHAR *, const WCHAR *, size_t) = R("wcsncpy");
    for (int i = 0; i < 16; i++)
        b[i] = 0x1111;
    wcsncpy(b, W("ab"), 6);
    CHECK(b[0] == 'a' && b[1] == 'b' && b[2] == 0 && b[5] == 0 && b[6] == 0x1111);   /* zero padded */
    wcsncpy(b, W("abcdef"), 3);
    CHECK(b[2] == 'c' && b[3] == 0);   /* no terminator added; old zero stays */
    WCHAR *(CDECL *wcsncat)(WCHAR *, const WCHAR *, size_t) = R("wcsncat");
    rl_wcscpy(b, W("ab"));
    wcsncat(b, W("cdef"), 2);
    CHECK_STR(narrow(b), "abcd");

    const WCHAR *hay = W("hello world");
    CHECK(((WCHAR *(CDECL *)(const WCHAR *, WCHAR))R("wcschr"))(hay, 'o') == hay + 4);
    CHECK(((WCHAR *(CDECL *)(const WCHAR *, WCHAR))R("wcschr"))(hay, 0) == hay + 11);
    CHECK(((WCHAR *(CDECL *)(const WCHAR *, WCHAR))R("wcschr"))(hay, 'z') == NULL);
    CHECK(((WCHAR *(CDECL *)(const WCHAR *, WCHAR))R("wcsrchr"))(hay, 'o') == hay + 7);
    CHECK(((WCHAR *(CDECL *)(const WCHAR *, const WCHAR *))R("wcsstr"))(hay, W("wor")) == hay + 6);
    CHECK(((WCHAR *(CDECL *)(const WCHAR *, const WCHAR *))R("wcsstr"))(hay, W("")) == hay);
    CHECK(((WCHAR *(CDECL *)(const WCHAR *, const WCHAR *))R("wcsstr"))(hay, W("xyz")) == NULL);
    CHECK(((int (CDECL *)(const WCHAR *, const WCHAR *, size_t))R("wcsncmp"))(W("abcx"), W("abcy"), 3) == 0);
    CHECK(((int (CDECL *)(const WCHAR *, const WCHAR *))R("wcscmp"))(W("a"), W("b")) < 0);
    CHECK(((size_t (CDECL *)(const WCHAR *))R("wcslen"))(hay) == 11);
    CHECK(((int (CDECL *)(int))R("_ismbblead"))(0x81) == 0);
    CHECK(((int (CDECL *)(unsigned))R("iswdigit"))('7') && !((int (CDECL *)(unsigned))R("iswdigit"))('a'));
    CHECK(((int (CDECL *)(unsigned))R("iswalpha"))(0xe9) && ((int (CDECL *)(unsigned))R("iswspace"))('\t'));
    CHECK(((int (CDECL *)(int))R("tolower"))('Q') == 'q' && ((int (CDECL *)(int))R("toupper"))('q') == 'Q');
    CHECK(((int (CDECL *)(int))R("isalpha"))('x') && !((int (CDECL *)(int))R("isalpha"))(0xe9));
    CHECK(((unsigned (CDECL *)(unsigned))R("towupper"))(0xe9) == 0xc9);

    int (CDECL *memmove_s)(void *, size_t, const void *, size_t) = R("memmove_s");
    char m[8] = "abcdefg";
    CHECK(memmove_s(m, 8, m + 2, 5) == 0 && !strcmp(m, "cdefgfg"));
    CHECK(memmove_s(m, 3, "abcdef", 6) == 34);   /* ERANGE */
    CHECK(memmove_s(m, 8, NULL, 0) == 0);
    CHECK(memmove_s(NULL, 8, "a", 1) == 22);     /* EINVAL */
    CHECK_STR(((char *(CDECL *)(char *))R("_strlwr"))(strcpy(m, "AbC")), "abc");
    char *dup = ((char *(CDECL *)(const char *))R("_strdup"))("dup");
    CHECK_STR(dup, "dup");
    ((void (CDECL *)(void *))R("free"))(dup);
    WCHAR *wdup = ((WCHAR *(CDECL *)(const WCHAR *))R("_wcsdup"))(W("wdup"));
    CHECK_STR(narrow(wdup), "wdup");
    ((void (CDECL *)(void *))R("free"))(wdup);
}

/* ---- startup ---- */

static int order[8], order_n;
static void CDECL init_a(void) { order[order_n++] = 1; }
static void CDECL init_b(void) { order[order_n++] = 2; }
static int CDECL inite_ok(void) { order[order_n++] = 3; return 0; }
static int CDECL inite_fail(void) { order[order_n++] = 4; return 17; }
static int CDECL inite_never(void) { order[order_n++] = 5; return 0; }

static void test_startup(void)
{
    void (CDECL *initterm)(void (CDECL **)(void), void (CDECL **)(void)) = R("_initterm");
    void (CDECL *tab[])(void) = { init_a, NULL, init_b, NULL };
    initterm(tab, tab + 4);
    CHECK(order_n == 2 && order[0] == 1 && order[1] == 2);
    initterm(tab, tab);
    CHECK(order_n == 2);

    int (CDECL *initterm_e)(int (CDECL **)(void), int (CDECL **)(void)) = R("_initterm_e");
    int (CDECL *etab[])(void) = { inite_ok, NULL, inite_fail, inite_never };
    order_n = 0;
    CHECK(initterm_e(etab, etab + 4) == 17);
    CHECK(order_n == 2 && order[0] == 3 && order[1] == 4);
    order_n = 0;
    CHECK(initterm_e(etab, etab + 1) == 0 && order_n == 1);

    /* command line splitting */
    struct { const char *cl; int argc; const char *argv[8]; } cases[] = {
        { "\"C:\\Program Files\\x.exe\" a \"b c\" d\\\"e \"f\\\\\" g\\\\\\h",
          6, { "C:\\Program Files\\x.exe", "a", "b c", "d\"e", "f\\", "g\\\\\\h" } },
        { "prog", 1, { "prog" } },
        { "prog   one\ttwo  ", 3, { "prog", "one", "two" } },
        { "\"C:\\Rune\\System\\Rune.exe\"", 1, { "C:\\Rune\\System\\Rune.exe" } },
        { "\"C:\\a b\\x.exe\" -log \"-ini=C:\\x y\\z.ini\"", 3, { "C:\\a b\\x.exe", "-log", "-ini=C:\\x y\\z.ini" } },
        { "p \"a\"\"b\" c", 3, { "p", "a\"b", "c" } },          /* "" inside quotes: literal quote */
        { "p \"\"", 2, { "p", "" } },
        { "p a\\\\\\\"b", 2, { "p", "a\\\"b" } },                /* 3 backslashes + quote */
        { "p \"a b\\\\\\\" c\"", 2, { "p", "a b\\\" c" } },
        { "p \"x", 2, { "p", "x" } },                            /* unterminated quote */
        { "", 1, { "" } },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int argc;
        char **argv;
        crt_parse_cmdline(cases[i].cl, &argc, &argv);
        CHECK(argc == cases[i].argc);
        for (int k = 0; k < argc && k < cases[i].argc; k++) {
            if (strcmp(argv[k], cases[i].argv[k]))
                printf("  case %zu arg %d: got [%s] want [%s]\n", i, k, argv[k], cases[i].argv[k]);
            CHECK(!strcmp(argv[k], cases[i].argv[k]));
        }
        CHECK(argv[argc] == NULL);
        free(argv);
    }

    /* __getmainargs / __wgetmainargs through the export */
    rl_cmdline_a = "\"C:\\Rune\\System\\Rune.exe\" -log \"x y\"";
    rl_cmdline_w = rl_utf82w_dup(rl_cmdline_a);
    int (CDECL *gma)(int *, char ***, char ***, int, void *) = R("__getmainargs");
    int argc = 0;
    char **argv = NULL, **envp = NULL;
    CHECK(gma(&argc, &argv, &envp, 0, NULL) == 0);
    CHECK(argc == 3 && !strcmp(argv[0], "C:\\Rune\\System\\Rune.exe") && !strcmp(argv[2], "x y"));
    CHECK(envp != NULL);
    int (CDECL *wgma)(int *, WCHAR ***, WCHAR ***, int, void *) = R("__wgetmainargs");
    WCHAR **wargv = NULL, **wenvp = NULL;
    CHECK(wgma(&argc, &wargv, &wenvp, 0, NULL) == 0);
    CHECK(argc == 3 && !strcmp(narrow(wargv[1]), "-log") && wargv[3] == NULL);

    /* _acmdln is the loader's command line variable */
    const struct rl_export *e = rl_builtin_lookup("msvcr90.dll", "_acmdln", 0);
    CHECK(e && (e->flags & RL_EXPORT_F_DATA) && *(char **)e->addr == rl_cmdline_a);
    e = rl_builtin_lookup("msvcr90.dll", "_adjust_fdiv", 0);
    CHECK(e && (e->flags & RL_EXPORT_F_DATA) && *(int *)e->addr == 0);

    int *(CDECL *pfmode)(void) = R("__p__fmode");
    CHECK(*pfmode() == 0 && pfmode() == pfmode());
    CHECK(*((int *(CDECL *)(void))R("__p__commode"))() == 0);
    void (CDECL *set_app)(int) = R("__set_app_type");
    set_app(2);
    ((void (CDECL *)(void *))R("__setusermatherr"))(NULL);
    CHECK(((int (CDECL *)(int))R("_configthreadlocale"))(0) == 0);
    void *(CDECL *enc)(void *) = R("_encode_pointer"), *(CDECL *dec)(void *) = R("_decode_pointer");
    int x;
    CHECK(dec(enc(&x)) == &x);
    CHECK(((void *(CDECL *)(void))R("_encoded_null"))() == enc(NULL));
    ((void (CDECL *)(int))R("_crt_debugger_hook"))(1);

    /* _lock/_unlock are recursive and cover many lock numbers */
    void (CDECL *lock)(int) = R("_lock");
    void (CDECL *unlock)(int) = R("_unlock");
    for (int n = 0; n < 64; n++) {
        lock(n);
        lock(n);
        unlock(n);
        unlock(n);
    }

    /* __dllonexit: the DLL CRT's own table grows through realloc */
    typedef void (CDECL *pvfv)(void);
    pvfv (CDECL *dllonexit)(pvfv, pvfv **, pvfv **) = (void *)R("__dllonexit");
    void *(CDECL *malloc_crt)(size_t) = R("_malloc_crt");
    pvfv *begin = malloc_crt(2 * sizeof(pvfv)), *end_ = begin;
    CHECK(dllonexit(init_a, &begin, &end_) == init_a);
    CHECK(end_ == begin + 1 && begin[0] == init_a);
    for (int i = 0; i < 40; i++)
        CHECK(dllonexit(i & 1 ? init_a : init_b, &begin, &end_) == (i & 1 ? init_a : init_b));
    CHECK(end_ - begin == 41 && begin[40] == init_a && begin[39] == init_b && begin[0] == init_a);
    CHECK(dllonexit(init_a, NULL, &end_) == NULL);
    pvfv *nul = NULL;
    CHECK(dllonexit(init_a, &nul, &end_) == NULL);
    ((void (CDECL *)(void *))R("free"))(begin);

    /* _onexit / atexit / _cexit run once, last registered first */
    order_n = 0;
    pvfv (CDECL *onexit)(pvfv) = (void *)R("_onexit");
    int (CDECL *atexit_)(pvfv) = R("atexit");
    CHECK(onexit(init_a) == init_a);
    CHECK(atexit_(init_b) == 0);
    void (CDECL *cexit)(void) = R("_cexit");
    cexit();
    CHECK(order_n == 2 && order[0] == 2 && order[1] == 1);
    cexit();
    CHECK(order_n == 2);
}

/* exit() runs the handlers, then ends the process with the code. */
static void CDECL exit_handler(void)
{
    (void)!write(3, "H", 1);
}

static void test_exit(void)
{
    int fds[2];
    CHECK(pipe(fds) == 0);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], 3);
        ((int (CDECL *)(void (CDECL *)(void)))R("atexit"))(exit_handler);
        ((void (CDECL *)(int))R("exit"))(7);
        _exit(99);
    }
    close(fds[1]);
    int status = 0;
    waitpid(pid, &status, 0);
    char c = 0;
    ssize_t got = read(fds[0], &c, 1);
    close(fds[0]);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7);
    CHECK(got == 1 && c == 'H');

    pid = fork();
    if (pid == 0) {
        ((int (CDECL *)(void (CDECL *)(void)))R("atexit"))(exit_handler);
        ((void (CDECL *)(int))R("_exit"))(5);
        _exit(99);
    }
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 5);
}

/* ---- floating point control ---- */

static unsigned short x87_cw(void)
{
    unsigned short cw;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    return cw;
}

static void test_fpu_control(void)
{
    unsigned (CDECL *controlfp)(unsigned, unsigned) = R("_controlfp");
    unsigned (CDECL *control87)(unsigned, unsigned) = R("_control87");
    int (CDECL *controlfp_s)(unsigned *, unsigned, unsigned) = R("_controlfp_s");
    unsigned short saved = x87_cw();

    unsigned short start = 0x027f;   /* Windows default: 53 bit, all masked, nearest */
    __asm__ volatile("fldcw %0" ::"m"(start));
    unsigned cur = controlfp(0, 0);
    CHECK(cur == (0x1f | 0x80000 | 0x10000));   /* all EM masked + denormal, _PC_53 */

    CHECK((controlfp(0x20000, 0x30000) & 0x30000) == 0x20000);   /* _PC_24 */
    CHECK((x87_cw() & 0x300) == 0x000);
    CHECK((controlfp(0x10000, 0x30000) & 0x30000) == 0x10000);   /* _PC_53 */
    CHECK((x87_cw() & 0x300) == 0x200);
    CHECK((controlfp(0, 0x30000) & 0x30000) == 0);               /* _PC_64 */
    CHECK((x87_cw() & 0x300) == 0x300);
    controlfp(0x10000, 0x30000);

    CHECK((controlfp(0x300, 0x300) & 0x300) == 0x300);           /* _RC_CHOP */
    CHECK((x87_cw() & 0xc00) == 0xc00);
    controlfp(0x100, 0x300);                                     /* _RC_DOWN */
    CHECK((x87_cw() & 0xc00) == 0x400);
    controlfp(0x200, 0x300);                                     /* _RC_UP */
    CHECK((x87_cw() & 0xc00) == 0x800);
    controlfp(0, 0x300);                                         /* _RC_NEAR */
    CHECK((x87_cw() & 0xc00) == 0);

    /* Unmasking with a pending status flag faults on the next x87 instruction:
     * clear the flags first, as real code does with _clearfp. */
    unsigned (CDECL *clearfp)(void) = R("_clearfp");
    clearfp();

    /* _controlfp never touches the denormal mask (x87 DM stays set) */
    controlfp(0x1f, 0x0008001f);
    CHECK((x87_cw() & 0x3f) == 0x3f);
    cur = controlfp(0x08 | 0x10, 0x0008001f);   /* only zero-divide and invalid masked */
    CHECK((x87_cw() & 0x3f) == (0x04 | 0x01 | 0x02));
    CHECK((cur & 0x0008001f) == (0x08 | 0x10 | 0x80000));
    clearfp();
    controlfp(0, 0x0008001f);                   /* unmask all but denormal */
    CHECK((x87_cw() & 0x3f) == 0x02);
    CHECK((control87(0, 0x0008001f) & 0x0008001f) == 0);   /* _control87 clears denormal too */
    CHECK((x87_cw() & 0x3f) == 0);
    control87(0x0008001f, 0x0008001f);
    CHECK((x87_cw() & 0x3f) == 0x3f);

    unsigned out = 0;
    CHECK(controlfp_s(&out, 0x20000, 0x30000) == 0);
    CHECK((out & 0x30000) == 0x20000 && (x87_cw() & 0x300) == 0);
    CHECK(controlfp_s(&out, 0x10000, 0x30000) == 0 && (x87_cw() & 0x300) == 0x200);
    CHECK(controlfp_s(&out, 0x8000, 0x8000) == 22);              /* unsupported bit: EINVAL */
    CHECK(controlfp_s(&out, 0x01000000, 0x03000000) == 0);       /* SSE denormal control: ignored */
    CHECK(controlfp_s(NULL, 0, 0) == 0);

    /* behaviour check: 24-bit precision rounds doubles to float mantissas */
    controlfp(0x20000, 0x30000);
    volatile double a = 1.0, b = 1e-10, sum;
    sum = a + b;
    CHECK(sum == 1.0);   /* with 24-bit mantissa the tiny addend vanishes */
    controlfp(0x10000, 0x30000);
    sum = a + b;
    CHECK(sum != 1.0);

    clearfp();
    __asm__ volatile("fldcw %0" ::"m"(saved));
}

/* ---- x87 register convention ---- */

/* Pushes keep (to prove the stack below the operand survives), the operands
 * like MSVC code does, calls fn, and pops result and keep. */
static double ci1(void *fn, double x, int *keep_ok)
{
    double r, keep_out, keep = 123.5;
    __asm__ volatile("fldl %[keep]\n\tfldl %[x]\n\tcall *%[fn]\n\tfstpl %[r]\n\tfstpl %[ko]\n"
                     : [r] "=m"(r), [ko] "=m"(keep_out)
                     : [keep] "m"(keep), [x] "m"(x), [fn] "r"(fn)
                     : "eax", "ecx", "edx", "cc", "memory", "st", "st(1)", "st(2)", "st(3)");
    *keep_ok = keep_out == 123.5;
    return r;
}

static double ci2(void *fn, double first, double second, int *keep_ok)
{
    double r, keep_out, keep = 123.5;
    __asm__ volatile("fldl %[keep]\n\tfldl %[a]\n\tfldl %[b]\n\tcall *%[fn]\n\tfstpl %[r]\n\tfstpl %[ko]\n"
                     : [r] "=m"(r), [ko] "=m"(keep_out)
                     : [keep] "m"(keep), [a] "m"(first), [b] "m"(second), [fn] "r"(fn)
                     : "eax", "ecx", "edx", "cc", "memory", "st", "st(1)", "st(2)", "st(3)");
    *keep_ok = keep_out == 123.5;
    return r;
}

static int near(double a, double b) { return fabs(a - b) <= 1e-12 * (1 + fabs(b)); }

static void test_ci(void)
{
    int ok;
    CHECK(near(ci1(R("_CIsin"), 0.5, &ok), sin(0.5)) && ok);
    CHECK(near(ci1(R("_CIcos"), 0.5, &ok), cos(0.5)) && ok);
    CHECK(near(ci1(R("_CItan"), 0.5, &ok), tan(0.5)) && ok);
    CHECK(near(ci1(R("_CIexp"), 1.5, &ok), exp(1.5)) && ok);
    CHECK(near(ci1(R("_CIlog"), 7.0, &ok), log(7.0)) && ok);
    CHECK(near(ci1(R("_CIacos"), 0.25, &ok), acos(0.25)) && ok);
    CHECK(near(ci1(R("_CIatan"), 2.0, &ok), atan(2.0)) && ok);
    CHECK(ci1(R("_CIsqrt"), 144.0, &ok) == 12.0 && ok);
    CHECK(near(ci1(R("_CIsin"), 1e6, &ok), sin(1e6)) && ok);
    CHECK(isnan(ci1(R("_CIsqrt"), -1.0, &ok)) && ok);
    /* first argument in ST1, second in ST0 */
    CHECK(near(ci2(R("_CIatan2"), 1.0, -1.0, &ok), atan2(1.0, -1.0)) && ok);
    CHECK(near(ci2(R("_CIatan2"), -1.0, 2.0, &ok), atan2(-1.0, 2.0)) && ok);
    CHECK(ci2(R("_CIpow"), 2.0, 10.0, &ok) == 1024.0 && ok);
    CHECK(near(ci2(R("_CIpow"), 9.0, 0.5, &ok), 3.0) && ok);
    CHECK(near(ci2(R("_CIpow"), 10.0, -2.0, &ok), 0.01) && ok);
    CHECK(near(ci2(R("_CIfmod"), 10.5, 3.0, &ok), 1.5) && ok);
    CHECK(near(ci2(R("_CIfmod"), -10.5, 3.0, &ok), fmod(-10.5, 3.0)) && ok);

    /* _ftol: truncate ST0 into EDX:EAX and pop it */
    struct { double v; int64_t want; } cases[] = {
        { 3.9, 3 }, { -3.9, -3 }, { 0.0, 0 }, { -1.5, -1 }, { 1099511627776.5, 1099511627776LL },
        { -2147483648.0, -2147483648LL }, { 4294967296.0, 4294967296LL }, { 0.999, 0 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        uint32_t lo, hi;
        double keep = 55.0, keep_out;
        double v = cases[i].v;
        void *fn = R("_ftol");
        __asm__ volatile("fldl %[keep]\n\tfldl %[v]\n\tcall *%[fn]\n\tfstpl %[ko]\n"
                         : "=a"(lo), "=d"(hi), [ko] "=m"(keep_out)
                         : [keep] "m"(keep), [v] "m"(v), [fn] "r"(fn)
                         : "ecx", "cc", "memory", "st", "st(1)", "st(2)");
        int64_t got = (int64_t)(((uint64_t)hi << 32) | lo);
        CHECK(got == cases[i].want);
        CHECK(keep_out == 55.0);
    }
    /* the rounding mode is left as found, and truncation holds in every mode */
    for (int rc = 0; rc < 4; rc++) {
        unsigned short cw = (unsigned short)(0x027f | (rc << 10)), saved = x87_cw(), after;
        uint32_t lo, hi;
        double v = 2.7;
        void *fn = R("_ftol");
        __asm__ volatile("fldcw %[cw]\n\tfldl %[v]\n\tcall *%[fn]\n\tfnstcw %[after]\n"
                         : "=a"(lo), "=d"(hi), [after] "=m"(after)
                         : [cw] "m"(cw), [v] "m"(v), [fn] "r"(fn)
                         : "ecx", "cc", "memory", "st");
        CHECK(lo == 2 && hi == 0 && after == cw);
        __asm__ volatile("fldcw %0" ::"m"(saved));
    }
}

static void test_math(void)
{
    double (CDECL *fl)(double) = R("floor"), (CDECL * ce)(double) = R("ceil");
    CHECK(fl(-1.5) == -2.0 && fl(1.5) == 1.0 && ce(-1.5) == -1.0 && ce(1.2) == 2.0);
    CHECK(((double (CDECL *)(double, int))R("ldexp"))(1.5, 4) == 24.0);
    CHECK(((double (CDECL *)(double))R("sqrt"))(2.25) == 1.5);
    CHECK(near(((double (CDECL *)(double, double))R("pow"))(2.0, 0.5), M_SQRT2));
    CHECK(near(((double (CDECL *)(double, double))R("atan2"))(1.0, 1.0), M_PI / 4));
    CHECK(((double (CDECL *)(double, double))R("fmod"))(7.0, 4.0) == 3.0);
    double ip;
    CHECK(((double (CDECL *)(double, double *))R("modf"))(3.75, &ip) == 0.75 && ip == 3.0);
    CHECK(((int (CDECL *)(double))R("_isnan"))(NAN) && !((int (CDECL *)(double))R("_isnan"))(1.0));
    CHECK(((int (CDECL *)(double))R("_finite"))(1.0) && !((int (CDECL *)(double))R("_finite"))(INFINITY));
    CHECK(((double (CDECL *)(double, double))R("_hypot"))(3.0, 4.0) == 5.0);
    CHECK(((double (CDECL *)(double))R("fabs"))(-2.5) == 2.5);
    CHECK(((float (CDECL *)(float))R("sinf"))(0.0f) == 0.0f);
}

/* ---- misc: rand, qsort, env, paths ---- */

static int CDECL cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return x < y ? -1 : x > y;
}

struct rec { int key; char pad[11]; };
static int CDECL cmp_rec(const void *a, const void *b) { return ((const struct rec *)a)->key - ((const struct rec *)b)->key; }

static void test_misc(void)
{
    /* rand: the MSVC sequence for seed 1 */
    void (CDECL *srand_)(unsigned) = R("srand");
    int (CDECL *rand_)(void) = R("rand");
    srand_(1);
    int want[] = { 41, 18467, 6334, 26500, 19169, 15724, 11478, 29358, 26962, 24464 };
    for (int i = 0; i < 10; i++)
        CHECK(rand_() == want[i]);
    srand_(42);
    int a = rand_();
    srand_(42);
    CHECK(rand_() == a);

    void (CDECL *qs)(void *, size_t, size_t, int (CDECL *)(const void *, const void *)) = R("qsort");
    unsigned seed = 12345;
    for (size_t n = 0; n < 2000; n = n < 40 ? n + 1 : n * 3) {
        int *v = malloc((n + 1) * sizeof *v), *ref = malloc((n + 1) * sizeof *ref);
        for (size_t i = 0; i < n; i++) {
            seed = seed * 1103515245u + 12345u;
            v[i] = ref[i] = (int)((seed >> 16) % (n < 10 ? 5 : 1000));   /* many duplicates */
        }
        qs(v, n, sizeof *v, cmp_int);
        qsort(ref, n, sizeof *ref, cmp_int);
        CHECK(!memcmp(v, ref, n * sizeof *v));
        free(v);
        free(ref);
    }
    struct rec recs[50];
    for (int i = 0; i < 50; i++) {
        recs[i].key = (i * 37) % 50;
        memset(recs[i].pad, i, sizeof recs[i].pad);
    }
    qs(recs, 50, sizeof recs[0], cmp_rec);
    int ok = 1;
    for (int i = 0; i < 50; i++)
        ok &= recs[i].key == i && recs[i].pad[0] == (char)((i * 23) % 50) /* 23 is the inverse of 37 mod 50 */;
    CHECK(ok);
    int sorted[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 };
    qs(sorted, 20, sizeof sorted[0], cmp_int);
    CHECK(sorted[0] == 1 && sorted[19] == 20);
    int key = 7;
    int *found = ((void *(CDECL *)(const void *, const void *, size_t, size_t, int (CDECL *)(const void *, const void *)))R("bsearch"))(&key, sorted, 20, sizeof(int), cmp_int);
    CHECK(found == sorted + 6);

    /* environment: case-insensitive names, _putenv NAME=value */
    CHECK(((int (CDECL *)(const char *))R("_putenv"))("RlTestVar=hello") == 0);
    char *(CDECL *getenv_)(const char *) = R("getenv");
    CHECK(getenv_("RLTESTVAR") && !strcmp(getenv_("rltestvar"), "hello"));
    CHECK(((int (CDECL *)(const char *))R("_putenv"))("RLTESTVAR=") == 0);
    CHECK(getenv_("RlTestVar") == NULL);
    CHECK(((int (CDECL *)(const char *))R("_putenv"))("noequals") == -1);
    ((int (CDECL *)(const char *))R("_putenv"))("RlWide=wval");
    WCHAR *wv = ((WCHAR *(CDECL *)(const WCHAR *))R("_wgetenv"))(W("RLWIDE"));
    CHECK(wv && !strcmp(narrow(wv), "wval"));
    CHECK(((WCHAR *(CDECL *)(const WCHAR *))R("_wgetenv"))(W("RlNoSuchVar")) == NULL);

    CHECK_STR(((char *(CDECL *)(int, const char *))R("setlocale"))(0, NULL), "C");
    CHECK_STR(((char *(CDECL *)(int, const char *))R("setlocale"))(0, ""), "C");
    {
        void *(CDECL *signal_)(int, void *) = R("signal");
        CHECK(signal_(2, (void *)0x1234) == NULL);       /* SIGINT: previous handler SIG_DFL */
        CHECK(signal_(2, NULL) == (void *)0x1234);
        CHECK(signal_(9, NULL) == (void *)-1 && *errno_ptr() == 22);   /* not an MSVC signal */
        CHECK(signal_(0, NULL) == (void *)-1);
    }

    /* _splitpath / _makepath */
    char drv[8], dir[64], fn[64], ext[16], path[128];
    ((void (CDECL *)(const char *, char *, char *, char *, char *))R("_splitpath"))("C:\\dir\\sub\\file.name.ext", drv, dir, fn, ext);
    CHECK_STR(drv, "C:");
    CHECK_STR(dir, "\\dir\\sub\\");
    CHECK_STR(fn, "file.name");
    CHECK_STR(ext, ".ext");
    ((void (CDECL *)(const char *, char *, char *, char *, char *))R("_splitpath"))("name", drv, dir, fn, ext);
    CHECK(!*drv && !*dir && !strcmp(fn, "name") && !*ext);
    ((void (CDECL *)(const char *, char *, char *, char *, char *))R("_splitpath"))("a/b.dir\\c", NULL, dir, fn, ext);
    CHECK_STR(dir, "a/b.dir\\");
    CHECK_STR(fn, "c");
    WCHAR wd[8], wdir[64], wfn[64], wext[16], wpath[128];
    ((void (CDECL *)(const WCHAR *, WCHAR *, WCHAR *, WCHAR *, WCHAR *))R("_wsplitpath"))(W("D:\\x\\y.z"), wd, wdir, wfn, wext);
    CHECK_STR(narrow(wd), "D:");
    CHECK_STR(narrow(wdir), "\\x\\");
    CHECK_STR(narrow(wfn), "y");
    CHECK_STR(narrow(wext), ".z");
    ((void (CDECL *)(char *, const char *, const char *, const char *, const char *))R("_makepath"))(path, "C", "\\dir", "file", "txt");
    CHECK_STR(path, "C:\\dir\\file.txt");
    ((void (CDECL *)(WCHAR *, const WCHAR *, const WCHAR *, const WCHAR *, const WCHAR *))R("_wmakepath"))(wpath, W("D:"), W("a\\"), W("b"), W(".c"));
    CHECK_STR(narrow(wpath), "D:a\\b.c");

    /* thread helpers go through kernel32 */
    uintptr_t (CDECL *bt)(void *, unsigned, unsigned (WINAPI *)(void *), void *, unsigned, unsigned *) = R("_beginthreadex");
    unsigned tid = 0;
    extern unsigned WINAPI fake_thread_proc(void *);
    uintptr_t h = bt(NULL, 0, fake_thread_proc, (void *)0x1234, 4, &tid);
    CHECK(h == 0xbeef && tid == 77);
}

static void *fake_arg;
static DWORD fake_flags;
unsigned WINAPI fake_thread_proc(void *arg) { return 0; }

static HANDLE WINAPI fake_CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, DWORD(WINAPI *fn)(LPVOID), LPVOID arg, DWORD flags, LPDWORD tid)
{
    fake_arg = arg;
    fake_flags = flags;
    if (fn != (void *)fake_thread_proc)
        return NULL;
    *tid = 77;
    return (HANDLE)0xbeef;
}
RL_EXPORT("kernel32.dll", "CreateThread", fake_CreateThread);

/* ---- stat, stdio, time ---- */

static char tmpdir[64];

static void win_path(char *out, size_t size, const char *rel)
{
    snprintf(out, size, "Z:%s\\%s", tmpdir, rel);
    for (char *p = out; *p; p++)
        if (*p == '/')
            *p = '\\';
}

static void write_raw(const char *rel, const void *data, size_t n)
{
    char p[256];
    snprintf(p, sizeof p, "%s/%s", tmpdir, rel);
    FILE *f = fopen(p, "wb");
    fwrite(data, 1, n, f);
    fclose(f);
}

static size_t read_raw(const char *rel, void *buf, size_t max)
{
    char p[256];
    snprintf(p, sizeof p, "%s/%s", tmpdir, rel);
    FILE *f = fopen(p, "rb");
    if (!f)
        return (size_t)-1;
    size_t n = fread(buf, 1, max, f);
    fclose(f);
    return n;
}

struct stat64i32 {
    unsigned st_dev;
    unsigned short st_ino, st_mode;
    short st_nlink, st_uid, st_gid;
    unsigned st_rdev;
    int32_t st_size;
    LONGLONG st_atime_, st_mtime_, st_ctime_;
};

static void test_stat(void)
{
    _Static_assert(sizeof(struct stat64i32) == 48, "layout");
    _Static_assert(offsetof(struct stat64i32, st_size) == 20, "layout");
    _Static_assert(offsetof(struct stat64i32, st_atime_) == 24, "layout");
    int (CDECL *st)(const char *, struct stat64i32 *) = R("_stat64i32");
    int (CDECL *wst)(const WCHAR *, struct stat64i32 *) = R("_wstat64i32");
    char content[100];
    memset(content, 'x', sizeof content);
    write_raw("a.txt", content, sizeof content);
    char p[256];
    struct stat64i32 s;
    memset(&s, 0xcc, sizeof s);
    win_path(p, sizeof p, "a.txt");
    *errno_ptr() = 0;
    CHECK(st(p, &s) == 0);
    CHECK(s.st_size == 100 && s.st_mode == 0x81b6 && s.st_nlink == 1);
    CHECK(s.st_mtime_ > 1600000000 && s.st_mtime_ == s.st_ctime_);
    win_path(p, sizeof p, "");   /* "Z:\tmp\x\" : directory with trailing backslash */
    CHECK(st(p, &s) == 0 && s.st_mode == 0x41ff);
    p[strlen(p) - 1] = 0;
    CHECK(st(p, &s) == 0 && (s.st_mode & 0xf000) == 0x4000);
    win_path(p, sizeof p, "missing.txt");
    CHECK(st(p, &s) == -1 && *errno_ptr() == 2);
    CHECK(st(NULL, &s) == -1 && *errno_ptr() == 22);
    WCHAR *wp = rl_utf82w_dup(p);
    CHECK(wst(wp, &s) == -1 && *errno_ptr() == 2);
    free(wp);
    win_path(p, sizeof p, "a.txt");
    wp = rl_utf82w_dup(p);
    CHECK(wst(wp, &s) == 0 && s.st_size == 100);
    free(wp);
    char ro[256];
    snprintf(ro, sizeof ro, "%s/ro.txt", tmpdir);
    write_raw("ro.txt", "r", 1);
    chmod(ro, 0444);
    win_path(p, sizeof p, "ro.txt");
    CHECK(st(p, &s) == 0 && s.st_mode == 0x8124);
}

static void test_files(void)
{
    typedef void *(CDECL *fopen_fn)(const char *, const char *);
    fopen_fn fopen_ = R("fopen");
    void *(CDECL *wfopen)(const WCHAR *, const WCHAR *) = R("_wfopen");
    int (CDECL *fclose_)(void *) = R("fclose");
    int (CDECL *fputs_)(const char *, void *) = R("fputs");
    char *(CDECL *fgets_)(char *, int, void *) = R("fgets");
    size_t (CDECL *fread_)(void *, size_t, size_t, void *) = R("fread");
    size_t (CDECL *fwrite_)(const void *, size_t, size_t, void *) = R("fwrite");
    int (CDECL *fseek_)(void *, long, int) = R("fseek");
    long (CDECL *ftell_)(void *) = R("ftell");
    int (CDECL *fseeki64)(void *, int64_t, int) = R("_fseeki64");
    int (CDECL *feof_)(void *) = R("feof");
    char p[256], line[64], raw[256];

    /* text mode write: LF -> CRLF */
    win_path(p, sizeof p, "t.txt");
    void *f = fopen_(p, "wt");
    CHECK(f != NULL);
    fputs_("a\nbc\n", f);
    ((int (CDECL *)(void *, const char *, ...))R("fprintf"))(f, "%d-%s\n", 7, "x");
    fclose_(f);
    size_t n = read_raw("t.txt", raw, sizeof raw);
    CHECK(n == 12 && !memcmp(raw, "a\r\nbc\r\n7-x\r\n", 12));
    /* default mode is text too */
    f = fopen_(p, "w");
    fputs_("q\n", f);
    fclose_(f);
    n = read_raw("t.txt", raw, sizeof raw);
    CHECK(n == 3 && !memcmp(raw, "q\r\n", 3));
    /* binary write: untouched */
    f = fopen_(p, "wb");
    fputs_("a\nb\n", f);
    fclose_(f);
    n = read_raw("t.txt", raw, sizeof raw);
    CHECK(n == 4 && !memcmp(raw, "a\nb\n", 4));

    /* text mode read: CRLF -> LF, lone CR kept, Ctrl-Z ends the file */
    write_raw("t2.txt", "one\r\ntwo\rthree\r\n\r\nlast\x1a" "ignored", 30);
    win_path(p, sizeof p, "t2.txt");
    f = fopen_(p, "rt");
    CHECK(fgets_(line, sizeof line, f) && !strcmp(line, "one\n"));
    CHECK(fgets_(line, sizeof line, f) && !strcmp(line, "two\rthree\n"));
    CHECK(fgets_(line, sizeof line, f) && !strcmp(line, "\n"));
    CHECK(fgets_(line, sizeof line, f) && !strcmp(line, "last"));
    CHECK(fgets_(line, sizeof line, f) == NULL && feof_(f));
    fclose_(f);
    f = fopen_(p, "rb");
    n = fread_(raw, 1, sizeof raw, f);
    CHECK(n == 30 && !memcmp(raw, "one\r\ntwo", 8));
    fclose_(f);
    f = fopen_(p, "r");
    n = fread_(raw, 1, 12, f);   /* "one\ntwo\rthree" is 13 chars: 12 read */
    CHECK(n == 12 && !memcmp(raw, "one\ntwo\rthre", 12));
    fclose_(f);

    /* binary seeking is exact */
    unsigned char pat[1000];
    for (int i = 0; i < 1000; i++)
        pat[i] = (unsigned char)(i * 7);
    write_raw("bin.dat", pat, sizeof pat);
    win_path(p, sizeof p, "bin.dat");
    f = fopen_(p, "rb");
    CHECK(f && ftell_(f) == 0);
    CHECK(fseek_(f, 500, 0) == 0 && ftell_(f) == 500);
    unsigned char buf4[4];
    CHECK(fread_(buf4, 1, 4, f) == 4 && !memcmp(buf4, pat + 500, 4) && ftell_(f) == 504);
    CHECK(fseek_(f, -10, 1) == 0 && ftell_(f) == 494);
    CHECK(fseeki64(f, -10, 2) == 0 && ftell_(f) == 990);
    CHECK(fread_(buf4, 1, 4, f) == 4 && !memcmp(buf4, pat + 990, 4));
    CHECK(fseeki64(f, 0x100000000LL, 0) == 0);   /* beyond 4 GiB: fine on sparse files */
    CHECK(((int64_t(CDECL *)(void *))R("_ftelli64"))(f) == 0x100000000LL);
    CHECK(fseek_(f, 0, 2) == 0 && ftell_(f) == 1000);
    CHECK(fread_(buf4, 1, 4, f) == 0 && feof_(f));
    CHECK(fseek_(f, 0, 0) == 0 && !feof_(f));
    CHECK(fread_(pat, 10, 100, f) == 100);
    CHECK(fseek_(f, 0, 7) == -1);
    fclose_(f);
    f = fopen_(p, "r+b");
    fseek_(f, 10, 0);
    CHECK(fwrite_("ZZ", 1, 2, f) == 2);
    fclose_(f);
    n = read_raw("bin.dat", raw, 14);
    CHECK(n == 14 && raw[10] == 'Z' && raw[11] == 'Z');

    /* failure: errno ENOENT, bad mode */
    win_path(p, sizeof p, "nope.txt");
    *errno_ptr() = 0;
    CHECK(fopen_(p, "rb") == NULL && *errno_ptr() == 2);
    CHECK(fopen_(p, "q") == NULL && *errno_ptr() == 22);
    int (CDECL *fopen_s_)(void **, const char *, const char *) = R("fopen_s");
    void *fp = (void *)1;
    CHECK(fopen_s_(&fp, p, "r") == 2 && fp == NULL);

    /* fgetws: three encodings */
    WCHAR *(CDECL *fgetws_)(WCHAR *, int, void *) = R("fgetws");
    WCHAR wl[64];
    /* ANSI text (cp1252): 0x80 is the euro sign, CRLF becomes LF */
    write_raw("ansi.txt", "A\xe9\x80\r\nB", 6);
    win_path(p, sizeof p, "ansi.txt");
    f = fopen_(p, "rt");
    CHECK(fgetws_(wl, 64, f) == wl);
    CHECK(wl[0] == 'A' && wl[1] == 0xe9 && wl[2] == 0x20ac && wl[3] == '\n' && wl[4] == 0);
    CHECK(fgetws_(wl, 64, f) == wl && wl[0] == 'B' && wl[1] == 0);
    CHECK(fgetws_(wl, 64, f) == NULL);
    fclose_(f);
    /* ccs=UNICODE with BOM */
    write_raw("u16.txt", "\xff\xfeH\0i\0\r\0\n\0!\0\x00\x20", 14);
    win_path(p, sizeof p, "u16.txt");
    WCHAR wmode[32], wpath[256];
    rl_utf82w("rt, ccs=UNICODE", wmode, 32);
    rl_utf82w(p, wpath, 256);
    f = wfopen(wpath, wmode);
    CHECK(f != NULL);
    CHECK(fgetws_(wl, 64, f) == wl && wl[0] == 'H' && wl[1] == 'i' && wl[2] == '\n' && wl[3] == 0);
    CHECK(fgetws_(wl, 64, f) == wl && wl[0] == '!' && wl[1] == 0x2000 && wl[2] == 0);
    CHECK(fgetws_(wl, 64, f) == NULL);
    fclose_(f);
    /* ccs=UNICODE without a BOM is still UTF-16LE; fgetws honours the buffer size */
    write_raw("u16nb.txt", "a\0b\0c\0d\0", 8);
    win_path(p, sizeof p, "u16nb.txt");
    rl_utf82w(p, wpath, 256);
    f = wfopen(wpath, wmode);
    CHECK(fgetws_(wl, 3, f) == wl && wl[0] == 'a' && wl[1] == 'b' && wl[2] == 0);
    CHECK(fgetws_(wl, 64, f) == wl && wl[0] == 'c' && wl[1] == 'd' && wl[2] == 0);
    fclose_(f);
    /* ccs=UTF-8 with BOM: 2, 3 and 4 byte sequences (the last as a surrogate pair) */
    write_raw("u8.txt", "\xef\xbb\xbfh\xc3\xa9llo \xe2\x82\xac \xf0\x9f\x98\x80\r\nx", 21);
    win_path(p, sizeof p, "u8.txt");
    rl_utf82w(p, wpath, 256);
    rl_utf82w("r, ccs=UTF-8", wmode, 32);
    f = wfopen(wpath, wmode);
    CHECK(f != NULL);
    CHECK(fgetws_(wl, 64, f) == wl);
    CHECK(wl[0] == 'h' && wl[1] == 0xe9 && wl[2] == 'l' && wl[4] == 'o' && wl[6] == 0x20ac &&
          wl[8] == 0xd83d && wl[9] == 0xde00 && wl[10] == '\n' && wl[11] == 0);
    CHECK(fgetws_(wl, 64, f) == wl && wl[0] == 'x');
    fclose_(f);
    /* a UTF-16 BOM overrides ccs=UTF-8 */
    win_path(p, sizeof p, "u16.txt");
    rl_utf82w(p, wpath, 256);
    f = wfopen(wpath, wmode);
    CHECK(fgetws_(wl, 64, f) == wl && wl[0] == 'H' && wl[1] == 'i');
    fclose_(f);

    /* writing with ccs writes the BOM and encodes */
    int (CDECL *fputws_)(const WCHAR *, void *) = R("fputws");
    win_path(p, sizeof p, "w8.txt");
    rl_utf82w(p, wpath, 256);
    rl_utf82w("w, ccs=UTF-8", wmode, 32);
    f = wfopen(wpath, wmode);
    fputws_(W("\u00e9\u20ac\U0001F600\n"), f);
    fclose_(f);
    n = read_raw("w8.txt", raw, sizeof raw);
    CHECK(n == 14 && !memcmp(raw, "\xef\xbb\xbf\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\r\n", 14));
    win_path(p, sizeof p, "w16.txt");
    rl_utf82w(p, wpath, 256);
    rl_utf82w("wt, ccs=UNICODE", wmode, 32);
    f = wfopen(wpath, wmode);
    fputws_(W("\u00e9\u20ac\n"), f);
    ((int (CDECL *)(void *, const WCHAR *, ...))R("fwprintf"))(f, W("%d"), 12);
    fclose_(f);
    n = read_raw("w16.txt", raw, sizeof raw);
    static const unsigned char want16[] = { 0xff, 0xfe, 0xe9, 0, 0xac, 0x20, '\r', 0, '\n', 0, '1', 0, '2', 0 };
    CHECK(n == sizeof want16 && !memcmp(raw, want16, sizeof want16));
    /* plain wide write to an ANSI text file narrows to cp1252 */
    win_path(p, sizeof p, "wansi.txt");
    f = fopen_(p, "w");
    fputws_(W("A\u00e9\u20ac\u4e2d\n"), f);
    fclose_(f);
    n = read_raw("wansi.txt", raw, sizeof raw);
    CHECK(n == 6 && !memcmp(raw, "A\xe9\x80?\r\n", 6));

    /* host-level removal and renames through the CRT */
    win_path(p, sizeof p, "t.txt");
    char p2[256];
    win_path(p2, sizeof p2, "t2.txt");
    int (CDECL *rename_)(const char *, const char *) = R("rename");
    *errno_ptr() = 0;
    CHECK(rename_(p, p2) == -1 && *errno_ptr() == 17);   /* target exists: EEXIST */
    win_path(p2, sizeof p2, "renamed.txt");
    CHECK(rename_(p, p2) == 0);
    CHECK(((int (CDECL *)(const char *))R("remove"))(p2) == 0);
    CHECK(((int (CDECL *)(const char *))R("remove"))(p2) == -1 && *errno_ptr() == 2);
    win_path(p, sizeof p, "sub");
    CHECK(((int (CDECL *)(const char *))R("_mkdir"))(p) == 0);
    CHECK(((int (CDECL *)(const char *))R("_mkdir"))(p) == -1 && *errno_ptr() == 17);
    CHECK(((int (CDECL *)(const char *))R("remove"))(p) == -1 && *errno_ptr() == 13);   /* dir: EACCES */
    CHECK(((int (CDECL *)(const char *))R("_rmdir"))(p) == 0);
    CHECK(((int (CDECL *)(const char *, int))R("_access"))(p, 0) == -1);

    /* stdout printf */
    fflush(stdout);
    int r = ((int (CDECL *)(const char *, ...))R("printf"))("printf from the crt: %d %s\n", 5, "ok");
    CHECK(r == 26);
    ((int (CDECL *)(void *))R("fflush"))(NULL);

    /* _getcwd returns a Windows path */
    char cwd[260];
    char *(CDECL *getcwd_)(char *, int) = R("_getcwd");
    CHECK(getcwd_(cwd, sizeof cwd) == cwd && cwd[1] == ':' && cwd[2] == '\\');
    CHECK(getcwd_(cwd, 2) == NULL && *errno_ptr() == 34);
    char *dyn = getcwd_(NULL, 0);
    CHECK(dyn && !strcmp(dyn, cwd));
    free(dyn);
    CHECK(((int (CDECL *)(const char *))R("_chdir"))("Z:\\tmp") == 0);
    CHECK(getcwd_(cwd, sizeof cwd) && !strcmp(cwd, "Z:\\tmp"));
    WCHAR wcwd[260];
    CHECK(((WCHAR *(CDECL *)(WCHAR *, int))R("_wgetcwd"))(wcwd, 260) == wcwd && !strcmp(narrow(wcwd), "Z:\\tmp"));
    CHECK(((int (CDECL *)(void))R("_getch"))() == 0 && ((int (CDECL *)(void))R("_kbhit"))() == 0);
}

typedef struct { int sec, min, hour, mday, mon, year, wday, yday, isdst; } mtm;

static void test_time(void)
{
    setenv("TZ", "UTC", 1);
    tzset();
    int64_t (CDECL *time64)(int64_t *) = R("_time64");
    mtm *(CDECL *gmtime64)(const int64_t *) = R("_gmtime64");
    mtm *(CDECL *localtime64)(const int64_t *) = R("_localtime64");
    int64_t (CDECL *mktime64)(mtm *) = R("_mktime64");
    _Static_assert(sizeof(mtm) == 36, "struct tm");

    int64_t t;
    int64_t r = time64(&t);
    CHECK(r == t && llabs(t - (int64_t)time(NULL)) <= 2);

    int64_t v = 0;
    mtm *tm = gmtime64(&v);
    CHECK(tm && tm->year == 70 && tm->mon == 0 && tm->mday == 1 && tm->wday == 4 && tm->yday == 0 && tm->hour == 0 && tm->isdst == 0);
    v = 1000000000;
    tm = gmtime64(&v);
    CHECK(tm->year == 101 && tm->mon == 8 && tm->mday == 9 && tm->hour == 1 && tm->min == 46 && tm->sec == 40 && tm->wday == 0 && tm->yday == 251);
    v = 4102444800LL;   /* 2100-01-01: past the 32-bit time_t range */
    tm = gmtime64(&v);
    CHECK(tm->year == 200 && tm->mon == 0 && tm->mday == 1 && tm->wday == 5);
    v = 951782400LL;    /* 2000-02-29 */
    tm = gmtime64(&v);
    CHECK(tm->mon == 1 && tm->mday == 29 && tm->yday == 59);
    v = 32535215999LL;
    tm = gmtime64(&v);
    CHECK(tm && tm->year == 1100 && tm->mon == 11 && tm->mday == 31);
    v = 32535216000LL;
    *errno_ptr() = 0;
    CHECK(gmtime64(&v) == NULL && *errno_ptr() == 22);
    v = -1;
    CHECK(gmtime64(&v) == NULL && *errno_ptr() == 22);
    CHECK(localtime64(&v) == NULL);
    v = 86400 * 365;
    mtm *a = gmtime64(&v), *b = localtime64(&v);
    CHECK(a == b && b->year == 71);   /* one static per-thread struct */

    mtm m = { 0, 0, 0, 32, 0, 100, 0, 0, -1 };   /* Jan 32 2000 */
    CHECK(mktime64(&m) == 949363200LL);
    CHECK(m.mon == 1 && m.mday == 1 && m.wday == 2 && m.yday == 31 && m.year == 100);
    mtm m2 = { 75, 59, 23, 31, 11, 99, 0, 0, 0 };   /* 23:59:75 on 31 Dec 1999 */
    CHECK(mktime64(&m2) == 946684800LL + 15);
    CHECK(m2.year == 100 && m2.mon == 0 && m2.mday == 1 && m2.hour == 0 && m2.min == 0 && m2.sec == 15);
    mtm m3 = { 0, 0, 0, 1, 14, 100, 0, 0, -1 };     /* month 14: March 2001 */
    CHECK(mktime64(&m3) == 983404800LL && m3.year == 101 && m3.mon == 2);
    mtm m4 = { 0, 0, 0, 1, 0, 60, 0, 0, -1 };       /* 1960: before the epoch */
    CHECK(mktime64(&m4) == -1);

    /* a fixed-offset time zone */
    setenv("TZ", "EST5", 1);
    tzset();
    v = 3600 * 10;
    tm = localtime64(&v);
    CHECK(tm->hour == 5 && tm->mday == 1 && tm->isdst == 0);
    mtm m5 = { 0, 0, 5, 1, 0, 70, 0, 0, -1 };
    CHECK(mktime64(&m5) == 3600 * 10);
    setenv("TZ", "UTC", 1);
    tzset();

    CHECK(((double (CDECL *)(int64_t, int64_t))R("_difftime64"))(10, 3) == 7.0);
    CHECK(((double (CDECL *)(int64_t, int64_t))R("_difftime64"))(3, 10) == -7.0);
    char d[16], tt[16];
    ((char *(CDECL *)(char *))R("_strdate"))(d);
    ((char *(CDECL *)(char *))R("_strtime"))(tt);
    CHECK(strlen(d) == 8 && d[2] == '/' && d[5] == '/' && isdigit((unsigned char)d[0]) && isdigit((unsigned char)d[7]));
    CHECK(strlen(tt) == 8 && tt[2] == ':' && tt[5] == ':' && isdigit((unsigned char)tt[0]));
    WCHAR wd[16], wt[16];
    ((WCHAR *(CDECL *)(WCHAR *))R("_wstrdate"))(wd);
    ((WCHAR *(CDECL *)(WCHAR *))R("_wstrtime"))(wt);
    CHECK(rl_wcslen(wd) == 8 && wd[2] == '/' && rl_wcslen(wt) == 8 && wt[2] == ':');
    CHECK(((long (CDECL *)(void))R("clock"))() >= 0);
}

/* ---- std::string ---- */

typedef struct {
    uint32_t alloc;
    union { char buf[16]; char *ptr; } bx;
    uint32_t size, res;
} S;

#define STR_T "?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@"
typedef S *(THISCALL *ctor_default_fn)(S *);
typedef S *(THISCALL *ctor_cstr_fn)(S *, const char *);
typedef S *(THISCALL *ctor_copy_fn)(S *, const S *);
typedef void (THISCALL *dtor_fn)(S *);
typedef S *(THISCALL *assign_fn)(S *, const S *);
typedef S *(THISCALL *append_str_fn)(S *, const S *);
typedef S *(THISCALL *append_cstr_fn)(S *, const char *);
typedef size_t (THISCALL *find_fn)(const S *, const char *, size_t);
typedef S *(THISCALL *substr_fn)(const S *, S *, size_t, size_t);

static const char *sdata(const S *s) { return s->res >= 16 ? s->bx.ptr : s->bx.buf; }
static int sinline(const S *s) { return sdata(s) == s->bx.buf; }

static void test_string(void)
{
    ctor_default_fn ctor0 = P("??0" STR_T "QAE@XZ");
    ctor_cstr_fn ctorc = P("??0" STR_T "QAE@PBD@Z");
    ctor_copy_fn ctorcopy = P("??0" STR_T "QAE@ABV01@@Z");
    dtor_fn dtor = P("??1" STR_T "QAE@XZ");
    assign_fn assign = P("??4" STR_T "QAEAAV01@ABV01@@Z");
    append_str_fn pluseq = P("??Y" STR_T "QAEAAV01@ABV01@@Z");
    append_cstr_fn pluseqc = P("??Y" STR_T "QAEAAV01@PBD@Z");
    append_cstr_fn append = P("?append@" STR_T "QAEAAV12@PBD@Z");
    find_fn find = P("?find@" STR_T "QBEIPBDI@Z");
    substr_fn substr = P("?substr@" STR_T "QBE?AV12@II@Z");
    uint8_t (CDECL *op_eq)(const S *, const S *) = P("??$?8DU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA_NABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@0@Z");
    uint8_t (CDECL *op_ne_c)(const S *, const char *) = P("??$?9DU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA_NABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@PBD@Z");
    S *(CDECL *plus_ss)(S *, const S *, const S *) = P("??$?HDU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@ABV10@0@Z");
    S *(CDECL *plus_sc)(S *, const S *, const char *) = P("??$?HDU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@ABV10@PBD@Z");
    S *(CDECL *plus_cs)(S *, const char *, const S *) = P("??$?HDU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@PBDABV10@@Z");

    S s;
    memset(&s, 0xcc, sizeof s);
    CHECK(ctor0(&s) == &s);
    CHECK(s.size == 0 && s.res == 15 && s.bx.buf[0] == 0 && sinline(&s));

    /* the small-string boundary: 15 chars inline, 16 on the heap */
    S a, b, c;
    memset(&a, 0xcc, sizeof a);
    ctorc(&a, "123456789012345");
    CHECK(a.size == 15 && a.res == 15 && sinline(&a) && !strcmp(sdata(&a), "123456789012345"));
    ctorc(&b, "1234567890123456");
    CHECK(b.size == 16 && b.res >= 16 && !sinline(&b) && !strcmp(sdata(&b), "1234567890123456"));
    CHECK(b.res == 31);
    ctorc(&c, "");
    CHECK(c.size == 0 && c.res == 15 && c.bx.buf[0] == 0);

    /* growing across the boundary keeps the contents; capacity grows geometrically */
    CHECK(append(&a, "6") == &a);
    CHECK(a.size == 16 && a.res >= 16 && !sinline(&a) && !strcmp(sdata(&a), "1234567890123456"));
    CHECK(op_eq(&a, &b) == 1);
    uint32_t cap = b.res;
    int regrows = 0;
    for (int i = 0; i < 200; i++) {
        uint32_t before = b.res;
        append(&b, "xy");
        if (b.res != before)
            regrows++;
        CHECK(b.size == (uint32_t)(16 + 2 * (i + 1)) && sdata(&b)[b.size] == 0);
    }
    CHECK(regrows > 0 && regrows < 12 && b.res >= b.size && b.res > cap);
    CHECK(!strncmp(sdata(&b), "1234567890123456xyxy", 20));

    /* copy constructor and assignment */
    S d;
    CHECK(ctorcopy(&d, &b) == &d);
    CHECK(d.size == b.size && sdata(&d) != sdata(&b) && !strcmp(sdata(&d), sdata(&b)));
    S small;
    ctorc(&small, "tiny");
    CHECK(assign(&d, &small) == &d);
    CHECK(d.size == 4 && !strcmp(sdata(&d), "tiny") && d.res >= 16);   /* keeps its buffer */
    CHECK(assign(&d, &d) == &d && !strcmp(sdata(&d), "tiny"));
    CHECK(assign(&small, &b) == &small);
    CHECK(small.size == b.size && op_eq(&small, &b));
    S e;
    ctorcopy(&e, &c);
    CHECK(e.size == 0 && sinline(&e));

    /* += */
    S t;
    ctorc(&t, "abc");
    CHECK(pluseqc(&t, "def") == &t && !strcmp(sdata(&t), "abcdef"));
    CHECK(pluseq(&t, &t) == &t && !strcmp(sdata(&t), "abcdefabcdef") && t.size == 12);   /* self append */
    CHECK(pluseq(&t, &t) == &t && t.size == 24 && !strcmp(sdata(&t), "abcdefabcdefabcdefabcdef"));
    CHECK(append(&t, sdata(&t)) == &t && t.size == 48);                                   /* c_str() of itself */
    CHECK(!strncmp(sdata(&t) + 24, "abcdefabcdefabcdefabcdef", 24) && sdata(&t)[48] == 0);
    CHECK(pluseqc(&t, "") == &t && t.size == 48);

    /* find */
    S f;
    ctorc(&f, "hello world, hello");
    CHECK(find(&f, "hello", 0) == 0);
    CHECK(find(&f, "hello", 1) == 13);
    CHECK(find(&f, "world", 0) == 6);
    CHECK(find(&f, "xyz", 0) == (size_t)-1);
    CHECK(find(&f, "", 5) == 5);
    CHECK(find(&f, "", 18) == 18);
    CHECK(find(&f, "", 19) == (size_t)-1);
    CHECK(find(&f, "hello", 14) == (size_t)-1);
    CHECK(find(&f, "d", 100) == (size_t)-1);
    CHECK(find(&f, "hello, hello world", 0) == (size_t)-1);
    CHECK(find(&f, "hello", 13) == 13);
    CHECK(find(&c, "a", 0) == (size_t)-1);

    /* substr: hidden result pointer, npos, bounds */
    S r;
    memset(&r, 0xcc, sizeof r);
    CHECK(substr(&f, &r, 6, 5) == &r && r.size == 5 && !strcmp(sdata(&r), "world"));
    dtor(&r);
    CHECK(substr(&f, &r, 13, (size_t)-1) == &r && r.size == 5 && !strcmp(sdata(&r), "hello"));
    dtor(&r);
    CHECK(substr(&f, &r, 0, 1000) == &r && r.size == 18 && r.res >= 18 && !strcmp(sdata(&r), "hello world, hello"));
    dtor(&r);
    CHECK(substr(&f, &r, 18, 5) == &r && r.size == 0 && sinline(&r));   /* pos == size: empty */
    dtor(&r);
    CHECK(substr(&f, &r, 3, 0) == &r && r.size == 0);
    dtor(&r);

    /* comparisons */
    S x, y;
    ctorc(&x, "same");
    ctorc(&y, "same");
    CHECK(op_eq(&x, &y) == 1);
    append(&y, "!");
    CHECK(op_eq(&x, &y) == 0);
    CHECK(op_ne_c(&x, "same") == 0 && op_ne_c(&x, "other") == 1 && op_ne_c(&x, "sam") == 1 && op_ne_c(&x, "same!") == 1);
    CHECK(op_ne_c(&c, "") == 0 && op_ne_c(&c, "a") == 1);

    /* operator+ */
    S sum;
    memset(&sum, 0xcc, sizeof sum);
    CHECK(plus_ss(&sum, &x, &y) == &sum && !strcmp(sdata(&sum), "samesame!") && sum.size == 9);
    dtor(&sum);
    CHECK(plus_sc(&sum, &x, "-suffix-more-than-fifteen-chars") == &sum && !strcmp(sdata(&sum), "same-suffix-more-than-fifteen-chars"));
    CHECK(sum.size == 35 && sum.res >= 35 && !sinline(&sum));
    dtor(&sum);
    CHECK(plus_cs(&sum, "prefix:", &x) == &sum && !strcmp(sdata(&sum), "prefix:same") && sinline(&sum));
    dtor(&sum);
    CHECK(plus_cs(&sum, "", &c) == &sum && sum.size == 0);
    dtor(&sum);
    /* exactly 15 and 16 characters from concatenation */
    S p8, q8;
    ctorc(&p8, "12345678");
    ctorc(&q8, "1234567");
    plus_ss(&sum, &p8, &q8);
    CHECK(sum.size == 15 && sinline(&sum) && sum.res == 15);
    dtor(&sum);
    append(&q8, "8");
    plus_ss(&sum, &p8, &q8);
    CHECK(sum.size == 16 && !sinline(&sum) && !strcmp(sdata(&sum), "1234567812345678"));
    dtor(&sum);

    /* destructor returns the object to an empty small string */
    dtor(&b);
    CHECK(b.size == 0 && b.res == 15 && b.bx.buf[0] == 0);
    dtor(&b);   /* a second destruction is harmless */
    dtor(&a); dtor(&c); dtor(&d); dtor(&e); dtor(&small); dtor(&t); dtor(&f); dtor(&x); dtor(&y); dtor(&p8); dtor(&q8);
    dtor(&s);
}

/* ---- the manifest: every crt row of docs/imports.tsv resolves ---- */

extern const struct rl_export __start_rl_exports[];
extern const struct rl_export __stop_rl_exports[];

/* A name exported twice would silently shadow one implementation. */
static void test_duplicate_exports(void)
{
    int dups = 0;
    for (const struct rl_export *a = __start_rl_exports; a < __stop_rl_exports; a++)
        for (const struct rl_export *b = a + 1; b < __stop_rl_exports; b++)
            if (a->name && b->name && !strcmp(a->dll, b->dll) && !strcmp(a->name, b->name)) {
                printf("FAIL duplicate export %s!%s\n", a->dll, a->name);
                dups++;
            }
    CHECK(dups == 0);
}

static void test_imports(void)
{
    test_duplicate_exports();
    FILE *f = fopen("docs/imports.tsv", "r");
    if (!f)
        f = fopen("/work/docs/imports.tsv", "r");
    CHECK(f != NULL);
    if (!f)
        return;
    char line[2048];
    int rows = 0, missing = 0;
    while (fgets(line, sizeof line, f)) {
        char *dll = strtok(line, "\t"), *name = strtok(NULL, "\t"), *by = strtok(NULL, "\t"), *pkg = strtok(NULL, "\t\r\n");
        if (!dll || !name || !by || !pkg || strcmp(pkg, "crt"))
            continue;
        rows++;
        if (!rl_builtin_lookup(dll, name, 0)) {
            printf("FAIL unimplemented crt import %s!%s\n", dll, name);
            missing++;
        }
    }
    fclose(f);
    printf("imports.tsv: %d crt rows, %d missing\n", rows, missing);
    CHECK(rows > 100 && missing == 0);
}

int main(void)
{
    snprintf(rl_game_root, sizeof rl_game_root, "/game");
    rl_thread_attach();
    snprintf(tmpdir, sizeof tmpdir, "/tmp/crt_test_XXXXXX");
    if (!mkdtemp(tmpdir)) {
        perror("mkdtemp");
        return 1;
    }
    setvbuf(stdout, NULL, _IONBF, 0);

    test_imports();
    test_printf();
    test_scanf();
    test_numbers();
    test_strings();
    test_startup();
    test_exit();
    test_fpu_control();
    test_ci();
    test_math();
    test_misc();
    test_stat();
    test_files();
    test_time();
    test_string();

    char cmd[128];
    snprintf(cmd, sizeof cmd, "rm -rf %s", tmpdir);
    if (system(cmd)) {}
    printf("%d checks, %d failures\n", checks, failures);
    printf("%s\n", failures ? "crt FAILED" : "crt ok");
    return failures != 0;
}
