/* UTF-16, UTF-8 and Windows-1252 helpers. */
#include "rl.h"

#include <stdlib.h>
#include <string.h>

size_t rl_wcslen(LPCWSTR s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

WCHAR *rl_wcscpy(WCHAR *d, LPCWSTR s)
{
    WCHAR *r = d;
    while ((*d++ = *s++))
        ;
    return r;
}

WCHAR *rl_wcsncpy_z(WCHAR *d, LPCWSTR s, size_t count)
{
    if (!count)
        return d;
    size_t i = 0;
    for (; i + 1 < count && s[i]; i++)
        d[i] = s[i];
    d[i] = 0;
    return d;
}

int rl_wcscmp(LPCWSTR a, LPCWSTR b)
{
    while (*a && *a == *b)
        a++, b++;
    return (int)*a - (int)*b;
}

int rl_wcsicmp(LPCWSTR a, LPCWSTR b)
{
    for (;; a++, b++) {
        WCHAR ca = rl_towlower(*a), cb = rl_towlower(*b);
        if (ca != cb || !ca)
            return (int)ca - (int)cb;
    }
}

WCHAR *rl_wcsdup(LPCWSTR s)
{
    size_t n = rl_wcslen(s) + 1;
    WCHAR *d = malloc(n * sizeof(WCHAR));
    if (d)
        memcpy(d, s, n * sizeof(WCHAR));
    return d;
}

/* Basic Latin, Latin-1 and Latin Extended-A case mapping covers what the
 * game's text uses. */
WCHAR rl_towupper(WCHAR c)
{
    if (c >= 'a' && c <= 'z')
        return c - 32;
    if (c < 0x80)
        return c;
    if ((c >= 0xe0 && c <= 0xfe && c != 0xf7))
        return c - 32;
    if (c == 0xff)
        return 0x178;
    if (c >= 0x100 && c <= 0x17f && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17f) {
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e))
            return (c & 1) ? c : c - 1;
        return (c & 1) ? c - 1 : c;
    }
    if (c >= 0x3b1 && c <= 0x3c9 && c != 0x3c2)
        return c - 32;
    if (c >= 0x430 && c <= 0x44f)
        return c - 32;
    if (c >= 0x450 && c <= 0x45f)
        return c - 80;
    return c;
}

WCHAR rl_towlower(WCHAR c)
{
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (c < 0x80)
        return c;
    if (c >= 0xc0 && c <= 0xde && c != 0xd7)
        return c + 32;
    if (c == 0x178)
        return 0xff;
    if (c >= 0x100 && c <= 0x17f && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17f) {
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e))
            return (c & 1) ? c + 1 : c;
        return (c & 1) ? c : c + 1;
    }
    if (c >= 0x391 && c <= 0x3a9)
        return c + 32;
    if (c >= 0x410 && c <= 0x42f)
        return c + 32;
    if (c >= 0x400 && c <= 0x40f)
        return c + 80;
    return c;
}

