/* Unit tests for the k32nls package (src/k32_nls.c, src/k32_info.c). */
#include "rl.h"
#include "k32nls.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Normally provided by main.c. */
LPWSTR rl_cmdline_w;
LPSTR rl_cmdline_a;
int rl_argc;
char **rl_argv_host;

static int failures, checks;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_INT(a, b) do { long long a_ = (a), b_ = (b); checks++; if (a_ != b_) { failures++; \
    printf("FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)
#define CHECK_STR(a, b) do { const char *a_ = (a), *b_ = (b); checks++; if (strcmp(a_, b_)) { failures++; \
    printf("FAIL %s:%d: %s == \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static void *api(const char *name)
{
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", name, 0);
    if (!e) {
        printf("FAIL: kernel32!%s is not exported\n", name);
        failures++;
        exit(1);
    }
    return e->addr;
}
#define API(ret, name, ...) \
    typedef ret (WINAPI *name##_t)(__VA_ARGS__); name##_t name = (name##_t)api(#name)

static WCHAR *w(const char *s)   /* ASCII to a static-ish wide string */
{
    static WCHAR bufs[8][512];
    static int k;
    WCHAR *b = bufs[k++ & 7];
    int i = 0;
    for (; s[i]; i++)
        b[i] = (unsigned char)s[i];
    b[i] = 0;
    return b;
}

static const char *a(const WCHAR *s)   /* wide to ASCII for messages */
{
    static char bufs[8][512];
    static int k;
    char *b = bufs[k++ & 7];
    int i = 0;
    for (; s[i] && i < 511; i++)
        b[i] = s[i] < 0x80 ? (char)s[i] : '#';
    b[i] = 0;
    return b;
}

#define LASTERR() ((int)rl_get_last_error())
#define CLEAR() rl_set_last_error(0)

static const WCHAR *wcsch(const WCHAR *s, WCHAR c)
{
    for (; *s; s++)
        if (*s == c)
            return s;
    return NULL;
}

static int enum_calls;
static char enum_first[16];

static BOOL CALLBACK enum_cb(LPSTR s)
{
    enum_calls++;
    strncpy(enum_first, s, 15);
    return TRUE;
}

static void test_exports_from_tsv(void)
{
    FILE *f = fopen("docs/imports.tsv", "r");
    char line[1024];
    int rows = 0, missing = 0;
    CHECK(f != NULL);
    while (f && fgets(line, sizeof line, f)) {
        char *tok[4];
        char *p = line;
        for (int i = 0; i < 4; i++) {
            tok[i] = p;
            p = p ? strpbrk(p, "\t\n") : NULL;
            if (p)
                *p++ = 0;
        }
        if (!tok[3] || strcmp(tok[3], "k32nls"))
            continue;
        rows++;
        if (!rl_builtin_lookup(tok[0], tok[1], 0)) {
            printf("FAIL: %s!%s (k32nls) is not implemented\n", tok[0], tok[1]);
            missing++;
        }
    }
    if (f)
        fclose(f);
    printf("imports.tsv: %d k32nls rows, %d missing\n", rows, missing);
    CHECK(rows > 30);
    CHECK_INT(missing, 0);
    static const char *const extra[] = {
        "GetUserDefaultLangID", "GetSystemDefaultLangID", "GetSystemDefaultLCID", "GetThreadLocale",
        "SetThreadLocale", "GetUserDefaultUILanguage", "IsDBCSLeadByte", "lstrlenA", "lstrlenW",
        "lstrcpyA", "lstrcpyW", "lstrcpynA", "lstrcpynW", "lstrcmpA", "lstrcmpW", "lstrcmpiA",
        "lstrcmpiW", "lstrcatA", "lstrcatW", "GetEnvironmentVariableW", "SetEnvironmentVariableW",
        "ExpandEnvironmentStringsA", "ExpandEnvironmentStringsW", "GetStartupInfoW", "VerifyVersionInfoW",
        "GetNativeSystemInfo", "GetSystemDefaultUILanguage", "GetNumberFormatA", "GetNumberFormatW",
        "GetCurrencyFormatA", "GlobalFindAtomW", "GlobalGetAtomNameW", "GlobalDeleteAtom",
        "GlobalMemoryStatusEx", "DebugBreak", "FatalAppExitA", "GetStringTypeExA", NULL };
    for (int i = 0; extra[i]; i++)
        CHECK(rl_builtin_lookup("kernel32.dll", extra[i], 0) != NULL);
}

static void test_multibyte(void)
{
    API(int, MultiByteToWideChar, UINT, DWORD, LPCSTR, int, LPWSTR, int);
    API(int, WideCharToMultiByte, UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
    WCHAR wb[64];
    char ab[64];
    BOOL used;

    CHECK_INT(MultiByteToWideChar(0, 0, "abc", -1, NULL, 0), 4);
    CHECK_INT(MultiByteToWideChar(0, 0, "abc", 3, NULL, 0), 3);
    CHECK_INT(MultiByteToWideChar(0, 0, "abc", -1, wb, 64), 4);
    CHECK_STR(a(wb), "abc");
    CHECK_INT(wb[3], 0);
    /* an explicit length does not add a terminator */
    memset(wb, 0x55, sizeof wb);
    CHECK_INT(MultiByteToWideChar(0, 0, "abcdef", 3, wb, 64), 3);
    CHECK_INT(wb[3], 0x5555);
    /* too small */
    CLEAR();
    CHECK_INT(MultiByteToWideChar(0, 0, "abcdef", -1, wb, 3), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    /* 1252 specials */
    CHECK_INT(MultiByteToWideChar(1252, 0, "\x80\xe9", 2, wb, 64), 2);
    CHECK_INT(wb[0], 0x20ac);
    CHECK_INT(wb[1], 0xe9);
    CHECK_INT(MultiByteToWideChar(437, 0, "\x82\xc9", 2, wb, 64), 2);
    CHECK_INT(wb[0], 0xe9);
    CHECK_INT(wb[1], 0x2554);
    CHECK_INT(MultiByteToWideChar(1 /*OEM*/, 0, "\x82", 1, wb, 64), 1);
    CHECK_INT(wb[0], 0xe9);
    CHECK_INT(MultiByteToWideChar(20127, 0, "A", 1, wb, 64), 1);
    /* UTF-8: e-acute, euro, U+1F600 (surrogate pair) */
    CHECK_INT(MultiByteToWideChar(65001, 0, "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80", -1, NULL, 0), 5);
    CHECK_INT(MultiByteToWideChar(65001, 0, "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80", -1, wb, 64), 5);
    CHECK_INT(wb[0], 0xe9);
    CHECK_INT(wb[1], 0x20ac);
    CHECK_INT(wb[2], 0xd83d);
    CHECK_INT(wb[3], 0xde00);
    CHECK_INT(wb[4], 0);
    /* invalid UTF-8: replacement char, or failure with MB_ERR_INVALID_CHARS */
    CHECK_INT(MultiByteToWideChar(65001, 0, "a\xffz", 3, wb, 64), 3);
    CHECK_INT(wb[1], 0xfffd);
    CHECK_INT(MultiByteToWideChar(65001, 0xc0 /* overlong C0 80 */ & 0, "\xc0\x80", 2, wb, 64), 2);
    CLEAR();
    CHECK_INT(MultiByteToWideChar(65001, 8, "a\xff", 2, wb, 64), 0);
    CHECK_INT(LASTERR(), ERROR_NO_UNICODE_TRANSLATION);
    CLEAR();
    CHECK_INT(MultiByteToWideChar(65001, 1, "a", 1, wb, 64), 0);   /* flags not allowed for UTF-8 */
    CHECK_INT(LASTERR(), ERROR_INVALID_FLAGS);
    /* parameters */
    CLEAR();
    CHECK_INT(MultiByteToWideChar(65000, 0, "a", 1, wb, 64), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CLEAR();
    CHECK_INT(MultiByteToWideChar(0, 0, NULL, 1, wb, 64), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CLEAR();
    CHECK_INT(MultiByteToWideChar(0, 0, "a", 0, wb, 64), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CHECK_INT(MultiByteToWideChar(0, 0, "", -1, wb, 64), 1);

    /* WideCharToMultiByte */
    WCHAR euro[] = { 'a', 0x20ac, 0xe9, 0x4e2d, 0 };
    CHECK_INT(WideCharToMultiByte(0, 0, euro, -1, NULL, 0, NULL, NULL), 5);
    CHECK_INT(WideCharToMultiByte(0, 0, euro, -1, ab, 64, NULL, &used), 5);
    CHECK((unsigned char)ab[1] == 0x80 && (unsigned char)ab[2] == 0xe9 && ab[3] == '?' && ab[4] == 0);
    CHECK_INT(used, TRUE);
    CHECK_INT(WideCharToMultiByte(1252, 0, euro, 3, ab, 64, "_", &used), 3);
    CHECK_INT(used, FALSE);
    CHECK_INT(WideCharToMultiByte(1252, 0, euro, 4, ab, 64, "_", &used), 4);
    CHECK(ab[3] == '_' && used == TRUE);
    CHECK_INT(WideCharToMultiByte(437, 0, w("a"), 1, ab, 64, NULL, NULL), 1);
    WCHAR box[] = { 0x2554, 0xe9, 0 };
    CHECK_INT(WideCharToMultiByte(437, 0, box, 2, ab, 64, NULL, NULL), 2);
    CHECK((unsigned char)ab[0] == 0xc9 && (unsigned char)ab[1] == 0x82);
    CHECK_INT(WideCharToMultiByte(65001, 0, euro, -1, NULL, 0, NULL, NULL), 1 + 3 + 2 + 3 + 1);
    CHECK_INT(WideCharToMultiByte(65001, 0, euro, -1, ab, 64, NULL, NULL), 10);
    CHECK_STR(ab, "a\xe2\x82\xac\xc3\xa9\xe4\xb8\xad");
    WCHAR pair[] = { 0xd83d, 0xde00, 0 };
    CHECK_INT(WideCharToMultiByte(65001, 0, pair, 2, ab, 64, NULL, NULL), 4);
    CHECK((unsigned char)ab[0] == 0xf0 && (unsigned char)ab[3] == 0x80);
    WCHAR lone[] = { 0xd800, 0 };
    CHECK_INT(WideCharToMultiByte(65001, 0, lone, 1, ab, 64, NULL, NULL), 3);   /* U+FFFD */
    CLEAR();
    CHECK_INT(WideCharToMultiByte(65001, 0, euro, -1, ab, 64, "?", NULL), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CLEAR();
    CHECK_INT(WideCharToMultiByte(0, 0, euro, -1, ab, 2, NULL, NULL), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    CLEAR();
    CHECK_INT(WideCharToMultiByte(65000, 0, euro, -1, ab, 64, NULL, NULL), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
}

static void test_cpinfo(void)
{
    API(UINT, GetACP, void);
    API(UINT, GetOEMCP, void);
    API(BOOL, IsValidCodePage, UINT);
    API(BOOL, GetCPInfo, UINT, LPCPINFO);
    API(BOOL, IsDBCSLeadByte, BYTE);
    CPINFO ci;
    CHECK_INT(GetACP(), 1252);
    CHECK_INT(GetOEMCP(), 437);
    CHECK(IsValidCodePage(1252) && IsValidCodePage(437) && IsValidCodePage(20127) && IsValidCodePage(65001));
    CHECK(!IsValidCodePage(65000) && !IsValidCodePage(932) && !IsValidCodePage(12345));
    CHECK(GetCPInfo(1252, &ci));
    CHECK_INT(ci.MaxCharSize, 1);
    CHECK_INT(ci.DefaultChar[0], '?');
    CHECK_INT(ci.LeadByte[0], 0);
    CHECK(GetCPInfo(0, &ci) && ci.MaxCharSize == 1);
    CHECK(GetCPInfo(65001, &ci) && ci.MaxCharSize == 4);
    CLEAR();
    CHECK(!GetCPInfo(65000, &ci));
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CHECK(!IsDBCSLeadByte(0x81));
}

static void test_compare(void)
{
    API(int, CompareStringA, LCID, DWORD, LPCSTR, int, LPCSTR, int);
    API(int, CompareStringW, LCID, DWORD, LPCWSTR, int, LPCWSTR, int);
    API(int, lstrcmpA, LPCSTR, LPCSTR);
    API(int, lstrcmpiA, LPCSTR, LPCSTR);
    API(int, lstrcmpW, LPCWSTR, LPCWSTR);
    API(int, lstrcmpiW, LPCWSTR, LPCWSTR);

    CHECK_INT(CompareStringA(0x409, 0, "abc", -1, "abc", -1), 2);
    CHECK_INT(CompareStringA(0x409, 0, "abc", -1, "abd", -1), 1);
    CHECK_INT(CompareStringA(0x409, 0, "abd", -1, "abc", -1), 3);
    CHECK_INT(CompareStringA(0x409, 0, "abc", -1, "abcd", -1), 1);
    CHECK_INT(CompareStringA(0x409, 0, "abcd", -1, "abc", -1), 3);
    CHECK_INT(CompareStringA(0x409, 0, "", -1, "", -1), 2);
    CHECK_INT(CompareStringA(0x409, 1, "HeLLo", -1, "hello", -1), 2);
    CHECK_INT(CompareStringA(0x409, 0, "HeLLo", -1, "hello", -1), 3);   /* lower case sorts first */
    CHECK_INT(CompareStringA(0x409, 0, "a", -1, "B", -1), 1);           /* case-insensitive primary */
    CHECK_INT(CompareStringA(0x409, 0, "abcdef", 3, "abcxyz", 3), 2);   /* explicit lengths */
    CHECK_INT(CompareStringA(0x409, 0, "abc", 2, "abc", 3), 1);
    CHECK_INT(CompareStringA(0x409, 0, "a1", -1, "ab", -1), 1);         /* digits before letters */
    CHECK_INT(CompareStringA(0x409, 0, "a_", -1, "a1", -1), 1);         /* symbols before digits */
    CHECK_INT(CompareStringA(0x409, 1, "\xc9", -1, "\xe9", -1), 2);     /* E-acute vs e-acute */
    CHECK_INT(CompareStringA(0x409, 4, "a-b", -1, "ab", -1), 2);        /* NORM_IGNORESYMBOLS */
    CHECK_INT(CompareStringW(0x409, 1, w("ABC"), -1, w("abc"), -1), 2);
    CHECK_INT(CompareStringW(0x409, 0, w("abc"), 3, w("abcd"), 4), 1);
    CLEAR();
    CHECK_INT(CompareStringA(0x409, 0, NULL, -1, "a", -1), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CLEAR();
    CHECK_INT(CompareStringW(0x409, 0x80000000u, w("a"), -1, w("a"), -1), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_FLAGS);

    CHECK_INT(lstrcmpA("a", "b"), -1);
    CHECK_INT(lstrcmpA("b", "a"), 1);
    CHECK_INT(lstrcmpA("a", "a"), 0);
    CHECK_INT(lstrcmpA("a", "A"), -1);
    CHECK_INT(lstrcmpiA("a", "A"), 0);
    CHECK_INT(lstrcmpW(w("a"), w("b")), -1);
    CHECK_INT(lstrcmpiW(w("Rune"), w("rUNE")), 0);
    CHECK_INT(lstrcmpA(NULL, NULL), 0);
    CHECK_INT(lstrcmpA(NULL, "a"), -1);
}

static void test_lcmap(void)
{
    API(int, LCMapStringA, LCID, DWORD, LPCSTR, int, LPSTR, int);
    API(int, LCMapStringW, LCID, DWORD, LPCWSTR, int, LPWSTR, int);
    char ab[64], k1[64], k2[64];
    WCHAR wb[64];

    CHECK_INT(LCMapStringA(0x409, 0x200, "Hello", -1, NULL, 0), 6);
    CHECK_INT(LCMapStringA(0x409, 0x200, "Hello", -1, ab, 64), 6);
    CHECK_STR(ab, "HELLO");
    CHECK_INT(LCMapStringA(0x409, 0x100, "Hello \xc9", 7, ab, 64), 7);
    CHECK(!memcmp(ab, "hello \xe9", 7));
    CHECK_INT(LCMapStringA(0x409, 0x200, "x\xff", 2, ab, 64), 2);   /* y-diaeresis -> U+0178 -> 0x9F */
    CHECK((unsigned char)ab[1] == 0x9f);
    CLEAR();
    CHECK_INT(LCMapStringA(0x409, 0x200, "Hello", -1, ab, 3), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    CHECK_INT(LCMapStringW(0x409, 0x100, w("MiXeD"), -1, wb, 64), 6);
    CHECK_STR(a(wb), "mixed");
    CHECK_INT(LCMapStringW(0x409, 0x200, w("MiXeD"), 5, wb, 64), 5);
    CHECK(wb[0] == 'M' && wb[1] == 'I' && wb[4] == 'D');
    CHECK_INT(LCMapStringW(0x409, 0x200, w("\xe9"), 1, wb, 64), 1);
    CHECK_INT(wb[0], 0xc9);
    /* in place */
    WCHAR inplace[] = { 'a', 'b', 'c', 0 };
    CHECK_INT(LCMapStringW(0x409, 0x200, inplace, -1, inplace, 4), 4);
    CHECK_STR(a(inplace), "ABC");
    /* plain copy */
    CHECK_INT(LCMapStringA(0x409, 0x1000000 /* linguistic casing only */, "Abc", -1, ab, 64), 4);
    CHECK_STR(ab, "Abc");
    CLEAR();
    CHECK_INT(LCMapStringA(0x409, 0x300, "Abc", -1, ab, 64), 0);   /* upper | lower */
    CHECK_INT(LASTERR(), ERROR_INVALID_FLAGS);
    CLEAR();
    CHECK_INT(LCMapStringA(0x409, 0x200, NULL, -1, ab, 64), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);

    /* sort keys order like CompareString and are strcmp-able */
    int n1 = LCMapStringA(0x409, 0x400, "apple", -1, NULL, 0);
    CHECK(n1 > 5);
    CHECK_INT(LCMapStringA(0x409, 0x400, "apple", -1, k1, 64), n1);
    CHECK_INT(LCMapStringA(0x409, 0x400, "Banana", -1, k2, 64), LCMapStringA(0x409, 0x400, "Banana", -1, NULL, 0));
    CHECK(strcmp(k1, k2) < 0);
    LCMapStringA(0x409, 0x400, "apple", -1, k1, 64);
    LCMapStringA(0x409, 0x400, "Apple", -1, k2, 64);
    CHECK(strcmp(k1, k2) < 0);                                    /* a < A on ties */
    LCMapStringA(0x409, 0x400 | 1, "apple", -1, k1, 64);
    LCMapStringA(0x409, 0x400 | 1, "APPLE", -1, k2, 64);
    CHECK(strcmp(k1, k2) == 0);                                   /* NORM_IGNORECASE */
    LCMapStringA(0x409, 0x400, "app", -1, k1, 64);
    LCMapStringA(0x409, 0x400, "apple", -1, k2, 64);
    CHECK(strcmp(k1, k2) < 0);
    CLEAR();
    CHECK_INT(LCMapStringA(0x409, 0x400, "apple", -1, k1, 4), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
}

static void test_stringtype(void)
{
    API(BOOL, GetStringTypeA, LCID, DWORD, LPCSTR, int, LPWORD);
    API(BOOL, GetStringTypeW, DWORD, LPCWSTR, int, LPWORD);
    WORD t[16];
    CHECK(GetStringTypeA(0x409, 1, "Gg1 .\t\n\x01", 8, t));
    CHECK_INT(t[0], 0x101);
    CHECK_INT(t[1], 0x102);
    CHECK_INT(t[2], 0x84);
    CHECK_INT(t[3], 0x48);
    CHECK_INT(t[4], 0x10);
    CHECK_INT(t[5], 0x68);
    CHECK_INT(t[6], 0x28);
    CHECK_INT(t[7], 0x20);
    CHECK(GetStringTypeA(0x409, 1, "fFgG", 4, t));
    CHECK(t[0] == (0x102 | 0x80) && t[1] == (0x101 | 0x80) && t[2] == 0x102 && t[3] == 0x101);
    CHECK(GetStringTypeA(0x409, 1, "\xe9\xc9", -1, t));
    CHECK_INT(t[0], 0x102);
    CHECK_INT(t[1], 0x101);
    CHECK_INT(t[2], 0x20);                       /* the terminator is classified too */
    WCHAR u[] = { 0x20ac, 0x416, 0x4e2d, 0 };
    CHECK(GetStringTypeW(1, u, 3, t));
    CHECK_INT(t[0], 0x200);
    CHECK_INT(t[1], 0x101);
    CHECK_INT(t[2], 0x100);
    CHECK(GetStringTypeW(2, w("a1 "), 3, t));
    CHECK(t[0] == 1 && t[1] == 3 && t[2] == 0xa);
    CHECK(GetStringTypeW(4, w("a$"), 2, t));
    CHECK(t[0] == 0x8000 && t[1] == 8);
    CLEAR();
    CHECK(!GetStringTypeW(3, w("a"), 1, t));
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    /* all 256 bytes, as the CRT's locale setup does */
    char all[256];
    WORD tt[256];
    for (int i = 0; i < 256; i++)
        all[i] = (char)i;
    CHECK(GetStringTypeA(0x409, 1, all, 256, tt));
    CHECK_INT(tt['A'], 0x181);                   /* upper, alpha, xdigit */
    CHECK_INT(tt['Z'], 0x101);
    CHECK_INT(tt[0x80], 0x200);                  /* euro sign: defined, no class */
    CHECK_INT(tt[0xe9], 0x102);
    CHECK_INT(tt[0x20], 0x48);
    CHECK_INT(tt[0x81], 0x20);
}

static void test_locale(void)
{
    API(int, GetLocaleInfoA, LCID, DWORD, LPSTR, int);
    API(int, GetLocaleInfoW, LCID, DWORD, LPWSTR, int);
    API(DWORD, GetUserDefaultLangID, void);
    API(LCID, GetUserDefaultLCID, void);
    API(LCID, GetSystemDefaultLCID, void);
    API(LCID, GetThreadLocale, void);
    API(BOOL, SetThreadLocale, LCID);
    API(BOOL, IsValidLocale, LCID, DWORD);
    API(BOOL, EnumSystemLocalesA, BOOL (CALLBACK *)(LPSTR), DWORD);
    char ab[128];
    WCHAR wb[128];

    CHECK_INT(GetUserDefaultLCID(), 0x409);
    CHECK_INT(GetSystemDefaultLCID(), 0x409);
    CHECK_INT(GetThreadLocale(), 0x409);
    CHECK_INT(GetUserDefaultLangID(), 0x409);
    CHECK(SetThreadLocale(0x409));
    CLEAR();
    CHECK(!SetThreadLocale(0x407));
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);

    static const struct { DWORD t; const char *v; } expect[] = {
        { 0x1, "0409" }, { 0x2, "English (United States)" }, { 0x1001, "English" }, { 0x3, "ENU" },
        { 0x4, "English" }, { 0x5, "1" }, { 0x6, "United States" }, { 0x1002, "United States" },
        { 0x7, "USA" }, { 0x9, "0409" }, { 0xa, "1" }, { 0xb, "437" }, { 0x1004, "1252" },
        { 0xc, "," }, { 0xe, "." }, { 0xf, "," }, { 0x10, "3;0" }, { 0x14, "$" }, { 0x1d, "/" },
        { 0x1e, ":" }, { 0x1f, "M/d/yyyy" }, { 0x20, "dddd, MMMM dd, yyyy" }, { 0x1003, "h:mm:ss tt" },
        { 0x28, "AM" }, { 0x29, "PM" }, { 0x59, "en" }, { 0x5a, "US" },
        { 0x2a, "Monday" }, { 0x30, "Sunday" }, { 0x31, "Mon" }, { 0x37, "Sun" },
        { 0x38, "January" }, { 0x43, "December" }, { 0x44, "Jan" }, { 0x4f, "Dec" },
    };
    for (size_t i = 0; i < sizeof expect / sizeof expect[0]; i++) {
        int need = (int)strlen(expect[i].v) + 1;
        CHECK_INT(GetLocaleInfoA(0x409, expect[i].t, NULL, 0), need);
        CHECK_INT(GetLocaleInfoA(0x409, expect[i].t, ab, 128), need);
        if (strcmp(ab, expect[i].v))
            printf("  LCTYPE 0x%x: got \"%s\" expected \"%s\"\n", expect[i].t, ab, expect[i].v);
        CHECK_STR(ab, expect[i].v);
        CHECK_INT(GetLocaleInfoW(0x409, expect[i].t, wb, 128), need);
        CHECK_STR(a(wb), expect[i].v);
        CHECK_INT(GetLocaleInfoA(0x400 /* user default */, expect[i].t, ab, 128), need);
        CHECK_INT(GetLocaleInfoA(0x800 /* system default */, expect[i].t, ab, 128), need);
    }
    /* buffer too small */
    CLEAR();
    CHECK_INT(GetLocaleInfoA(0x409, 0x2, ab, 5), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    /* exact fit */
    CHECK_INT(GetLocaleInfoA(0x409, 0x3, ab, 4), 4);
    /* flags */
    CHECK_INT(GetLocaleInfoA(0x409, 0x3 | 0x80000000u, ab, 128), 4);
    /* LOCALE_RETURN_NUMBER */
    DWORD num = 0xdeadbeef;
    CHECK_INT(GetLocaleInfoA(0x409, 0x1004 | 0x20000000, NULL, 0), 4);
    CHECK_INT(GetLocaleInfoW(0x409, 0x1004 | 0x20000000, NULL, 0), 2);
    CHECK_INT(GetLocaleInfoA(0x409, 0x1004 | 0x20000000, (LPSTR)&num, 4), 4);
    CHECK_INT(num, 1252);
    CHECK_INT(GetLocaleInfoW(0x409, 0xb | 0x20000000, (LPWSTR)&num, 2), 2);
    CHECK_INT(num, 437);
    CHECK_INT(GetLocaleInfoW(0x409, 0x1 | 0x20000000, (LPWSTR)&num, 2), 2);
    CHECK_INT(num, 0x409);
    CLEAR();
    CHECK_INT(GetLocaleInfoA(0x409, 0x1004 | 0x20000000, (LPSTR)&num, 2), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    CLEAR();
    CHECK_INT(GetLocaleInfoA(0x409, 0x2 | 0x20000000, (LPSTR)&num, 4), 0);   /* not numeric */
    CHECK_INT(LASTERR(), ERROR_INVALID_FLAGS);
    /* errors */
    CLEAR();
    CHECK_INT(GetLocaleInfoA(0x409, 0xfff, ab, 128), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_FLAGS);
    CLEAR();
    CHECK_INT(GetLocaleInfoA(0x407, 0x2, ab, 128), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CLEAR();
    CHECK_INT(GetLocaleInfoA(0x409, 0x2, NULL, 5), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);

    CHECK(IsValidLocale(0x409, 1));
    CHECK(IsValidLocale(0x400, 1));
    CHECK(IsValidLocale(0x800, 2));
    CHECK(!IsValidLocale(0x407, 1));
    CHECK(!IsValidLocale(0x1234, 1));

    CHECK(EnumSystemLocalesA(enum_cb, 1));
    CHECK_INT(enum_calls, 1);
    CHECK_STR(enum_first, "00000409");
}

static void test_datetime_number(void)
{
    API(int, GetDateFormatA, LCID, DWORD, const SYSTEMTIME *, LPCSTR, LPSTR, int);
    API(int, GetDateFormatW, LCID, DWORD, const SYSTEMTIME *, LPCWSTR, LPWSTR, int);
    API(int, GetTimeFormatA, LCID, DWORD, const SYSTEMTIME *, LPCSTR, LPSTR, int);
    API(int, GetNumberFormatA, LCID, DWORD, LPCSTR, const NUMBERFMTA *, LPSTR, int);
    API(int, GetCurrencyFormatA, LCID, DWORD, LPCSTR, const CURRENCYFMTA *, LPSTR, int);
    char ab[128];
    WCHAR wb[128];
    SYSTEMTIME st = { 2026, 10, 99 /* ignored */, 16, 14, 5, 9, 123 };

    CHECK_INT(GetDateFormatA(0x409, 0, &st, NULL, ab, 128), 11);
    CHECK_STR(ab, "10/16/2026");
    CHECK_INT(GetDateFormatA(0x409, 1, &st, NULL, NULL, 0), 11);
    CHECK_INT(GetDateFormatA(0x409, 2, &st, NULL, ab, 128), 25);
    CHECK_STR(ab, "Friday, October 16, 2026");
    CHECK_INT(GetDateFormatA(0x409, 8, &st, NULL, ab, 128), 14);
    CHECK_STR(ab, "October, 2026");
    CHECK(GetDateFormatA(0x409, 0, &st, "ddd MMM d yy 'on' dddd ''MM", ab, 128) > 0);
    CHECK_STR(ab, "Fri Oct 16 26 on Friday '10");
    CHECK(GetDateFormatW(0x409, 0, &st, w("yyyy-MM-dd"), wb, 128) == 11);
    CHECK_STR(a(wb), "2026-10-16");
    CLEAR();
    CHECK_INT(GetDateFormatA(0x409, 0, &st, NULL, ab, 5), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    CLEAR();
    CHECK_INT(GetDateFormatA(0x409, 1, &st, "yyyy", ab, 128), 0);   /* flags with a format */
    CHECK_INT(LASTERR(), ERROR_INVALID_FLAGS);
    SYSTEMTIME bad = st;
    bad.wMonth = 2; bad.wDay = 30;
    CLEAR();
    CHECK_INT(GetDateFormatA(0x409, 0, &bad, NULL, ab, 128), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    SYSTEMTIME leap = { 2024, 2, 0, 29, 0, 0, 0, 0 };
    CHECK(GetDateFormatA(0x409, 2, &leap, NULL, ab, 128) > 0);
    CHECK_STR(ab, "Thursday, February 29, 2024");
    CHECK(GetDateFormatA(0x409, 0, NULL, NULL, ab, 128) > 0);   /* current date */

    CHECK_INT(GetTimeFormatA(0x409, 0, &st, NULL, ab, 128), 11);
    CHECK_STR(ab, "2:05:09 PM");
    CHECK(GetTimeFormatA(0x409, 2, &st, NULL, ab, 128) > 0);
    CHECK_STR(ab, "2:05 PM");
    CHECK(GetTimeFormatA(0x409, 4, &st, NULL, ab, 128) > 0);
    CHECK_STR(ab, "2:05:09");
    CHECK(GetTimeFormatA(0x409, 8, &st, NULL, ab, 128) > 0);
    CHECK_STR(ab, "14:05:09");
    CHECK(GetTimeFormatA(0x409, 0, &st, "HH.mm.ss t hh", ab, 128) > 0);
    CHECK_STR(ab, "14.05.09 P 02");
    SYSTEMTIME mid = { 2026, 1, 0, 1, 0, 0, 0, 0 };
    CHECK(GetTimeFormatA(0x409, 0, &mid, NULL, ab, 128) > 0);
    CHECK_STR(ab, "12:00:00 AM");
    mid.wHour = 12;
    CHECK(GetTimeFormatA(0x409, 0, &mid, "h tt", ab, 128) > 0);
    CHECK_STR(ab, "12 PM");
    bad = st;
    bad.wHour = 24;
    CLEAR();
    CHECK_INT(GetTimeFormatA(0x409, 0, &bad, NULL, ab, 128), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);

    CHECK_INT(GetNumberFormatA(0x409, 0, "1234567.891", NULL, ab, 128), 13);
    CHECK_STR(ab, "1,234,567.89");
    CHECK(GetNumberFormatA(0x409, 0, "-1234.5", NULL, ab, 128) > 0);
    CHECK_STR(ab, "-1,234.50");
    CHECK(GetNumberFormatA(0x409, 0, "0.999", NULL, ab, 128) > 0);
    CHECK_STR(ab, "1.00");
    CHECK(GetNumberFormatA(0x409, 0, "999.999", NULL, ab, 128) > 0);
    CHECK_STR(ab, "1,000.00");
    CHECK(GetNumberFormatA(0x409, 0, "123", NULL, ab, 128) > 0);
    CHECK_STR(ab, "123.00");
    CHECK(GetNumberFormatA(0x409, 0, "1000", NULL, NULL, 0) == 9);
    char dec[] = ",", thou[] = ".";
    NUMBERFMTA nf = { 1, 0, 32, dec, thou, 3 };
    CHECK(GetNumberFormatA(0x409, 0, "-1234567.25", &nf, ab, 128) > 0);
    CHECK_STR(ab, "12.34.567,3-");   /* rounds half up; groups 3 then 2 */
    NUMBERFMTA nf0 = { 0, 0, 0, dec, thou, 1 };
    CHECK(GetNumberFormatA(0x409, 0, "0.4", &nf0, ab, 128) > 0);
    CHECK_STR(ab, "0");
    NUMBERFMTA nf2 = { 2, 0, 3, ".", ",", 1 };
    CHECK(GetNumberFormatA(0x409, 0, "0.5", &nf2, ab, 128) > 0);
    CHECK_STR(ab, ".50");
    CLEAR();
    CHECK_INT(GetNumberFormatA(0x409, 0, "12abc", NULL, ab, 128), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CLEAR();
    CHECK_INT(GetNumberFormatA(0x409, 1, "1", &nf2, ab, 128), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_FLAGS);

    CHECK(GetCurrencyFormatA(0x409, 0, "1234.5", NULL, ab, 128) > 0);
    CHECK_STR(ab, "$1,234.50");
    CHECK(GetCurrencyFormatA(0x409, 0, "-5", NULL, ab, 128) > 0);
    CHECK_STR(ab, "($5.00)");
}

static void test_environment(void)
{
    API(BOOL, SetEnvironmentVariableA, LPCSTR, LPCSTR);
    API(BOOL, SetEnvironmentVariableW, LPCWSTR, LPCWSTR);
    API(DWORD, GetEnvironmentVariableA, LPCSTR, LPSTR, DWORD);
    API(DWORD, GetEnvironmentVariableW, LPCWSTR, LPWSTR, DWORD);
    API(LPSTR, GetEnvironmentStrings, void);
    API(LPWSTR, GetEnvironmentStringsW, void);
    API(BOOL, FreeEnvironmentStringsA, LPSTR);
    API(BOOL, FreeEnvironmentStringsW, LPWSTR);
    API(DWORD, ExpandEnvironmentStringsA, LPCSTR, LPSTR, DWORD);
    API(DWORD, ExpandEnvironmentStringsW, LPCWSTR, LPWSTR, DWORD);
    char ab[64];
    WCHAR wb[64];

    CHECK(SetEnvironmentVariableA("RL_NLS_TEST", "hello"));
    CHECK_STR(getenv("RL_NLS_TEST"), "hello");
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_TEST", ab, 64), 5);
    CHECK_STR(ab, "hello");
    CHECK_INT(GetEnvironmentVariableA("rl_nls_test", ab, 64), 5);     /* case-insensitive */
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_TEST", NULL, 0), 6);    /* size with terminator */
    memset(ab, 'x', sizeof ab);
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_TEST", ab, 5), 6);      /* too small */
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_TEST", ab, 6), 5);      /* exact fit */
    CHECK_INT(GetEnvironmentVariableW(w("RL_NLS_TEST"), wb, 64), 5);
    CHECK_STR(a(wb), "hello");
    CHECK(SetEnvironmentVariableW(w("rl_nls_test"), w("world!")));    /* replaces the existing spelling */
    CHECK_STR(getenv("RL_NLS_TEST"), "world!");
    CHECK(getenv("rl_nls_test") == NULL);
    CHECK(SetEnvironmentVariableA("RL_NLS_UTF", "caf\xe9 \x80"));      /* 1252 -> host UTF-8 */
    CHECK_STR(getenv("RL_NLS_UTF"), "caf\xc3\xa9 \xe2\x82\xac");
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_UTF", ab, 64), 6);
    CHECK_STR(ab, "caf\xe9 \x80");
    CHECK(SetEnvironmentVariableA("RL_NLS_EMPTY", ""));
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_EMPTY", ab, 64), 0);
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_EMPTY", NULL, 0), 1);

    /* expand */
    CHECK_INT(ExpandEnvironmentStringsA("[%RL_NLS_TEST%] [%RL_NLS_MISSING%] 100%", ab, 64), 33);
    CHECK_STR(ab, "[world!] [%RL_NLS_MISSING%] 100%");
    CHECK_INT(ExpandEnvironmentStringsA("%RL_NLS_TEST%", NULL, 0), 7);
    CHECK_INT(ExpandEnvironmentStringsW(w("a%RL_NLS_TEST%b"), wb, 64), 9);
    CHECK_STR(a(wb), "aworld!b");

    /* the block */
    LPWSTR blk = GetEnvironmentStringsW();
    int found = 0, count = 0;
    CHECK(blk != NULL);
    for (LPWSTR p = blk; blk && *p; p += rl_wcslen(p) + 1) {
        count++;
        if (!rl_wcscmp(p, w("RL_NLS_TEST=world!")))
            found++;
        CHECK(rl_wcscmp(p, p) == 0 && wcsch(p, '=') != NULL);
    }
    CHECK_INT(found, 1);
    CHECK(count > 1);
    CHECK(FreeEnvironmentStringsW(blk));
    LPSTR ablk = GetEnvironmentStrings();
    found = 0;
    for (LPSTR p = ablk; ablk && *p; p += strlen(p) + 1) {
        if (!strcmp(p, "RL_NLS_UTF=caf\xe9 \x80"))
            found++;
        CHECK(strchr(p, '=') != NULL);
    }
    CHECK_INT(found, 1);
    CHECK(FreeEnvironmentStringsA(ablk));

    /* delete and errors */
    CHECK(SetEnvironmentVariableA("RL_NLS_TEST", NULL));
    CHECK(getenv("RL_NLS_TEST") == NULL);
    CLEAR();
    CHECK_INT(GetEnvironmentVariableA("RL_NLS_TEST", ab, 64), 0);
    CHECK_INT(LASTERR(), ERROR_ENVVAR_NOT_FOUND);
    CLEAR();
    CHECK(!SetEnvironmentVariableA("RL_NLS_TEST", NULL));
    CHECK_INT(LASTERR(), ERROR_ENVVAR_NOT_FOUND);
    CLEAR();
    CHECK(!SetEnvironmentVariableA("A=B", "x"));
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CHECK(!SetEnvironmentVariableA("", "x"));
    SetEnvironmentVariableA("RL_NLS_UTF", NULL);
    SetEnvironmentVariableA("RL_NLS_EMPTY", NULL);
}

static void test_process_info(void)
{
    API(LPSTR, GetCommandLineA, void);
    API(LPWSTR, GetCommandLineW, void);
    API(void, GetStartupInfoA, LPSTARTUPINFOA);
    API(void, GetStartupInfoW, LPSTARTUPINFOW);
    API(BOOL, GetComputerNameA, LPSTR, LPDWORD);
    API(BOOL, GetComputerNameW, LPWSTR, LPDWORD);

    rl_cmdline_a = "\"C:\\Rune\\System\\Rune.exe\" -log";
    rl_cmdline_w = rl_utf82w_dup(rl_cmdline_a);
    CHECK(GetCommandLineA() == rl_cmdline_a);
    CHECK(GetCommandLineA() == GetCommandLineA());
    CHECK(GetCommandLineW() == rl_cmdline_w);
    CHECK(GetCommandLineW() == GetCommandLineW());

    STARTUPINFOA si;
    memset(&si, 0xaa, sizeof si);
    GetStartupInfoA(&si);
    CHECK_INT(si.cb, 68);
    CHECK(si.dwFlags == 0 && si.lpTitle == NULL && si.lpDesktop == NULL && si.cbReserved2 == 0 &&
          si.lpReserved2 == NULL);
    STARTUPINFOW siw;
    memset(&siw, 0xaa, sizeof siw);
    GetStartupInfoW(&siw);
    CHECK(siw.cb == 68 && siw.dwFlags == 0 && siw.lpTitle == NULL);

    char name[64];
    WCHAR wname[64];
    DWORD size = 64;
    CHECK(GetComputerNameA(name, &size));
    CHECK(size == strlen(name) && size >= 1 && size <= 15);
    for (char *p = name; *p; p++)
        CHECK(!(*p >= 'a' && *p <= 'z') && *p != '.');
    DWORD need = size;
    size = 0;
    CLEAR();
    CHECK(!GetComputerNameA(name, &size));
    CHECK_INT(LASTERR(), ERROR_BUFFER_OVERFLOW);
    CHECK_INT(size, need + 1);
    size = need;                                  /* no room for the terminator */
    CHECK(!GetComputerNameA(name, &size));
    CHECK_INT(size, need + 1);
    size = 64;
    CHECK(GetComputerNameW(wname, &size));
    CHECK(size == need);
    CHECK_STR(a(wname), name);
}

static void test_version_system(void)
{
    API(DWORD, GetVersion, void);
    API(BOOL, GetVersionExA, void *);
    API(BOOL, GetVersionExW, void *);
    API(BOOL, VerifyVersionInfoW, void *, DWORD, ULONGLONG);
    API(void, GetSystemInfo, LPSYSTEM_INFO);
    API(void, GetNativeSystemInfo, LPSYSTEM_INFO);
    API(void, GlobalMemoryStatus, LPMEMORYSTATUS);
    API(BOOL, GlobalMemoryStatusEx, MEMORYSTATUSEX *);
    API(BOOL, IsDebuggerPresent, void);

    CHECK_INT(GetVersion(), 0x0A280105);
    OSVERSIONINFOA va;
    memset(&va, 0, sizeof va);
    va.dwOSVersionInfoSize = sizeof va;
    CHECK(GetVersionExA(&va));
    CHECK(va.dwMajorVersion == 5 && va.dwMinorVersion == 1 && va.dwBuildNumber == 2600 && va.dwPlatformId == 2);
    CHECK_STR(va.szCSDVersion, "Service Pack 3");
    OSVERSIONINFOEXA vea;
    memset(&vea, 0xff, sizeof vea);
    vea.dwOSVersionInfoSize = sizeof vea;
    CHECK_INT(sizeof vea, 156);
    CHECK(GetVersionExA(&vea));
    CHECK(vea.wServicePackMajor == 3 && vea.wServicePackMinor == 0 && vea.wProductType == 1 &&
          vea.wSuiteMask == 0x100 && vea.dwOSVersionInfoSize == 156);
    OSVERSIONINFOW vw;
    memset(&vw, 0, sizeof vw);
    vw.dwOSVersionInfoSize = sizeof vw;
    CHECK_INT(sizeof vw, 276);
    CHECK(GetVersionExW(&vw));
    CHECK(vw.dwMajorVersion == 5 && vw.dwMinorVersion == 1 && vw.dwBuildNumber == 2600);
    CHECK_STR(a(vw.szCSDVersion), "Service Pack 3");
    OSVERSIONINFOEXW vew;
    memset(&vew, 0xff, sizeof vew);
    vew.dwOSVersionInfoSize = sizeof vew;
    CHECK_INT(sizeof vew, 284);
    CHECK(GetVersionExW(&vew));
    CHECK(vew.wServicePackMajor == 3 && vew.wProductType == 1 && rl_wcslen(vew.szCSDVersion) == 14);
    OSVERSIONINFOA bad = { 100 };
    CLEAR();
    CHECK(!GetVersionExA(&bad));
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    CHECK(VerifyVersionInfoW(&vew, 0xff, 0));

    SYSTEM_INFO si, sn;
    memset(&si, 0xaa, sizeof si);
    GetSystemInfo(&si);
    GetNativeSystemInfo(&sn);
    CHECK(!memcmp(&si, &sn, sizeof si));
    CHECK_INT(si.wProcessorArchitecture, 0);
    CHECK_INT(si.dwPageSize, 4096);
    CHECK_INT((uintptr_t)si.lpMinimumApplicationAddress, 0x10000);
    CHECK_INT((uintptr_t)si.lpMaximumApplicationAddress, 0x7ffeffff);
    CHECK(si.dwNumberOfProcessors >= 1 && si.dwNumberOfProcessors <= 8);
    CHECK_INT(si.dwActiveProcessorMask, (1u << si.dwNumberOfProcessors) - 1);
    CHECK_INT(si.dwProcessorType, 586);
    CHECK_INT(si.dwAllocationGranularity, 65536);
    CHECK_INT(si.wProcessorLevel, 6);
    CHECK_INT(si.wProcessorRevision, 0x0f0b);

    MEMORYSTATUS ms;
    memset(&ms, 0, sizeof ms);
    ms.dwLength = sizeof ms;
    GlobalMemoryStatus(&ms);
    printf("memory: total %u MB, avail %u MB, load %u%%, virt %u MB\n", ms.dwTotalPhys >> 20,
           ms.dwAvailPhys >> 20, ms.dwMemoryLoad, ms.dwTotalVirtual >> 20);
    CHECK(ms.dwTotalPhys > 0 && ms.dwTotalPhys <= 0x7fff0000u);
    CHECK(ms.dwAvailPhys <= ms.dwTotalPhys);
    CHECK(ms.dwMemoryLoad <= 100);
    CHECK(ms.dwTotalPageFile >= ms.dwTotalPhys || ms.dwTotalPageFile == 0x7fff0000u);
    CHECK(ms.dwAvailPageFile <= ms.dwTotalPageFile);
    CHECK_INT(ms.dwTotalVirtual, 0x7ffe0000u);
    CHECK(ms.dwAvailVirtual > 0 && ms.dwAvailVirtual <= ms.dwTotalVirtual);
    MEMORYSTATUSEX mx;
    memset(&mx, 0, sizeof mx);
    mx.dwLength = sizeof mx;
    CHECK(GlobalMemoryStatusEx(&mx));
    CHECK(mx.ullTotalPhys > 0 && mx.ullAvailPhys <= mx.ullTotalPhys && mx.dwMemoryLoad <= 100);
    CHECK_INT(mx.ullTotalVirtual, 0x7ffe0000u);
    mx.dwLength = 10;
    CLEAR();
    CHECK(!GlobalMemoryStatusEx(&mx));
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CHECK(!IsDebuggerPresent());
}

static void test_formatmessage(void)
{
    API(DWORD, FormatMessageA, DWORD, LPCVOID, DWORD, DWORD, LPSTR, DWORD, void *);
    API(DWORD, FormatMessageW, DWORD, LPCVOID, DWORD, DWORD, LPWSTR, DWORD, void *);
    char ab[256];
    WCHAR wb[256];
    const DWORD SYS = 0x1000, IGN = 0x200, STR = 0x400, ARR = 0x2000, ALLOC = 0x100;

    const char *msg2 = "The system cannot find the file specified.\r\n";
    CHECK_INT(FormatMessageA(SYS | IGN, NULL, 2, 0, ab, 256, NULL), (long long)strlen(msg2));
    CHECK_STR(ab, msg2);
    CHECK_INT(FormatMessageA(SYS | IGN, NULL, 2, 0x409, ab, 256, NULL), (long long)strlen(msg2));
    CHECK_INT(FormatMessageW(SYS | IGN, NULL, 5, 0, wb, 256, NULL), 19);
    CHECK_STR(a(wb), "Access is denied.\r\n");
    CHECK_INT(FormatMessageW(SYS, NULL, 0x80070005, 0, wb, 256, NULL), 19);   /* HRESULT_FROM_WIN32 */
    CHECK_INT(FormatMessageA(SYS, NULL, 0, 0, ab, 256, NULL), 39);
    CHECK_STR(ab, "The operation completed successfully.\r\n");
    CHECK_INT(FormatMessageA(SYS | IGN, NULL, 87, 0, ab, 256, NULL), 29);
    CHECK_STR(ab, "The parameter is incorrect.\r\n");
    /* max width flag: no trailing line break */
    CHECK_INT(FormatMessageA(SYS | IGN | 0xff, NULL, 5, 0, ab, 256, NULL), 17);
    CHECK_STR(ab, "Access is denied.");
    /* buffer too small */
    CLEAR();
    CHECK_INT(FormatMessageA(SYS | IGN, NULL, 5, 0, ab, 10, NULL), 0);
    CHECK_INT(LASTERR(), ERROR_INSUFFICIENT_BUFFER);
    /* exact fit: length + terminator */
    CHECK_INT(FormatMessageA(SYS | IGN, NULL, 5, 0, ab, 20, NULL), 19);
    /* unknown id */
    CLEAR();
    memset(ab, 'x', sizeof ab);
    CHECK_INT(FormatMessageA(SYS | IGN, NULL, 0x7777, 0, ab, 256, NULL), 0);
    CHECK_INT(LASTERR(), ERROR_MR_MID_NOT_FOUND);
    CHECK_INT(ab[0], 0);
    /* every ERROR_* in win32.h has text */
    static const DWORD codes[] = {
        ERROR_INVALID_FUNCTION, ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND, ERROR_TOO_MANY_OPEN_FILES,
        ERROR_ACCESS_DENIED, ERROR_INVALID_HANDLE, ERROR_NOT_ENOUGH_MEMORY, ERROR_INVALID_DATA,
        ERROR_OUTOFMEMORY, ERROR_NO_MORE_FILES, ERROR_SHARING_VIOLATION, ERROR_HANDLE_EOF,
        ERROR_NOT_SUPPORTED, ERROR_FILE_EXISTS, ERROR_INVALID_PARAMETER, ERROR_BROKEN_PIPE,
        ERROR_CALL_NOT_IMPLEMENTED, ERROR_INSUFFICIENT_BUFFER, ERROR_INVALID_NAME, ERROR_MOD_NOT_FOUND,
        ERROR_PROC_NOT_FOUND, ERROR_DLL_INIT_FAILED, ERROR_DIR_NOT_EMPTY, ERROR_ALREADY_EXISTS,
        ERROR_ENVVAR_NOT_FOUND, ERROR_MORE_DATA, ERROR_NO_MORE_ITEMS, ERROR_INVALID_FLAGS,
        ERROR_INVALID_WINDOW_HANDLE, ERROR_CLASS_ALREADY_EXISTS, ERROR_CLASS_DOES_NOT_EXIST };
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        DWORD n = FormatMessageA(SYS | IGN, NULL, codes[i], 0, ab, 256, NULL);
        if (!n)
            printf("  no text for error %u\n", codes[i]);
        CHECK(n > 4);
    }

    /* FROM_STRING and inserts */
    DWORD args[] = { (DWORD)(uintptr_t)"world", 42, (DWORD)(uintptr_t)"x" };
    CHECK_INT(FormatMessageA(STR | ARR, "Hello %1, answer %2!d!%%", 0, 0, ab, 256, args), 23);
    CHECK_STR(ab, "Hello world, answer 42%");
    CHECK(FormatMessageA(STR | ARR, "[%2!5d!] [%2!-5d!] [%2!05d!] [%2!x!] [%1!.3s!] [%1!8s!]", 0, 0, ab, 256, args) > 0);
    CHECK_STR(ab, "[   42] [42   ] [00042] [2a] [wor] [   world]");
    CHECK(FormatMessageA(STR | ARR, "a%nb%tc%rd%.e%!f%0never", 0, 0, ab, 256, args) > 0);
    CHECK_STR(ab, "a\r\nb\tc\rd.e!f");
    CHECK(FormatMessageA(STR | ARR, "%3 %1 %3", 0, 0, ab, 256, args) > 0);
    CHECK_STR(ab, "x world x");
    CHECK(FormatMessageA(STR | IGN, "keep %1 and %%", 0, 0, ab, 256, NULL) > 0);
    CHECK_STR(ab, "keep %1 and %%");
    /* the va_list form: Arguments points at the argument area */
    DWORD *va = args;
    CHECK(FormatMessageA(STR, "%1-%2!d!", 0, 0, ab, 256, &va) > 0);
    CHECK_STR(ab, "world-42");
    /* wide: %s is a wide string, %S an ANSI one */
    DWORD wargs[] = { (DWORD)(uintptr_t)w("wide"), (DWORD)(uintptr_t)"ansi" };
    CHECK(FormatMessageW(STR | ARR, w("%1 %2!S! %1!ls! %2!hs!"), 0, 0, wb, 256, wargs) > 0);
    CHECK_STR(a(wb), "wide ansi wide ansi");
    /* in the A function %S is wide */
    DWORD aargs[] = { (DWORD)(uintptr_t)"ansi", (DWORD)(uintptr_t)w("wide") };
    CHECK(FormatMessageA(STR | ARR, "%1 %2!S!", 0, 0, ab, 256, aargs) > 0);
    CHECK_STR(ab, "ansi wide");
    /* line breaks with a width limit become spaces */
    CHECK(FormatMessageA(STR | 0xff, "one\r\ntwo\nthree", 0, 0, ab, 256, NULL) > 0);
    CHECK_STR(ab, "one two three");
    /* the unknown-id text has inserts of its own */
    DWORD margs[] = { (DWORD)(uintptr_t)"1234", (DWORD)(uintptr_t)"file.dll" };
    CHECK(FormatMessageA(STR | ARR, "The system cannot find message text for message number 0x%1 in the message file for %2.",
                         0, 0, ab, 256, margs) > 0);
    CHECK_STR(ab, "The system cannot find message text for message number 0x1234 in the message file for file.dll.");

    /* ALLOCATE_BUFFER: the buffer comes from LocalAlloc (malloc here, no kernel32 file in this build) */
    char *p = NULL;
    CHECK_INT(FormatMessageA(SYS | IGN | ALLOC, NULL, 2, 0, (LPSTR)&p, 0, NULL), (long long)strlen(msg2));
    CHECK(p && !strcmp(p, msg2));
    free(p);
    WCHAR *pw = NULL;
    CHECK_INT(FormatMessageW(STR | ALLOC | ARR, w("n=%1!d!"), 0, 0, (LPWSTR)&pw, 100, args + 1), 4);
    CHECK(pw && !strcmp(a(pw), "n=42"));
    free(pw);

    /* bad parameters */
    CLEAR();
    CHECK_INT(FormatMessageA(STR | SYS, "x", 0, 0, ab, 256, NULL), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CLEAR();
    CHECK_INT(FormatMessageA(SYS, NULL, 2, 0, NULL, 256, NULL), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    CHECK_INT(FormatMessageA(STR, NULL, 0, 0, ab, 256, NULL), 0);
}

static void test_atoms_lstr_misc(void)
{
    API(UINT, GlobalAddAtomW, LPCWSTR);
    API(UINT, GlobalFindAtomW, LPCWSTR);
    API(UINT, GlobalGetAtomNameW, UINT, LPWSTR, int);
    API(UINT, GlobalDeleteAtom, UINT);
    API(int, lstrlenA, LPCSTR);
    API(int, lstrlenW, LPCWSTR);
    API(LPSTR, lstrcpyA, LPSTR, LPCSTR);
    API(LPWSTR, lstrcpyW, LPWSTR, LPCWSTR);
    API(LPSTR, lstrcpynA, LPSTR, LPCSTR, int);
    API(LPWSTR, lstrcpynW, LPWSTR, LPCWSTR, int);
    API(LPSTR, lstrcatA, LPSTR, LPCSTR);
    API(LPWSTR, lstrcatW, LPWSTR, LPCWSTR);
    API(void, OutputDebugStringA, LPCSTR);
    API(void, OutputDebugStringW, LPCWSTR);
    API(void, DebugBreak, void);
    WCHAR wb[64];
    char ab[64];

    UINT a1 = GlobalAddAtomW(w("WindowsClassName"));
    CHECK(a1 >= 0xc000);
    CHECK_INT(GlobalAddAtomW(w("WINDOWSCLASSNAME")), a1);       /* case-insensitive */
    UINT a2 = GlobalAddAtomW(w("Other"));
    CHECK(a2 >= 0xc000 && a2 != a1);
    CHECK_INT(GlobalFindAtomW(w("other")), a2);
    CLEAR();
    CHECK_INT(GlobalFindAtomW(w("nothere")), 0);
    CHECK_INT(LASTERR(), ERROR_FILE_NOT_FOUND);
    CHECK_INT(GlobalGetAtomNameW(a1, wb, 64), 16);
    CHECK_STR(a(wb), "WindowsClassName");
    CHECK_INT(GlobalGetAtomNameW(a1, wb, 5), 4);                /* truncated */
    CHECK_STR(a(wb), "Wind");
    CHECK_INT(GlobalAddAtomW((LPCWSTR)(uintptr_t)0x123), 0x123);   /* integer atoms */
    CHECK_INT(GlobalAddAtomW(w("#291")), 0x123);
    CHECK_INT(GlobalGetAtomNameW(0x123, wb, 64), 4);
    CHECK_STR(a(wb), "#291");
    CLEAR();
    CHECK_INT(GlobalAddAtomW(w("")), 0);
    CHECK_INT(LASTERR(), ERROR_INVALID_PARAMETER);
    /* two adds need two deletes */
    CHECK_INT(GlobalDeleteAtom(a1), 0);
    CHECK_INT(GlobalFindAtomW(w("windowsclassname")), a1);
    CHECK_INT(GlobalDeleteAtom(a1), 0);
    CLEAR();
    CHECK_INT(GlobalFindAtomW(w("windowsclassname")), 0);
    CHECK_INT(GlobalDeleteAtom(a1), a1);                        /* already gone */
    CHECK_INT(GlobalDeleteAtom(a2), 0);

    CHECK_INT(lstrlenA("hello"), 5);
    CHECK_INT(lstrlenA(NULL), 0);
    CHECK_INT(lstrlenW(w("hello")), 5);
    CHECK_INT(lstrlenW(NULL), 0);
    CHECK(lstrcpyA(ab, "abc") == ab);
    CHECK_STR(ab, "abc");
    CHECK(lstrcatA(ab, "def") == ab);
    CHECK_STR(ab, "abcdef");
    CHECK(lstrcpynA(ab, "123456", 4) == ab);
    CHECK_STR(ab, "123");
    CHECK(lstrcpynA(ab, "12", 8) == ab);
    CHECK_STR(ab, "12");
    CHECK(lstrcpyW(wb, w("wide")) == wb);
    CHECK(lstrcatW(wb, w("str")) == wb);
    CHECK_STR(a(wb), "widestr");
    CHECK(lstrcpynW(wb, w("abcdef"), 3) == wb);
    CHECK_STR(a(wb), "ab");
    CHECK(lstrcpyA(NULL, "x") == NULL);

    OutputDebugStringA("hello from the game\r\n");
    OutputDebugStringW(w("wide debug line\n"));
    OutputDebugStringA("");
    DebugBreak();   /* logs and returns */
}

int main(void)
{
    snprintf(rl_game_root, sizeof rl_game_root, "/game");
    rl_thread_attach();
    test_exports_from_tsv();
    test_multibyte();
    test_cpinfo();
    test_compare();
    test_lcmap();
    test_stringtype();
    test_locale();
    test_datetime_number();
    test_environment();
    test_process_info();
    test_version_system();
    test_formatmessage();
    test_atoms_lstr_misc();
    printf("k32nls: %d checks, %d failed: %s\n", checks, failures, failures ? "FAILED" : "all passed");
    return failures != 0;
}
