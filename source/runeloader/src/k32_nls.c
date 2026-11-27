/* kernel32 national language support: code pages, string comparison and
 * mapping, character types, locale data, date/time/number formatting, the
 * lstr* helpers and global atoms.
 *
 * The machine is always English (United States): LCID 0x0409, ANSI code page
 * 1252, OEM code page 437. Comparison is a simplified word sort (symbols <
 * digits < letters, case-insensitive primary weight, lower case before upper
 * case on ties) rather than the full Windows collation tables. */
#include "rl.h"
#include "k32nls.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* Code pages                                                          */
/* ------------------------------------------------------------------ */

#define CP_ACP        0
#define CP_OEMCP      1
#define CP_MACCP      2
#define CP_THREAD_ACP 3
#define CP_UTF7       65000
#define CP_UTF8       65001

#define MB_PRECOMPOSED       0x01
#define MB_COMPOSITE         0x02
#define MB_USEGLYPHCHARS     0x04
#define MB_ERR_INVALID_CHARS 0x08
#define WC_ERR_INVALID_CHARS 0x80
#define WC_KNOWN_FLAGS       (0x10 | 0x20 | 0x40 | 0x80 | 0x200 | 0x400)

enum { CPK_1252, CPK_437, CPK_ASCII, CPK_LATIN1, CPK_UTF8 };

/* Bytes 0x80-0xFF of code page 437. */
static const WCHAR cp437_hi[128] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7,
    0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
    0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9,
    0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
    0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba,
    0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
    0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f,
    0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b,
    0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
    0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
    0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
    0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248,
    0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0,
};

/* The symbolic code pages resolve to the ANSI (1252) or OEM (437) page;
 * there is no Mac table, so CP_MACCP falls back to 1252. -1: unsupported. */
static int cp_kind(UINT cp)
{
    switch (cp) {
    case CP_ACP: case CP_MACCP: case CP_THREAD_ACP: case 1252: return CPK_1252;
    case CP_OEMCP: case 437: return CPK_437;
    case 20127: return CPK_ASCII;
    case 28591: return CPK_LATIN1;
    case CP_UTF8: return CPK_UTF8;
    }
    return -1;
}

static WCHAR sb_to_wc(int kind, unsigned char b)
{
    if (b < 0x80)
        return b;
    switch (kind) {
    case CPK_1252: return rl_cp1252_to_wc(b);
    case CPK_437: return cp437_hi[b - 0x80];
    case CPK_LATIN1: return b;
    }
    return '?';
}

/* Returns the byte for a UTF-16 unit, or -1 if the page has no such char. */
static int wc_to_sb(int kind, WCHAR w)
{
    if (w < 0x80)
        return w;
    switch (kind) {
    case CPK_1252: return rl_wc_to_cp1252(w);
    case CPK_437:
        for (int i = 0; i < 128; i++)
            if (cp437_hi[i] == w)
                return 0x80 + i;
        return -1;
    case CPK_LATIN1: return w < 0x100 ? w : -1;
    }
    return -1;
}

/* Output with Windows size semantics: capacity 0 only counts. */
typedef struct { WCHAR *buf; int cap, n, over; } wsink;
typedef struct { unsigned char *buf; int cap, n, over; } bsink;

static inline void wput(wsink *s, WCHAR c)
{
    if (s->n < s->cap)
        s->buf[s->n] = c;
    else
        s->over = 1;
    s->n++;
}

static inline void bput(bsink *s, unsigned char c)
{
    if (s->n < s->cap)
        s->buf[s->n] = c;
    else
        s->over = 1;
    s->n++;
}

static int sink_result(int n, int over, int cap)
{
    if (cap == 0)
        return n;
    if (over) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    return n;
}

/* Decodes one UTF-8 sequence; 0 if invalid (overlong, surrogate, truncated). */
static int utf8_decode(const unsigned char *p, const unsigned char *end, uint32_t *cp)
{
    unsigned char c = p[0], lo = 0x80, hi = 0xbf;
    int len;
    uint32_t v;
    if (c >= 0xc2 && c <= 0xdf) {
        len = 2; v = c & 0x1f;
    } else if (c >= 0xe0 && c <= 0xef) {
        len = 3; v = c & 0x0f;
        if (c == 0xe0) lo = 0xa0;
        if (c == 0xed) hi = 0x9f;
    } else if (c >= 0xf0 && c <= 0xf4) {
        len = 4; v = c & 0x07;
        if (c == 0xf0) lo = 0x90;
        if (c == 0xf4) hi = 0x8f;
    } else {
        return 0;
    }
    if (end - p < len || p[1] < lo || p[1] > hi)
        return 0;
    v = (v << 6) | (p[1] & 0x3f);
    for (int i = 2; i < len; i++) {
        if ((p[i] & 0xc0) != 0x80)
            return 0;
        v = (v << 6) | (p[i] & 0x3f);
    }
    *cp = v;
    return len;
}

static int WINAPI k32n_MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR src, int srclen,
                                           LPWSTR dst, int dstlen)
{
    int kind = cp_kind(cp);
    if (!src || !srclen || dstlen < 0 || (dstlen > 0 && !dst) || kind < 0) {
        if (kind < 0)
            WARN("MultiByteToWideChar: unsupported code page %u", cp);
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if ((flags & ~0x0fu) || ((flags & MB_PRECOMPOSED) && (flags & MB_COMPOSITE)) ||
        (kind == CPK_UTF8 && (flags & ~(DWORD)MB_ERR_INVALID_CHARS))) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return 0;
    }
    const unsigned char *p = (const unsigned char *)src;
    if (srclen < 0)
        srclen = (int)strlen(src) + 1;
    const unsigned char *end = p + srclen;
    wsink s = { dst, dstlen, 0, 0 };
    if (kind == CPK_UTF8) {
        while (p < end) {
            if (*p < 0x80) {
                wput(&s, *p++);
                continue;
            }
            uint32_t c;
            int n = utf8_decode(p, end, &c);
            if (!n) {
                if (flags & MB_ERR_INVALID_CHARS) {
                    rl_set_last_error(ERROR_NO_UNICODE_TRANSLATION);
                    return 0;
                }
                wput(&s, 0xfffd);
                p++;
            } else if (c >= 0x10000) {
                wput(&s, (WCHAR)(0xd800 + ((c - 0x10000) >> 10)));
                wput(&s, (WCHAR)(0xdc00 + ((c - 0x10000) & 0x3ff)));
                p += n;
            } else {
                wput(&s, (WCHAR)c);
                p += n;
            }
        }
    } else {
        for (; p < end; p++)
            wput(&s, sb_to_wc(kind, *p));
    }
    return sink_result(s.n, s.over, dstlen);
}
RL_EXPORT("kernel32.dll", "MultiByteToWideChar", k32n_MultiByteToWideChar);

static int WINAPI k32n_WideCharToMultiByte(UINT cp, DWORD flags, LPCWSTR src, int srclen,
                                           LPSTR dst, int dstlen, LPCSTR defchar, LPBOOL used)
{
    int kind = cp_kind(cp);
    if (!src || !srclen || dstlen < 0 || (dstlen > 0 && !dst) || kind < 0 ||
        (kind == CPK_UTF8 && (defchar || used))) {
        if (kind < 0)
            WARN("WideCharToMultiByte: unsupported code page %u", cp);
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (flags & ~(DWORD)WC_KNOWN_FLAGS) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return 0;
    }
    if (srclen < 0)
        srclen = (int)rl_wcslen(src) + 1;
    bsink s = { (unsigned char *)dst, dstlen, 0, 0 };
    if (used)
        *used = FALSE;
    if (kind == CPK_UTF8) {
        for (int i = 0; i < srclen; i++) {
            uint32_t c = src[i];
            if (c >= 0xd800 && c < 0xdc00 && i + 1 < srclen && src[i + 1] >= 0xdc00 && src[i + 1] < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (src[i + 1] - 0xdc00);
                i++;
            } else if (c >= 0xd800 && c < 0xe000) {
                if (flags & WC_ERR_INVALID_CHARS) {
                    rl_set_last_error(ERROR_NO_UNICODE_TRANSLATION);
                    return 0;
                }
                c = 0xfffd;
            }
            if (c < 0x80) {
                bput(&s, (unsigned char)c);
            } else if (c < 0x800) {
                bput(&s, 0xc0 | (c >> 6));
                bput(&s, 0x80 | (c & 0x3f));
            } else if (c < 0x10000) {
                bput(&s, 0xe0 | (c >> 12));
                bput(&s, 0x80 | ((c >> 6) & 0x3f));
                bput(&s, 0x80 | (c & 0x3f));
            } else {
                bput(&s, 0xf0 | (c >> 18));
                bput(&s, 0x80 | ((c >> 12) & 0x3f));
                bput(&s, 0x80 | ((c >> 6) & 0x3f));
                bput(&s, 0x80 | (c & 0x3f));
            }
        }
    } else {
        unsigned char def = defchar ? (unsigned char)*defchar : '?';
        for (int i = 0; i < srclen; i++) {
            int b = wc_to_sb(kind, src[i]);
            if (b < 0) {
                b = def;
                if (used)
                    *used = TRUE;
            }
            bput(&s, (unsigned char)b);
        }
    }
    return sink_result(s.n, s.over, dstlen);
}
RL_EXPORT("kernel32.dll", "WideCharToMultiByte", k32n_WideCharToMultiByte);