size_t rl_w2utf8(LPCWSTR w, char *out, size_t size)
{
    size_t o = 0;
    if (!size)
        return 0;
    while (*w) {
        uint32_t c = *w++;
        if (c >= 0xd800 && c < 0xdc00 && *w >= 0xdc00 && *w < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (*w++ - 0xdc00);
        char tmp[4];
        int n;
        if (c < 0x80) { tmp[0] = (char)c; n = 1; }
        else if (c < 0x800) { tmp[0] = (char)(0xc0 | (c >> 6)); tmp[1] = (char)(0x80 | (c & 0x3f)); n = 2; }
        else if (c < 0x10000) { tmp[0] = (char)(0xe0 | (c >> 12)); tmp[1] = (char)(0x80 | ((c >> 6) & 0x3f)); tmp[2] = (char)(0x80 | (c & 0x3f)); n = 3; }
        else { tmp[0] = (char)(0xf0 | (c >> 18)); tmp[1] = (char)(0x80 | ((c >> 12) & 0x3f)); tmp[2] = (char)(0x80 | ((c >> 6) & 0x3f)); tmp[3] = (char)(0x80 | (c & 0x3f)); n = 4; }
        if (o + n >= size)
            break;
        memcpy(out + o, tmp, n);
        o += n;
    }
    out[o] = 0;
    return o;
}

size_t rl_utf82w(const char *s, WCHAR *out, size_t count)
{
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)s;
    if (!count)
        return 0;
    while (*p && o + 1 < count) {
        uint32_t c = *p++;
        if (c >= 0xc0 && c < 0xe0 && (*p & 0xc0) == 0x80) {
            c = ((c & 0x1f) << 6) | (*p++ & 0x3f);
        } else if (c >= 0xe0 && c < 0xf0 && (p[0] & 0xc0) == 0x80 && (p[1] & 0xc0) == 0x80) {
            c = ((c & 0x0f) << 12) | ((p[0] & 0x3f) << 6) | (p[1] & 0x3f);
            p += 2;
        } else if (c >= 0xf0 && (p[0] & 0xc0) == 0x80 && (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80) {
            c = ((c & 0x07) << 18) | ((p[0] & 0x3f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
            p += 3;
        } else if (c >= 0x80) {
            c = rl_cp1252_to_wc((unsigned char)c);   /* not UTF-8: take it as 1252 */
        }
        if (c >= 0x10000) {
            if (o + 2 >= count)
                break;
            c -= 0x10000;
            out[o++] = (WCHAR)(0xd800 + (c >> 10));
            out[o++] = (WCHAR)(0xdc00 + (c & 0x3ff));
        } else {
            out[o++] = (WCHAR)c;
        }
    }
    out[o] = 0;
    return o;
}

char *rl_w2utf8_dup(LPCWSTR w)
{
    if (!w)
        return NULL;
    size_t n = rl_wcslen(w) * 3 + 1;
    char *s = malloc(n);
    if (s)
        rl_w2utf8(w, s, n);
    return s;
}

WCHAR *rl_utf82w_dup(const char *s)
{
    if (!s)
        return NULL;
    size_t n = strlen(s) + 1;
    WCHAR *w = malloc(n * sizeof(WCHAR));
    if (w)
        rl_utf82w(s, w, n);
    return w;
}

static const WCHAR cp1252_80[32] = {
    0x20ac, 0x0081, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008d, 0x017d, 0x008f,
    0x0090, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x009d, 0x017e, 0x0178,
};

WCHAR rl_cp1252_to_wc(unsigned char c)
{
    return (c >= 0x80 && c < 0xa0) ? cp1252_80[c - 0x80] : c;
}

int rl_wc_to_cp1252(WCHAR w)
{
    if (w < 0x80 || (w >= 0xa0 && w <= 0xff))
        return w;
    for (int i = 0; i < 32; i++)
        if (cp1252_80[i] == w)
            return 0x80 + i;
    return -1;
}

size_t rl_a2w(LPCSTR a, int alen, WCHAR *out, size_t count)
{
    size_t n = alen < 0 ? strlen(a) : (size_t)alen;
    size_t o = 0;
    if (!count)
        return 0;
    for (size_t i = 0; i < n && o + 1 < count; i++)
        out[o++] = rl_cp1252_to_wc((unsigned char)a[i]);
    out[o] = 0;
    return o;
}

size_t rl_w2a(LPCWSTR w, int wlen, char *out, size_t size)
{
    size_t n = wlen < 0 ? rl_wcslen(w) : (size_t)wlen;
    size_t o = 0;
    if (!size)
        return 0;
    for (size_t i = 0; i < n && o + 1 < size; i++) {
        int c = rl_wc_to_cp1252(w[i]);
        out[o++] = c < 0 ? '?' : (char)c;
    }
    out[o] = 0;
    return o;
}

ULONGLONG rl_unix_to_filetime(int64_t sec, long nsec)
{
    return (ULONGLONG)(sec + 11644473600LL) * 10000000ULL + (ULONGLONG)(nsec / 100);
}

void rl_filetime_to_unix(ULONGLONG ft, int64_t *sec, long *nsec)
{
    *sec = (int64_t)(ft / 10000000ULL) - 11644473600LL;
    *nsec = (long)(ft % 10000000ULL) * 100;
}