static UINT WINAPI k32n_GetACP(void) { return 1252; }
RL_EXPORT("kernel32.dll", "GetACP", k32n_GetACP);

static UINT WINAPI k32n_GetOEMCP(void) { return 437; }
RL_EXPORT("kernel32.dll", "GetOEMCP", k32n_GetOEMCP);

static BOOL WINAPI k32n_IsValidCodePage(UINT cp)
{
    return cp == 1252 || cp == 437 || cp == 20127 || cp == 28591 || cp == CP_UTF8;
}
RL_EXPORT("kernel32.dll", "IsValidCodePage", k32n_IsValidCodePage);

static BOOL WINAPI k32n_GetCPInfo(UINT cp, LPCPINFO info)
{
    int kind = cp_kind(cp);
    if (!info || kind < 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    memset(info, 0, sizeof *info);
    info->MaxCharSize = kind == CPK_UTF8 ? 4 : 1;
    info->DefaultChar[0] = '?';
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetCPInfo", k32n_GetCPInfo);

/* No DBCS code page is supported, so there are no lead bytes. */
static BOOL WINAPI k32n_IsDBCSLeadByte(BYTE c) { return FALSE; }
RL_EXPORT("kernel32.dll", "IsDBCSLeadByte", k32n_IsDBCSLeadByte);

static BOOL WINAPI k32n_IsDBCSLeadByteEx(UINT cp, BYTE c) { return FALSE; }
RL_EXPORT("kernel32.dll", "IsDBCSLeadByteEx", k32n_IsDBCSLeadByteEx);

/* ANSI string to a malloc'd UTF-16 string of exactly len units plus a
 * terminator; len < 0 means null-terminated (terminator included in *outlen). */
static WCHAR *widen(LPCSTR a, int len, int *outlen)
{
    if (len < 0)
        len = (int)strlen(a) + 1;
    WCHAR *w = malloc((size_t)(len + 1) * sizeof(WCHAR));
    if (!w)
        return NULL;
    for (int i = 0; i < len; i++)
        w[i] = rl_cp1252_to_wc((unsigned char)a[i]);
    w[len] = 0;
    *outlen = len;
    return w;
}

/* ------------------------------------------------------------------ */
/* Character classification                                            */
/* ------------------------------------------------------------------ */

#define C1_UPPER   0x001
#define C1_LOWER   0x002
#define C1_DIGIT   0x004
#define C1_SPACE   0x008
#define C1_PUNCT   0x010
#define C1_CNTRL   0x020
#define C1_BLANK   0x040
#define C1_XDIGIT  0x080
#define C1_ALPHA   0x100
#define C1_DEFINED 0x200

#define CT_CTYPE1 1
#define CT_CTYPE2 2
#define CT_CTYPE3 4

static WORD ctype1(WCHAR c)
{
    if (c < 0x20 || c == 0x7f) {
        if (c == 9)
            return C1_SPACE | C1_BLANK | C1_CNTRL;
        if (c >= 0x0a && c <= 0x0d)
            return C1_SPACE | C1_CNTRL;
        return C1_CNTRL;
    }
    if (c == 0x20)
        return C1_SPACE | C1_BLANK;
    if (c < 0x80) {
        if (c >= '0' && c <= '9')
            return C1_DIGIT | C1_XDIGIT;
        if (c >= 'A' && c <= 'Z')
            return C1_UPPER | C1_ALPHA | (c <= 'F' ? C1_XDIGIT : 0);
        if (c >= 'a' && c <= 'z')
            return C1_LOWER | C1_ALPHA | (c <= 'f' ? C1_XDIGIT : 0);
        return C1_PUNCT;
    }
    if (c < 0xa0)
        return C1_CNTRL;
    if (c == 0xa0)
        return C1_SPACE | C1_BLANK;
    if (c == 0xaa || c == 0xba || c == 0xb5)
        return C1_LOWER | C1_ALPHA;
    if (c == 0xb2 || c == 0xb3 || c == 0xb9)
        return C1_DIGIT;
    if (c < 0xc0 || c == 0xd7 || c == 0xf7)
        return C1_PUNCT;
    if ((c >= 0xc0 && c < 0x250) || (c >= 0x370 && c < 0x530)) {
        if (rl_towlower(c) != c)
            return C1_UPPER | C1_ALPHA;
        if (rl_towupper(c) != c)
            return C1_LOWER | C1_ALPHA;
        return c < 0x250 ? (C1_LOWER | C1_ALPHA) : C1_ALPHA;   /* ß, ĸ, ŉ, ſ */
    }
    if (c >= 0x300 && c < 0x370)
        return C1_DEFINED;                       /* combining marks */
    if ((c >= 0x2000 && c <= 0x200a) || c == 0x3000 || c == 0x1680)
        return C1_SPACE | C1_BLANK;
    if (c == 0x2028 || c == 0x2029)
        return C1_SPACE;
    if ((c >= 0x2010 && c <= 0x2027) || (c >= 0x2030 && c <= 0x205e) || (c >= 0x3001 && c <= 0x3003))
        return C1_PUNCT;
    if (c >= 0xff10 && c <= 0xff19)
        return C1_DIGIT;
    if ((c >= 0x3040 && c <= 0x30ff) || (c >= 0x4e00 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7a3))
        return C1_ALPHA;
    if (c >= 0xd800 && c < 0xe000)
        return 0;
    return C1_DEFINED;
}

static WORD ctype2(WCHAR c)
{
    WORD t = ctype1(c);
    if (c == ' ' || c == 0x0c || c == 0x0d || c == 0xa0)
        return 0x0a;                             /* C2_WHITESPACE */
    if (c == '\t' || c == 0x0b || c == 0x1f)
        return 0x09;                             /* C2_SEGMENTSEPARATOR */
    if (c == '\n' || c == 0x1c || c == 0x1d || c == 0x1e || c == 0x85)
        return 0x08;                             /* C2_BLOCKSEPARATOR */
    if (t & C1_ALPHA)
        return 0x01;                             /* C2_LEFTTORIGHT */
    if (t & C1_DIGIT)
        return 0x03;                             /* C2_EUROPENUMBER */
    if (t & C1_CNTRL)
        return c < 0x09 || (c >= 0x0e && c < 0x20) ? 0x01 : 0x00;
    switch (c) {
    case '+': case '-':
        return 0x04;                             /* C2_EUROPESEPARATOR */
    case '#': case '$': case '%': case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xb0: case 0xb1:
        return 0x05;                             /* C2_EUROPETERMINATOR */
    case ',': case '.': case '/': case ':':
        return 0x07;                             /* C2_COMMONSEPARATOR */
    }
    return 0x0b;                                 /* C2_OTHERNEUTRAL */
}

static WORD ctype3(WCHAR c)
{
    WORD t = ctype1(c);
    if (c >= 0x300 && c < 0x370)
        return 0x01 | 0x02;                      /* C3_NONSPACING | C3_DIACRITIC */
    if (c == '^' || c == '`' || c == 0xa8 || c == 0xaf || c == 0xb4 || c == 0xb8)
        return 0x02 | 0x08;                      /* C3_DIACRITIC | C3_SYMBOL */
    if (t & C1_ALPHA)
        return (c >= 0x3040 && c <= 0x309f) ? 0x20 | 0x8000 :
               (c >= 0x30a0 && c <= 0x30ff) ? 0x10 | 0x8000 :
               (c >= 0x4e00 && c <= 0x9fff) ? 0x100 | 0x8000 : 0x8000;   /* C3_ALPHA, ideograph, kana */
    if (c == '-' || c == '\'')
        return 0x400;                            /* C3_LEXICAL */
    if (c == '$' || c == '+' || c == '<' || c == '=' || c == '>' || c == '|' || c == '~' ||
        (c >= 0xa2 && c <= 0xa9) || c == 0xac || c == 0xae || c == 0xb0 || c == 0xb1 || c == 0xd7 || c == 0xf7)
        return 0x08;                             /* C3_SYMBOL */
    return 0;
}

static BOOL string_type_w(DWORD type, LPCWSTR src, int cch, LPWORD out)
{
    if (!src || !out || cch == 0 || (type != CT_CTYPE1 && type != CT_CTYPE2 && type != CT_CTYPE3)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (cch < 0)
        cch = (int)rl_wcslen(src) + 1;
    for (int i = 0; i < cch; i++)
        out[i] = type == CT_CTYPE1 ? ctype1(src[i]) : type == CT_CTYPE2 ? ctype2(src[i]) : ctype3(src[i]);
    return TRUE;
}

static BOOL WINAPI k32n_GetStringTypeW(DWORD type, LPCWSTR src, int cch, LPWORD out)
{
    return string_type_w(type, src, cch, out);
}
RL_EXPORT("kernel32.dll", "GetStringTypeW", k32n_GetStringTypeW);

static BOOL WINAPI k32n_GetStringTypeExW(LCID lcid, DWORD type, LPCWSTR src, int cch, LPWORD out)
{
    return string_type_w(type, src, cch, out);
}
RL_EXPORT("kernel32.dll", "GetStringTypeExW", k32n_GetStringTypeExW);

static BOOL WINAPI k32n_GetStringTypeA(LCID lcid, DWORD type, LPCSTR src, int cch, LPWORD out)
{
    if (!src || !out || cch == 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    int n;
    WCHAR *w = widen(src, cch, &n);
    if (!w) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    BOOL ok = string_type_w(type, w, n, out);
    free(w);
    return ok;
}
RL_EXPORT("kernel32.dll", "GetStringTypeA", k32n_GetStringTypeA);
RL_EXPORT("kernel32.dll", "GetStringTypeExA", k32n_GetStringTypeA);

/* ------------------------------------------------------------------ */
/* String comparison and mapping                                       */
/* ------------------------------------------------------------------ */

#define NORM_IGNORECASE      0x00000001
#define NORM_IGNORENONSPACE  0x00000002
#define NORM_IGNORESYMBOLS   0x00000004
#define SORT_STRINGSORT      0x00001000
#define NORM_IGNOREKANATYPE  0x00010000
#define NORM_IGNOREWIDTH     0x00020000
#define COMPARE_VALID_FLAGS  (NORM_IGNORECASE | NORM_IGNORENONSPACE | NORM_IGNORESYMBOLS | \
                              SORT_STRINGSORT | NORM_IGNOREKANATYPE | NORM_IGNOREWIDTH)

#define LCMAP_LOWERCASE 0x00000100
#define LCMAP_UPPERCASE 0x00000200
#define LCMAP_SORTKEY   0x00000400
#define LCMAP_BYTEREV   0x00000800

#define CSTR_LESS_THAN    1
#define CSTR_EQUAL        2
#define CSTR_GREATER_THAN 3

/* Primary sort weight: symbols by code point, then digits, then letters
 * with case folded. */
static uint32_t primary_weight(WCHAR c)
{
    WORD t = ctype1(c);
    if (t & C1_ALPHA)
        return 0x20000u | rl_towlower(c);
    if (t & C1_DIGIT)
        return 0x10000u | c;
    return c;
}

static int ignorable(WCHAR c, DWORD flags)
{
    return (flags & NORM_IGNORESYMBOLS) && (ctype1(c) & (C1_PUNCT | C1_SPACE));
}

static int case_rank(WCHAR c)
{
    return (ctype1(c) & C1_UPPER) ? 1 : 0;       /* lower case sorts first */
}

/* Returns -1, 0 or 1. */
static int compare_w(const WCHAR *a, int la, const WCHAR *b, int lb, DWORD flags)
{
    int i = 0, j = 0, tertiary = 0;
    for (;;) {
        while (i < la && ignorable(a[i], flags))
            i++;
        while (j < lb && ignorable(b[j], flags))
            j++;
        if (i >= la || j >= lb)
            break;
        uint32_t wa = primary_weight(a[i]), wb = primary_weight(b[j]);
        if (wa != wb)
            return wa < wb ? -1 : 1;
        if (!tertiary && !(flags & NORM_IGNORECASE)) {
            int ra = case_rank(a[i]), rb = case_rank(b[j]);
            if (ra != rb)
                tertiary = ra < rb ? -1 : 1;
        }
        i++;
        j++;
    }
    if (i < la)
        return 1;
    if (j < lb)
        return -1;
    return tertiary;
}

static int compare_string_w(DWORD flags, LPCWSTR s1, int n1, LPCWSTR s2, int n2)
{
    if (!s1 || !s2) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (flags & ~(DWORD)COMPARE_VALID_FLAGS) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return 0;
    }
    if (n1 < 0)
        n1 = (int)rl_wcslen(s1);
    if (n2 < 0)
        n2 = (int)rl_wcslen(s2);
    return CSTR_EQUAL + compare_w(s1, n1, s2, n2, flags);
}

static int WINAPI k32n_CompareStringW(LCID lcid, DWORD flags, LPCWSTR s1, int n1, LPCWSTR s2, int n2)
{
    return compare_string_w(flags, s1, n1, s2, n2);
}
RL_EXPORT("kernel32.dll", "CompareStringW", k32n_CompareStringW);

static int compare_string_a(DWORD flags, LPCSTR s1, int n1, LPCSTR s2, int n2)
{
    if (!s1 || !s2) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    int l1, l2;
    WCHAR *w1 = widen(s1, n1 < 0 ? (int)strlen(s1) : n1, &l1);
    WCHAR *w2 = widen(s2, n2 < 0 ? (int)strlen(s2) : n2, &l2);
    int r = 0;
    if (w1 && w2)
        r = compare_string_w(flags, w1, l1, w2, l2);
    else
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    free(w1);
    free(w2);
    return r;
}

static int WINAPI k32n_CompareStringA(LCID lcid, DWORD flags, LPCSTR s1, int n1, LPCSTR s2, int n2)
{
    return compare_string_a(flags, s1, n1, s2, n2);
}
RL_EXPORT("kernel32.dll", "CompareStringA", k32n_CompareStringA);

/* Sort key: 3 bytes per primary weight (base-250 digits, never 0 or 1),
 * 0x01, one case byte per char, 0x01, 0x00. So memcmp/strcmp on keys orders
 * like CompareString. Returns the key length including the terminator. */
static int sortkey(const WCHAR *s, int len, DWORD flags, unsigned char *out, int cap)
{
    int n = 0, over = 0;
#define KPUT(b) do { if (n < cap) out[n] = (unsigned char)(b); else over = 1; n++; } while (0)
    for (int i = 0; i < len; i++) {
        if (ignorable(s[i], flags))
            continue;
        uint32_t w = primary_weight(s[i]);
        KPUT(2 + w / 62500);
        KPUT(2 + (w / 250) % 250);
        KPUT(2 + w % 250);
    }
    KPUT(1);
    for (int i = 0; i < len; i++) {
        if (ignorable(s[i], flags))
            continue;
        KPUT((flags & NORM_IGNORECASE) ? 2 : 2 + case_rank(s[i]));
    }
    KPUT(1);
    KPUT(0);
#undef KPUT
    return over ? -n : n;
}

static WCHAR map_case(WCHAR c, DWORD flags)
{
    if (flags & LCMAP_UPPERCASE)
        return rl_towupper(c);
    if (flags & LCMAP_LOWERCASE)
        return rl_towlower(c);
    return c;
}

static BOOL lcmap_flags_ok(DWORD flags)
{
    if ((flags & LCMAP_LOWERCASE) && (flags & LCMAP_UPPERCASE))
        return FALSE;
    if ((flags & LCMAP_SORTKEY) && (flags & (LCMAP_LOWERCASE | LCMAP_UPPERCASE)))
        return FALSE;
    return TRUE;
}

static int WINAPI k32n_LCMapStringW(LCID lcid, DWORD flags, LPCWSTR src, int srclen, LPWSTR dst, int dstlen)
{
    if (!src || !srclen || dstlen < 0 || (dstlen > 0 && !dst)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (!lcmap_flags_ok(flags)) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return 0;
    }
    if (flags & LCMAP_SORTKEY) {
        if (srclen < 0)
            srclen = (int)rl_wcslen(src);
        if (dst && src == dst) {
            rl_set_last_error(ERROR_INVALID_PARAMETER);
            return 0;
        }
        int r = sortkey(src, srclen, flags & COMPARE_VALID_FLAGS, (unsigned char *)dst, dstlen);
        return sink_result(r < 0 ? -r : r, r < 0, dstlen);
    }
    if (srclen < 0)
        srclen = (int)rl_wcslen(src) + 1;
    wsink s = { dst, dstlen, 0, 0 };
    for (int i = 0; i < srclen; i++)
        wput(&s, map_case(src[i], flags));
    return sink_result(s.n, s.over, dstlen);
}
RL_EXPORT("kernel32.dll", "LCMapStringW", k32n_LCMapStringW);

static int WINAPI k32n_LCMapStringA(LCID lcid, DWORD flags, LPCSTR src, int srclen, LPSTR dst, int dstlen)
{
    if (!src || !srclen || dstlen < 0 || (dstlen > 0 && !dst)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (!lcmap_flags_ok(flags)) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return 0;
    }
    int n;
    WCHAR *w = widen(src, srclen, &n);
    if (!w) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    int r;
    if (flags & LCMAP_SORTKEY) {
        int len = srclen < 0 ? n - 1 : n;
        int k = sortkey(w, len, flags & COMPARE_VALID_FLAGS, (unsigned char *)dst, dstlen);
        r = sink_result(k < 0 ? -k : k, k < 0, dstlen);
    } else {
        bsink s = { (unsigned char *)dst, dstlen, 0, 0 };
        for (int i = 0; i < n; i++) {
            int b = rl_wc_to_cp1252(map_case(w[i], flags));
            bput(&s, b < 0 ? '?' : (unsigned char)b);
        }
        r = sink_result(s.n, s.over, dstlen);
    }
    free(w);
    return r;
}
RL_EXPORT("kernel32.dll", "LCMapStringA", k32n_LCMapStringA);

/* ------------------------------------------------------------------ */
/* lstr* helpers                                                       */
/* ------------------------------------------------------------------ */

static int WINAPI k32n_lstrlenA(LPCSTR s) { return s ? (int)strlen(s) : 0; }
RL_EXPORT("kernel32.dll", "lstrlenA", k32n_lstrlenA);

static int WINAPI k32n_lstrlenW(LPCWSTR s) { return s ? (int)rl_wcslen(s) : 0; }
RL_EXPORT("kernel32.dll", "lstrlenW", k32n_lstrlenW);

static LPSTR WINAPI k32n_lstrcpyA(LPSTR d, LPCSTR s)
{
    if (!d || !s)
        return NULL;
    return strcpy(d, s);
}
RL_EXPORT("kernel32.dll", "lstrcpyA", k32n_lstrcpyA);

static LPWSTR WINAPI k32n_lstrcpyW(LPWSTR d, LPCWSTR s)
{
    if (!d || !s)
        return NULL;
    return rl_wcscpy(d, s);
}
RL_EXPORT("kernel32.dll", "lstrcpyW", k32n_lstrcpyW);

static LPSTR WINAPI k32n_lstrcpynA(LPSTR d, LPCSTR s, int max)
{
    if (!d || !s || max <= 0)
        return NULL;
    size_t n = strnlen(s, (size_t)max - 1);
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}
RL_EXPORT("kernel32.dll", "lstrcpynA", k32n_lstrcpynA);

static LPWSTR WINAPI k32n_lstrcpynW(LPWSTR d, LPCWSTR s, int max)
{
    if (!d || !s || max <= 0)
        return NULL;
    return rl_wcsncpy_z(d, s, (size_t)max);
}
RL_EXPORT("kernel32.dll", "lstrcpynW", k32n_lstrcpynW);

static LPSTR WINAPI k32n_lstrcatA(LPSTR d, LPCSTR s)
{
    if (!d || !s)
        return NULL;
    return strcat(d, s);
}
RL_EXPORT("kernel32.dll", "lstrcatA", k32n_lstrcatA);

static LPWSTR WINAPI k32n_lstrcatW(LPWSTR d, LPCWSTR s)
{
    if (!d || !s)
        return NULL;
    rl_wcscpy(d + rl_wcslen(d), s);
    return d;
}
RL_EXPORT("kernel32.dll", "lstrcatW", k32n_lstrcatW);

/* lstrcmp returns CompareString - 2: -1, 0 or 1. */
static int lstrcmp_a(LPCSTR a, LPCSTR b, DWORD flags)
{
    if (!a || !b)
        return a == b ? 0 : (a ? 1 : -1);
    int r = compare_string_a(flags, a, -1, b, -1);
    return r ? r - CSTR_EQUAL : 0;
}

static int lstrcmp_w(LPCWSTR a, LPCWSTR b, DWORD flags)
{
    if (!a || !b)
        return a == b ? 0 : (a ? 1 : -1);
    int r = compare_string_w(flags, a, -1, b, -1);
    return r ? r - CSTR_EQUAL : 0;
}

static int WINAPI k32n_lstrcmpA(LPCSTR a, LPCSTR b) { return lstrcmp_a(a, b, 0); }
RL_EXPORT("kernel32.dll", "lstrcmpA", k32n_lstrcmpA);
static int WINAPI k32n_lstrcmpiA(LPCSTR a, LPCSTR b) { return lstrcmp_a(a, b, NORM_IGNORECASE); }
RL_EXPORT("kernel32.dll", "lstrcmpiA", k32n_lstrcmpiA);
static int WINAPI k32n_lstrcmpW(LPCWSTR a, LPCWSTR b) { return lstrcmp_w(a, b, 0); }
RL_EXPORT("kernel32.dll", "lstrcmpW", k32n_lstrcmpW);
static int WINAPI k32n_lstrcmpiW(LPCWSTR a, LPCWSTR b) { return lstrcmp_w(a, b, NORM_IGNORECASE); }
RL_EXPORT("kernel32.dll", "lstrcmpiW", k32n_lstrcmpiW);

/* ------------------------------------------------------------------ */
/* Locale                                                              */
/* ------------------------------------------------------------------ */

#define LOCALE_NOUSEROVERRIDE 0x80000000u
#define LOCALE_USE_CP_ACP     0x40000000u
#define LOCALE_RETURN_NUMBER  0x20000000u

#define RL_LCID 0x0409
#define LANG_USER_DEFAULT   0x0400
#define LANG_SYSTEM_DEFAULT 0x0800

/* Only the US English locale exists; the "default" LCIDs alias it. */
static int locale_valid(LCID l)
{
    return l == 0 || l == LANG_USER_DEFAULT || l == LANG_SYSTEM_DEFAULT || l == RL_LCID ||
           l == 0x7f /* LOCALE_INVARIANT */ || l == 0x0c00 /* custom default */;
}

static const char *const day_names[7] = {
    "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" };
static const char *const day_abbrevs[7] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
static const char *const month_names[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December" };
static const char *const month_abbrevs[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

struct lc_entry { DWORD type; const char *val; int number; };   /* number: numeric (LOCALE_I*) type */

static const struct lc_entry lc_table[] = {
    { 0x0001, "0409", 1 },                      /* ILANGUAGE */
    { 0x0002, "English (United States)", 0 },   /* SLANGUAGE */
    { 0x0003, "ENU", 0 },                       /* SABBREVLANGNAME */
    { 0x0004, "English", 0 },                   /* SNATIVELANGNAME */
    { 0x0005, "1", 1 },                         /* ICOUNTRY */
    { 0x0006, "United States", 0 },             /* SCOUNTRY */
    { 0x0007, "USA", 0 },                       /* SABBREVCTRYNAME */
    { 0x0008, "United States", 0 },             /* SNATIVECTRYNAME */
    { 0x0009, "0409", 1 },                      /* IDEFAULTLANGUAGE */
    { 0x000a, "1", 1 },                         /* IDEFAULTCOUNTRY */
    { 0x000b, "437", 1 },                       /* IDEFAULTCODEPAGE */
    { 0x000c, ",", 0 },                         /* SLIST */
    { 0x000d, "1", 1 },                         /* IMEASURE */
    { 0x000e, ".", 0 },                         /* SDECIMAL */
    { 0x000f, ",", 0 },                         /* STHOUSAND */
    { 0x0010, "3;0", 0 },                       /* SGROUPING */
    { 0x0011, "2", 1 },                         /* IDIGITS */
    { 0x0012, "1", 1 },                         /* ILZERO */
    { 0x0013, "0123456789", 0 },                /* SNATIVEDIGITS */
    { 0x0014, "$", 0 },                         /* SCURRENCY */
    { 0x0015, "USD", 0 },                       /* SINTLSYMBOL */
    { 0x0016, ".", 0 },                         /* SMONDECIMALSEP */
    { 0x0017, ",", 0 },                         /* SMONTHOUSANDSEP */
    { 0x0018, "3;0", 0 },                       /* SMONGROUPING */
    { 0x0019, "2", 1 },                         /* ICURRDIGITS */
    { 0x001a, "2", 1 },                         /* IINTLCURRDIGITS */
    { 0x001b, "0", 1 },                         /* ICURRENCY */
    { 0x001c, "0", 1 },                         /* INEGCURR */
    { 0x001d, "/", 0 },                         /* SDATE */
    { 0x001e, ":", 0 },                         /* STIME */
    { 0x001f, "M/d/yyyy", 0 },                  /* SSHORTDATE */
    { 0x0020, "dddd, MMMM dd, yyyy", 0 },       /* SLONGDATE */
    { 0x0021, "0", 1 },                         /* IDATE */
    { 0x0022, "0", 1 },                         /* ILDATE */
    { 0x0023, "0", 1 },                         /* ITIME */
    { 0x0024, "1", 1 },                         /* ICENTURY */
    { 0x0025, "0", 1 },                         /* ITLZERO */
    { 0x0026, "0", 1 },                         /* IDAYLZERO */
    { 0x0027, "0", 1 },                         /* IMONLZERO */
    { 0x0028, "AM", 0 },                        /* S1159 */
    { 0x0029, "PM", 0 },                        /* S2359 */
    { 0x0050, "", 0 },                          /* SPOSITIVESIGN */
    { 0x0051, "-", 0 },                         /* SNEGATIVESIGN */
    { 0x0052, "3", 1 },                         /* IPOSSIGNPOSN */
    { 0x0053, "0", 1 },                         /* INEGSIGNPOSN */
    { 0x0054, "1", 1 },                         /* IPOSSYMPRECEDES */
    { 0x0055, "0", 1 },                         /* IPOSSEPBYSPACE */
    { 0x0056, "1", 1 },                         /* INEGSYMPRECEDES */
    { 0x0057, "0", 1 },                         /* INEGSEPBYSPACE */
    { 0x0059, "en", 0 },                        /* SISO639LANGNAME */
    { 0x005a, "US", 0 },                        /* SISO3166CTRYNAME */
    { 0x1001, "English", 0 },                   /* SENGLANGUAGE */
    { 0x1002, "United States", 0 },             /* SENGCOUNTRY */
    { 0x1003, "h:mm:ss tt", 0 },                /* STIMEFORMAT */
    { 0x1004, "1252", 1 },                      /* IDEFAULTANSICODEPAGE */
    { 0x1005, "0", 1 },                         /* ITIMEMARKPOSN */
    { 0x1006, "MMMM, yyyy", 0 },                /* SYEARMONTH */
    { 0x1007, "US Dollar", 0 },                 /* SENGCURRNAME */
    { 0x1008, "US Dollar", 0 },                 /* SNATIVECURRNAME */
    { 0x1009, "1", 1 },                         /* ICALENDARTYPE */
    { 0x100a, "1", 1 },                         /* IPAPERSIZE (letter) */
    { 0x100b, "0", 1 },                         /* IOPTIONALCALENDAR */
    { 0x100c, "6", 1 },                         /* IFIRSTDAYOFWEEK (Sunday) */
    { 0x100d, "0", 1 },                         /* IFIRSTWEEKOFYEAR */
    { 0x100e, "", 0 },                          /* SMONTHNAME13 */
    { 0x100f, "", 0 },                          /* SABBREVMONTHNAME13 */
    { 0x1010, "1", 1 },                         /* INEGNUMBER */
    { 0x1011, "10000", 1 },                     /* IDEFAULTMACCODEPAGE */
    { 0x1013, "Default", 0 },                   /* SSORTNAME */
    { 0x1014, "1", 1 },                         /* IDIGITSUBSTITUTION */
};

static const char *locale_string(DWORD t, int *number)
{
    *number = 0;
    if (t >= 0x2a && t <= 0x30)
        return day_names[t - 0x2a];
    if (t >= 0x31 && t <= 0x37)
        return day_abbrevs[t - 0x31];
    if (t >= 0x38 && t <= 0x43)
        return month_names[t - 0x38];
    if (t >= 0x44 && t <= 0x4f)
        return month_abbrevs[t - 0x44];
    for (size_t i = 0; i < sizeof lc_table / sizeof lc_table[0]; i++) {
        if (lc_table[i].type == t) {
            *number = lc_table[i].number;
            return lc_table[i].val;
        }
    }
    return NULL;
}

static int locale_info(LCID lcid, DWORD lctype, void *buf, int cch, int wide)
{
    if (!locale_valid(lcid) || cch < 0 || (cch > 0 && !buf)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    DWORD type = lctype & 0x0fffffffu;
    int number;
    const char *s = locale_string(type, &number);
    if (!s) {
        TRACE("GetLocaleInfo: unknown LCTYPE 0x%x", lctype);
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return 0;
    }
    if (lctype & LOCALE_RETURN_NUMBER) {
        if (!number) {
            rl_set_last_error(ERROR_INVALID_FLAGS);
            return 0;
        }
        /* ILANGUAGE and IDEFAULTLANGUAGE are hex strings ("0409"). */
        DWORD v = (DWORD)strtoul(s, NULL, (type == 0x1 || type == 0x9) ? 16 : 10);
        int need = wide ? 2 : 4;
        if (cch == 0)
            return need;
        if (cch < need) {
            rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }
        memcpy(buf, &v, sizeof v);
        return need;
    }
    int len = (int)strlen(s), need = len + 1;
    if (cch == 0)
        return need;
    if (cch < need) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    if (wide) {
        WCHAR *w = buf;
        for (int i = 0; i <= len; i++)
            w[i] = (unsigned char)s[i];
    } else {
        memcpy(buf, s, (size_t)need);
    }
    return need;
}

static int WINAPI k32n_GetLocaleInfoA(LCID lcid, DWORD type, LPSTR buf, int cch)
{
    return locale_info(lcid, type, buf, cch, 0);
}
RL_EXPORT("kernel32.dll", "GetLocaleInfoA", k32n_GetLocaleInfoA);

static int WINAPI k32n_GetLocaleInfoW(LCID lcid, DWORD type, LPWSTR buf, int cch)
{
    return locale_info(lcid, type, buf, cch, 1);
}
RL_EXPORT("kernel32.dll", "GetLocaleInfoW", k32n_GetLocaleInfoW);

/* LANGID results are WORDs; return them zero-extended in eax. */
static DWORD WINAPI k32n_GetUserDefaultLangID(void) { return RL_LCID; }
RL_EXPORT("kernel32.dll", "GetUserDefaultLangID", k32n_GetUserDefaultLangID);
RL_EXPORT("kernel32.dll", "GetSystemDefaultLangID", k32n_GetUserDefaultLangID);
RL_EXPORT("kernel32.dll", "GetUserDefaultUILanguage", k32n_GetUserDefaultLangID);
RL_EXPORT("kernel32.dll", "GetSystemDefaultUILanguage", k32n_GetUserDefaultLangID);

static LCID WINAPI k32n_GetUserDefaultLCID(void) { return RL_LCID; }
RL_EXPORT("kernel32.dll", "GetUserDefaultLCID", k32n_GetUserDefaultLCID);
RL_EXPORT("kernel32.dll", "GetSystemDefaultLCID", k32n_GetUserDefaultLCID);

/* One locale per process is enough: nothing else can be selected. */
static LCID thread_locale = RL_LCID;

static LCID WINAPI k32n_GetThreadLocale(void) { return thread_locale; }
RL_EXPORT("kernel32.dll", "GetThreadLocale", k32n_GetThreadLocale);

static BOOL WINAPI k32n_SetThreadLocale(LCID lcid)
{
    if (!locale_valid(lcid)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    thread_locale = (lcid == 0 || lcid == LANG_USER_DEFAULT || lcid == LANG_SYSTEM_DEFAULT) ? RL_LCID : lcid;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetThreadLocale", k32n_SetThreadLocale);

static BOOL WINAPI k32n_IsValidLocale(LCID lcid, DWORD flags)
{
    if (flags & ~3u) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return FALSE;
    }
    return locale_valid(lcid) && lcid != 0;
}
RL_EXPORT("kernel32.dll", "IsValidLocale", k32n_IsValidLocale);

static BOOL WINAPI k32n_EnumSystemLocalesA(BOOL (CALLBACK *proc)(LPSTR), DWORD flags)
{
    if (!proc || (flags & ~7u) || !flags) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    char id[] = "00000409";
    proc(id);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "EnumSystemLocalesA", k32n_EnumSystemLocalesA);

static BOOL WINAPI k32n_EnumSystemLocalesW(BOOL (CALLBACK *proc)(LPWSTR), DWORD flags)
{
    if (!proc || (flags & ~7u) || !flags) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    WCHAR id[] = { '0', '0', '0', '0', '0', '4', '0', '9', 0 };
    proc(id);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "EnumSystemLocalesW", k32n_EnumSystemLocalesW);

/* ------------------------------------------------------------------ */
/* Date, time, number and currency formatting                          */
/* ------------------------------------------------------------------ */

#define FMT_MAX 512

typedef struct { WCHAR *p; int n; } fbuf;   /* fixed buffer; overflow truncates */

static void fput(fbuf *b, WCHAR c)
{
    if (b->n < FMT_MAX - 1)
        b->p[b->n++] = c;
}

static void fputs_a(fbuf *b, const char *s)
{
    while (*s)
        fput(b, (unsigned char)*s++);
}

static void fputs_w(fbuf *b, const WCHAR *s)
{
    while (*s)
        fput(b, *s++);
}

static void fput_num(fbuf *b, unsigned v, int width)
{
    char tmp[16];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    for (int i = n; i < width; i++)
        fput(b, '0');
    while (n)
        fput(b, (unsigned char)tmp[--n]);
}

/* Days since 1970-01-01 of a proleptic Gregorian date (Hinnant's algorithm). */
static int64_t civil_days(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static int days_in_month(int y, int m)
{
    static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0))
        return 29;
    return dm[m - 1];
}

static void now_systemtime(SYSTEMTIME *st)
{
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    st->wYear = (WORD)(tm.tm_year + 1900);
    st->wMonth = (WORD)(tm.tm_mon + 1);
    st->wDayOfWeek = (WORD)tm.tm_wday;
    st->wDay = (WORD)tm.tm_mday;
    st->wHour = (WORD)tm.tm_hour;
    st->wMinute = (WORD)tm.tm_min;
    st->wSecond = (WORD)tm.tm_sec;
    st->wMilliseconds = (WORD)(ts.tv_nsec / 1000000);
}

/* Expands a Windows date or time picture ("dddd, MMMM dd, yyyy",
 * "h:mm:ss tt") with 'quoted' literals. Date and time letters are only
 * special in their own kind of picture. */
static void format_picture(fbuf *b, const WCHAR *fmt, const SYSTEMTIME *st, int is_time)
{
    int dow = (int)((civil_days(st->wYear, st->wMonth, st->wDay) % 7 + 11) % 7);   /* 0 = Sunday */
    int h12 = st->wHour % 12 ? st->wHour % 12 : 12;
    for (int i = 0; fmt[i];) {
        WCHAR c = fmt[i];
        if (c == '\'') {
            if (fmt[i + 1] == '\'') {
                fput(b, '\'');
                i += 2;
                continue;
            }
            for (i++; fmt[i]; ) {
                if (fmt[i] == '\'') {
                    if (fmt[i + 1] == '\'') {
                        fput(b, '\'');
                        i += 2;
                        continue;
                    }
                    i++;
                    break;
                }
                fput(b, fmt[i++]);
            }
            continue;
        }
        int run = 1;
        while (fmt[i + run] == c)
            run++;
        int handled = 1;
        if (!is_time && c == 'd') {
            if (run <= 2)
                fput_num(b, st->wDay, run == 2 ? 2 : 0);
            else
                fputs_a(b, run == 3 ? day_abbrevs[(dow + 6) % 7] : day_names[(dow + 6) % 7]);
        } else if (!is_time && c == 'M') {
            if (run <= 2)
                fput_num(b, st->wMonth, run == 2 ? 2 : 0);
            else
                fputs_a(b, run == 3 ? month_abbrevs[st->wMonth - 1] : month_names[st->wMonth - 1]);
        } else if (!is_time && c == 'y') {
            if (run <= 2)
                fput_num(b, st->wYear % 100, run == 2 ? 2 : 0);
            else
                fput_num(b, st->wYear, 4);
        } else if (!is_time && c == 'g') {
            fputs_a(b, "A.D.");
        } else if (is_time && c == 'h') {
            fput_num(b, (unsigned)h12, run >= 2 ? 2 : 0);
        } else if (is_time && c == 'H') {
            fput_num(b, st->wHour, run >= 2 ? 2 : 0);
        } else if (is_time && c == 'm') {
            fput_num(b, st->wMinute, run >= 2 ? 2 : 0);
        } else if (is_time && c == 's') {
            fput_num(b, st->wSecond, run >= 2 ? 2 : 0);
        } else if (is_time && c == 't') {
            const char *m = st->wHour < 12 ? "AM" : "PM";
            if (run == 1)
                fput(b, (unsigned char)m[0]);
            else
                fputs_a(b, m);
        } else {
            handled = 0;
        }
        if (handled) {
            i += run;
        } else {
            fput(b, c);
            i++;
        }
    }
    b->p[b->n] = 0;
}

/* Result of a W/A API: len chars plus the terminator, Windows size rules. */
static int ret_w(const WCHAR *s, int len, LPWSTR dst, int cch)
{
    int need = len + 1;
    if (cch == 0)
        return need;
    if (cch < need) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    memcpy(dst, s, (size_t)len * sizeof(WCHAR));
    dst[len] = 0;
    return need;
}

static int ret_a(const WCHAR *s, int len, LPSTR dst, int cch)
{
    int need = len + 1;
    if (cch == 0)
        return need;
    if (cch < need) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    for (int i = 0; i < len; i++) {
        int b = rl_wc_to_cp1252(s[i]);
        dst[i] = b < 0 ? '?' : (char)b;
    }
    dst[len] = 0;
    return need;
}

static int systemtime_valid(const SYSTEMTIME *t, int is_time)
{
    if (is_time)
        return t->wHour < 24 && t->wMinute < 60 && t->wSecond < 60 && t->wMilliseconds < 1000;
    return t->wYear >= 1601 && t->wYear <= 30827 && t->wMonth >= 1 && t->wMonth <= 12 &&
           t->wDay >= 1 && t->wDay <= days_in_month(t->wYear, t->wMonth);
}

#define DATE_SHORTDATE 1
#define DATE_LONGDATE  2
#define DATE_YEARMONTH 8
#define TIME_NOMINUTESORSECONDS 1
#define TIME_NOSECONDS          2
#define TIME_NOTIMEMARKER       4
#define TIME_FORCE24HOURFORMAT  8

/* Shared by the date and time APIs. fmt is null or a picture; the result
 * is placed in out (WCHAR[FMT_MAX]). Returns the length or -1 on error. */
static int format_time_api(LCID lcid, DWORD flags, const SYSTEMTIME *in, const WCHAR *fmt,
                           int is_time, WCHAR *out)
{
    SYSTEMTIME now;
    if (!locale_valid(lcid)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return -1;
    }
    flags &= ~LOCALE_NOUSEROVERRIDE;
    if (fmt && flags) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return -1;
    }
    if (!in) {
        now_systemtime(&now);
        in = &now;
    } else if (!systemtime_valid(in, is_time)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return -1;
    }
    static const char *const dflt_date[] = { "M/d/yyyy", "M/d/yyyy", "dddd, MMMM dd, yyyy" };
    WCHAR tmp[48];
    if (!fmt) {
        const char *p;
        if (is_time) {
            if (flags & ~(DWORD)(TIME_NOMINUTESORSECONDS | TIME_NOSECONDS | TIME_NOTIMEMARKER | TIME_FORCE24HOURFORMAT)) {
                rl_set_last_error(ERROR_INVALID_FLAGS);
                return -1;
            }
            int h24 = flags & TIME_FORCE24HOURFORMAT, mark = !h24 && !(flags & TIME_NOTIMEMARKER);
            if (flags & TIME_NOMINUTESORSECONDS)
                p = h24 ? "HH" : mark ? "h tt" : "h";
            else if (flags & TIME_NOSECONDS)
                p = h24 ? "HH:mm" : mark ? "h:mm tt" : "h:mm";
            else
                p = h24 ? "HH:mm:ss" : mark ? "h:mm:ss tt" : "h:mm:ss";
        } else {
            if (flags & DATE_YEARMONTH)
                p = "MMMM, yyyy";
            else if (flags & ~(DWORD)(DATE_SHORTDATE | DATE_LONGDATE | 0x4 | 0x10 | 0x20)) {
                rl_set_last_error(ERROR_INVALID_FLAGS);
                return -1;
            } else {
                p = dflt_date[flags & (DATE_SHORTDATE | DATE_LONGDATE)];
            }
        }
        int i = 0;
        for (; p[i]; i++)
            tmp[i] = (unsigned char)p[i];
        tmp[i] = 0;
        fmt = tmp;
    }
    fbuf b = { out, 0 };
    format_picture(&b, fmt, in, is_time);
    return b.n;
}

static WCHAR *wide_fmt(LPCSTR a)
{
    int n;
    return a ? widen(a, -1, &n) : NULL;
}

static int date_time_a(LCID lcid, DWORD flags, const SYSTEMTIME *t, LPCSTR fmt, LPSTR dst, int cch, int is_time)
{
    if (cch < 0 || (cch > 0 && !dst)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WCHAR *wf = wide_fmt(fmt), out[FMT_MAX];
    int n = format_time_api(lcid, flags, t, wf, is_time, out);
    free(wf);
    return n < 0 ? 0 : ret_a(out, n, dst, cch);
}

static int date_time_w(LCID lcid, DWORD flags, const SYSTEMTIME *t, LPCWSTR fmt, LPWSTR dst, int cch, int is_time)
{
    if (cch < 0 || (cch > 0 && !dst)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WCHAR out[FMT_MAX];
    int n = format_time_api(lcid, flags, t, fmt, is_time, out);
    return n < 0 ? 0 : ret_w(out, n, dst, cch);
}

static int WINAPI k32n_GetDateFormatA(LCID lcid, DWORD flags, const SYSTEMTIME *t, LPCSTR fmt, LPSTR dst, int cch)
{
    return date_time_a(lcid, flags, t, fmt, dst, cch, 0);
}
RL_EXPORT("kernel32.dll", "GetDateFormatA", k32n_GetDateFormatA);

static int WINAPI k32n_GetDateFormatW(LCID lcid, DWORD flags, const SYSTEMTIME *t, LPCWSTR fmt, LPWSTR dst, int cch)
{
    return date_time_w(lcid, flags, t, fmt, dst, cch, 0);
}
RL_EXPORT("kernel32.dll", "GetDateFormatW", k32n_GetDateFormatW);

static int WINAPI k32n_GetTimeFormatA(LCID lcid, DWORD flags, const SYSTEMTIME *t, LPCSTR fmt, LPSTR dst, int cch)
{
    return date_time_a(lcid, flags, t, fmt, dst, cch, 1);
}
RL_EXPORT("kernel32.dll", "GetTimeFormatA", k32n_GetTimeFormatA);

static int WINAPI k32n_GetTimeFormatW(LCID lcid, DWORD flags, const SYSTEMTIME *t, LPCWSTR fmt, LPWSTR dst, int cch)
{
    return date_time_w(lcid, flags, t, fmt, dst, cch, 1);
}
RL_EXPORT("kernel32.dll", "GetTimeFormatW", k32n_GetTimeFormatW);

/* ---- Numbers and currency ---- */

typedef struct {
    UINT digits, lzero, grouping, neg_order, pos_order;
    WCHAR dec[8], thou[8], symbol[8];
} numfmt;

static void copy_sep(WCHAR *dst, const WCHAR *src)
{
    rl_wcsncpy_z(dst, src, 8);
}

static void default_numfmt(numfmt *f, int currency)
{
    memset(f, 0, sizeof *f);
    f->digits = 2;
    f->lzero = 1;
    f->grouping = 3;
    f->dec[0] = '.';
    f->thou[0] = ',';
    f->symbol[0] = '$';
    f->neg_order = currency ? 0 : 1;
}

/* Parses "-123.456" and formats the magnitude with f's digits, grouping and
 * separators into out; *neg is set for a non-zero negative value. */
static int format_magnitude(const WCHAR *val, const numfmt *f, WCHAR *out, int *neg)
{
    char ip[128], fp[128];
    int ni = 0, nf = 0, i = 0, negative = 0, seen_dot = 0, ndig = 0;
    if (val[i] == '-') {
        negative = 1;
        i++;
    }
    for (; val[i]; i++) {
        if (val[i] >= '0' && val[i] <= '9') {
            ndig++;
            if (seen_dot ? nf < 127 : ni < 127) {
                if (seen_dot)
                    fp[nf++] = (char)val[i];
                else
                    ip[ni++] = (char)val[i];
            }
        } else if (val[i] == '.' && !seen_dot) {
            seen_dot = 1;
        } else {
            return -1;
        }
    }
    if (!ndig)
        return -1;
    /* Strip leading zeros, then round to f->digits places (half up). */
    int lead = 0;
    while (lead < ni - 1 && ip[lead] == '0')
        lead++;
    memmove(ip, ip + lead, (size_t)(ni - lead));
    ni -= lead;
    unsigned digits = f->digits > 9 ? 9 : f->digits;
    int carry = (unsigned)nf > digits && fp[digits] >= '5';
    if ((unsigned)nf > digits)
        nf = (int)digits;
    while ((unsigned)nf < digits)
        fp[nf++] = '0';
    for (int k = nf - 1; carry && k >= 0; k--) {
        if (fp[k] == '9')
            fp[k] = '0';
        else {
            fp[k]++;
            carry = 0;
        }
    }
    for (int k = ni - 1; carry && k >= 0; k--) {
        if (ip[k] == '9')
            ip[k] = '0';
        else {
            ip[k]++;
            carry = 0;
        }
    }
    if (carry) {
        memmove(ip + 1, ip, (size_t)ni);
        ip[0] = '1';
        ni++;
    }
    int zero = 1;
    for (int k = 0; k < ni; k++)
        zero &= ip[k] == '0';
    for (int k = 0; k < nf; k++)
        zero &= fp[k] == '0';
    *neg = negative && !zero;

    fbuf b = { out, 0 };
    /* Digits of f->grouping, leftmost first: the first is the rightmost
     * group's size, the last repeats unless it is 0 (no more grouping). */
    char gs[12];
    int gn = 0;
    for (unsigned g = f->grouping; g && gn < 12; g /= 10)
        gs[gn++] = (char)(g % 10);
    for (int x = 0, y = gn - 1; x < y; x++, y--) {
        char t = gs[x]; gs[x] = gs[y]; gs[y] = t;
    }
    int show_zero = !(ni == 1 && ip[0] == '0') || f->lzero || digits == 0;
    if (show_zero) {
        int sizes[130], ns = 0, remaining = ni, gi = 0;
        while (remaining > 0) {
            int g = gn ? gs[gi] : 0;
            if (g == 0 || g >= remaining) {
                sizes[ns++] = remaining;
                break;
            }
            sizes[ns++] = g;
            remaining -= g;
            if (gi + 1 < gn)
                gi++;
        }
        int pos = 0;
        for (int k = ns - 1; k >= 0; k--) {
            for (int q = 0; q < sizes[k]; q++)
                fput(&b, (unsigned char)ip[pos++]);
            if (k)
                fputs_w(&b, f->thou);
        }
    }
    if (digits) {
        fputs_w(&b, f->dec);
        for (int k = 0; k < nf; k++)
            fput(&b, (unsigned char)fp[k]);
    }
    b.p[b.n] = 0;
    return b.n;
}

/* Replaces 'N' in a template with the number and '$' with the symbol. */
static int apply_template(WCHAR *out, const char *tmpl, const WCHAR *num, const WCHAR *symbol)
{
    fbuf b = { out, 0 };
    for (; *tmpl; tmpl++) {
        if (*tmpl == 'N')
            fputs_w(&b, num);
        else if (*tmpl == '$')
            fputs_w(&b, symbol);
        else
            fput(&b, (unsigned char)*tmpl);
    }
    b.p[b.n] = 0;
    return b.n;
}

static int number_api(const WCHAR *val, const numfmt *f, int currency, WCHAR *out)
{
    static const char *const neg_num[5] = { "(N)", "-N", "- N", "N-", "N -" };
    static const char *const pos_cur[4] = { "$N", "N$", "$ N", "N $" };
    static const char *const neg_cur[16] = {
        "($N)", "-$N", "$-N", "$N-", "(N$)", "-N$", "N-$", "N$-",
        "-N $", "-$ N", "N $-", "$ N-", "$ -N", "N- $", "($ N)", "(N $)" };
    WCHAR mag[FMT_MAX];
    int neg;
    if (format_magnitude(val, f, mag, &neg) < 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return -1;
    }
    const char *t;
    if (currency)
        t = neg ? neg_cur[f->neg_order & 15] : pos_cur[f->pos_order & 3];
    else
        t = neg ? neg_num[f->neg_order > 4 ? 1 : f->neg_order] : "N";
    return apply_template(out, t, mag, f->symbol);
}

static int number_common(LCID lcid, DWORD flags, const WCHAR *val, const numfmt *given, int currency,
                         WCHAR *out)
{
    if (!locale_valid(lcid) || !val) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return -1;
    }
    if (given && (flags & ~LOCALE_NOUSEROVERRIDE)) {
        rl_set_last_error(ERROR_INVALID_FLAGS);
        return -1;
    }
    numfmt f;
    if (given)
        f = *given;
    else
        default_numfmt(&f, currency);
    return number_api(val, &f, currency, out);
}

static int WINAPI k32n_GetNumberFormatW(LCID lcid, DWORD flags, LPCWSTR val, const NUMBERFMTW *fmt,
                                        LPWSTR dst, int cch)
{
    if (cch < 0 || (cch > 0 && !dst)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    numfmt f, *pf = NULL;
    if (fmt) {
        default_numfmt(&f, 0);
        f.digits = fmt->NumDigits; f.lzero = fmt->LeadingZero; f.grouping = fmt->Grouping;
        f.neg_order = fmt->NegativeOrder;
        if (fmt->lpDecimalSep) copy_sep(f.dec, fmt->lpDecimalSep);
        if (fmt->lpThousandSep) copy_sep(f.thou, fmt->lpThousandSep);
        pf = &f;
    }
    WCHAR out[FMT_MAX];
    int n = number_common(lcid, flags, val, pf, 0, out);
    return n < 0 ? 0 : ret_w(out, n, dst, cch);
}
RL_EXPORT("kernel32.dll", "GetNumberFormatW", k32n_GetNumberFormatW);

static int WINAPI k32n_GetNumberFormatA(LCID lcid, DWORD flags, LPCSTR val, const NUMBERFMTA *fmt,
                                        LPSTR dst, int cch)
{
    if (cch < 0 || (cch > 0 && !dst) || !val) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    numfmt f, *pf = NULL;
    if (fmt) {
        WCHAR *d = wide_fmt(fmt->lpDecimalSep), *t = wide_fmt(fmt->lpThousandSep);
        default_numfmt(&f, 0);
        f.digits = fmt->NumDigits; f.lzero = fmt->LeadingZero; f.grouping = fmt->Grouping;
        f.neg_order = fmt->NegativeOrder;
        if (d) copy_sep(f.dec, d);
        if (t) copy_sep(f.thou, t);
        free(d);
        free(t);
        pf = &f;
    }
    WCHAR *wv = wide_fmt(val), out[FMT_MAX];
    int n = number_common(lcid, flags, wv, pf, 0, out);
    free(wv);
    return n < 0 ? 0 : ret_a(out, n, dst, cch);
}
RL_EXPORT("kernel32.dll", "GetNumberFormatA", k32n_GetNumberFormatA);

static int WINAPI k32n_GetCurrencyFormatW(LCID lcid, DWORD flags, LPCWSTR val, const CURRENCYFMTW *fmt,
                                          LPWSTR dst, int cch)
{
    if (cch < 0 || (cch > 0 && !dst)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    numfmt f, *pf = NULL;
    if (fmt) {
        default_numfmt(&f, 1);
        f.digits = fmt->NumDigits; f.lzero = fmt->LeadingZero; f.grouping = fmt->Grouping;
        f.neg_order = fmt->NegativeOrder; f.pos_order = fmt->PositiveOrder;
        if (fmt->lpDecimalSep) copy_sep(f.dec, fmt->lpDecimalSep);
        if (fmt->lpThousandSep) copy_sep(f.thou, fmt->lpThousandSep);
        if (fmt->lpCurrencySymbol) copy_sep(f.symbol, fmt->lpCurrencySymbol);
        pf = &f;
    }
    WCHAR out[FMT_MAX];
    int n = number_common(lcid, flags, val, pf, 1, out);
    return n < 0 ? 0 : ret_w(out, n, dst, cch);
}
RL_EXPORT("kernel32.dll", "GetCurrencyFormatW", k32n_GetCurrencyFormatW);

static int WINAPI k32n_GetCurrencyFormatA(LCID lcid, DWORD flags, LPCSTR val, const CURRENCYFMTA *fmt,
                                          LPSTR dst, int cch)
{
    if (cch < 0 || (cch > 0 && !dst) || !val) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    numfmt f, *pf = NULL;
    if (fmt) {
        WCHAR *d = wide_fmt(fmt->lpDecimalSep), *t = wide_fmt(fmt->lpThousandSep),
              *s = wide_fmt(fmt->lpCurrencySymbol);
        default_numfmt(&f, 1);
        f.digits = fmt->NumDigits; f.lzero = fmt->LeadingZero; f.grouping = fmt->Grouping;
        f.neg_order = fmt->NegativeOrder; f.pos_order = fmt->PositiveOrder;
        if (d) copy_sep(f.dec, d);
        if (t) copy_sep(f.thou, t);
        if (s) copy_sep(f.symbol, s);
        free(d);
        free(t);
        free(s);
        pf = &f;
    }
    WCHAR *wv = wide_fmt(val), out[FMT_MAX];
    int n = number_common(lcid, flags, wv, pf, 1, out);
    free(wv);
    return n < 0 ? 0 : ret_a(out, n, dst, cch);
}
RL_EXPORT("kernel32.dll", "GetCurrencyFormatA", k32n_GetCurrencyFormatA);

/* ------------------------------------------------------------------ */
/* Global atoms                                                        */
/* ------------------------------------------------------------------ */

#define ATOM_FIRST  0xc000
#define ATOM_COUNT  0x4000
#define ATOM_MAXLEN 255

static struct { WCHAR *name; int refs; } atom_table[ATOM_COUNT];
static pthread_mutex_t atom_lock = PTHREAD_MUTEX_INITIALIZER;

/* "#1234" names and small integers are integer atoms, which need no table.
 * Returns the integer atom, 0 if s is a normal name, -1 if invalid. */
static int int_atom(LPCWSTR s)
{
    if (IS_INTRESOURCE(s)) {
        UINT v = (UINT)(uintptr_t)s;
        return v >= 1 && v < ATOM_FIRST ? (int)v : -1;
    }
    if (s[0] != '#')
        return 0;
    unsigned v = 0;
    int i = 1;
    for (; s[i] >= '0' && s[i] <= '9'; i++) {
        v = v * 10 + (s[i] - '0');
        if (v > 0xffff)
            return -1;
    }
    if (i == 1 || s[i])
        return 0;                                /* "#" or "#abc" is an ordinary name */
    return v >= 1 && v < ATOM_FIRST ? (int)v : -1;
}

static int atom_find(LPCWSTR name)
{
    for (int i = 0; i < ATOM_COUNT; i++)
        if (atom_table[i].refs && !rl_wcsicmp(atom_table[i].name, name))
            return i;
    return -1;
}

static UINT atom_add_find(LPCWSTR s, int add)
{
    if (!s) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    int ia = int_atom(s);
    if (ia < 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (ia > 0)
        return (UINT)ia;
    size_t len = rl_wcslen(s);
    if (!len || len > ATOM_MAXLEN) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    UINT result = 0;
    pthread_mutex_lock(&atom_lock);
    int i = atom_find(s);
    if (i >= 0) {
        if (add)
            atom_table[i].refs++;
        result = ATOM_FIRST + (UINT)i;
    } else if (!add) {
        rl_set_last_error(ERROR_FILE_NOT_FOUND);
    } else {
        for (i = 0; i < ATOM_COUNT && atom_table[i].refs; i++)
            ;
        WCHAR *copy = i < ATOM_COUNT ? rl_wcsdup(s) : NULL;
        if (!copy) {
            rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        } else {
            free(atom_table[i].name);
            atom_table[i].name = copy;
            atom_table[i].refs = 1;
            result = ATOM_FIRST + (UINT)i;
        }
    }
    pthread_mutex_unlock(&atom_lock);
    return result;
}

static UINT WINAPI k32n_GlobalAddAtomW(LPCWSTR s) { return atom_add_find(s, 1); }
RL_EXPORT("kernel32.dll", "GlobalAddAtomW", k32n_GlobalAddAtomW);

static UINT WINAPI k32n_GlobalFindAtomW(LPCWSTR s) { return atom_add_find(s, 0); }
RL_EXPORT("kernel32.dll", "GlobalFindAtomW", k32n_GlobalFindAtomW);

static UINT atom_str_a(LPCSTR s, int add)
{
    if (IS_INTRESOURCE(s))
        return atom_add_find((LPCWSTR)s, add);
    WCHAR *w = wide_fmt(s);
    if (!w) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    UINT r = atom_add_find(w, add);
    free(w);
    return r;
}

static UINT WINAPI k32n_GlobalAddAtomA(LPCSTR s) { return atom_str_a(s, 1); }
RL_EXPORT("kernel32.dll", "GlobalAddAtomA", k32n_GlobalAddAtomA);

static UINT WINAPI k32n_GlobalFindAtomA(LPCSTR s) { return atom_str_a(s, 0); }
RL_EXPORT("kernel32.dll", "GlobalFindAtomA", k32n_GlobalFindAtomA);

/* Copies the atom's name into a temporary; returns its length or 0. */
static int atom_name(UINT atom, WCHAR *out)
{
    atom &= 0xffff;
    if (atom >= 1 && atom < ATOM_FIRST) {
        char tmp[8];
        int n = snprintf(tmp, sizeof tmp, "#%u", atom);
        for (int i = 0; i <= n; i++)
            out[i] = (unsigned char)tmp[i];
        return n;
    }
    int n = 0;
    pthread_mutex_lock(&atom_lock);
    if (atom >= ATOM_FIRST && atom_table[atom - ATOM_FIRST].refs) {
        n = (int)rl_wcslen(atom_table[atom - ATOM_FIRST].name);
        rl_wcscpy(out, atom_table[atom - ATOM_FIRST].name);
    }
    pthread_mutex_unlock(&atom_lock);
    if (!n)
        rl_set_last_error(ERROR_INVALID_HANDLE);
    return n;
}

static UINT WINAPI k32n_GlobalGetAtomNameW(UINT atom, LPWSTR buf, int size)
{
    if (!buf || size <= 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WCHAR name[ATOM_MAXLEN + 2];
    int n = atom_name(atom, name);
    if (!n)
        return 0;
    if (n > size - 1)
        n = size - 1;   /* truncated, as Windows does */
    memcpy(buf, name, (size_t)n * sizeof(WCHAR));
    buf[n] = 0;
    return (UINT)n;
}
RL_EXPORT("kernel32.dll", "GlobalGetAtomNameW", k32n_GlobalGetAtomNameW);

static UINT WINAPI k32n_GlobalGetAtomNameA(UINT atom, LPSTR buf, int size)
{
    if (!buf || size <= 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WCHAR name[ATOM_MAXLEN + 2];
    int n = atom_name(atom, name);
    if (!n)
        return 0;
    if (n > size - 1)
        n = size - 1;
    for (int i = 0; i < n; i++) {
        int b = rl_wc_to_cp1252(name[i]);
        buf[i] = b < 0 ? '?' : (char)b;
    }
    buf[n] = 0;
    return (UINT)n;
}
RL_EXPORT("kernel32.dll", "GlobalGetAtomNameA", k32n_GlobalGetAtomNameA);

/* Returns 0 on success, otherwise the atom (and sets the last error). */
static UINT WINAPI k32n_GlobalDeleteAtom(UINT atom)
{
    atom &= 0xffff;
    if (atom < ATOM_FIRST)
        return 0;                                /* integer atoms cannot be deleted */
    UINT r = atom;
    pthread_mutex_lock(&atom_lock);
    if (atom_table[atom - ATOM_FIRST].refs) {
        if (--atom_table[atom - ATOM_FIRST].refs == 0) {
            free(atom_table[atom - ATOM_FIRST].name);
            atom_table[atom - ATOM_FIRST].name = NULL;
        }
        r = 0;
    }
    pthread_mutex_unlock(&atom_lock);
    if (r)
        rl_set_last_error(ERROR_INVALID_HANDLE);
    return r;
}
RL_EXPORT("kernel32.dll", "GlobalDeleteAtom", k32n_GlobalDeleteAtom);
