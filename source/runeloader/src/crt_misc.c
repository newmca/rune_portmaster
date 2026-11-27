/* msvcr90: rand, qsort, environment, locale and path splitting. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

extern char **environ;

#define MSVCR "msvcr90.dll"

/* ---- rand: MSVC's linear congruential generator (per thread, seed 1) ---- */

static __thread unsigned crt_seed = 1;

static int CDECL crt_rand(void)
{
    crt_seed = crt_seed * 214013u + 2531011u;
    return (int)((crt_seed >> 16) & 0x7fff);
}
RL_EXPORT(MSVCR, "rand", crt_rand);

static void CDECL crt_srand(unsigned seed) { crt_seed = seed; }
RL_EXPORT(MSVCR, "srand", crt_srand);

/* ---- qsort / bsearch: the comparator is a game cdecl function ---- */

typedef int (CDECL *crt_cmp)(const void *, const void *);

static void swap_elems(char *a, char *b, size_t w)
{
    while (w--) {
        char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

static void sort_range(char *base, size_t n, size_t w, crt_cmp cmp)
{
    while (n > 8) {
        char *mid = base + (n / 2) * w, *last = base + (n - 1) * w;
        /* Median of three to the middle, then to the front as the pivot. */
        if (cmp(base, mid) > 0)
            swap_elems(base, mid, w);
        if (cmp(mid, last) > 0) {
            swap_elems(mid, last, w);
            if (cmp(base, mid) > 0)
                swap_elems(base, mid, w);
        }
        swap_elems(base, mid, w);

        size_t i = 0, j = n;
        for (;;) {
            do
                i++;
            while (i < n && cmp(base + i * w, base) < 0);
            do
                j--;
            while (cmp(base + j * w, base) > 0);
            if (i >= j)
                break;
            swap_elems(base + i * w, base + j * w, w);
        }
        swap_elems(base, base + j * w, w);

        /* Recurse into the smaller side, iterate on the larger. */
        if (j < n - j - 1) {
            sort_range(base, j, w, cmp);
            base += (j + 1) * w;
            n -= j + 1;
        } else {
            sort_range(base + (j + 1) * w, n - j - 1, w, cmp);
            n = j;
        }
    }
    for (size_t i = 1; i < n; i++)
        for (size_t k = i; k > 0 && cmp(base + (k - 1) * w, base + k * w) > 0; k--)
            swap_elems(base + (k - 1) * w, base + k * w, w);
}

static void CDECL crt_qsort(void *base, size_t n, size_t w, crt_cmp cmp)
{
    if (n > 1 && w)
        sort_range(base, n, w, cmp);
}
RL_EXPORT(MSVCR, "qsort", crt_qsort);

static void *CDECL crt_bsearch(const void *key, const void *base, size_t n, size_t w, crt_cmp cmp)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const char *e = (const char *)base + mid * w;
        int c = cmp(key, e);
        if (c == 0)
            return (void *)e;
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return NULL;
}
RL_EXPORT(MSVCR, "bsearch", crt_bsearch);

/* ---- Environment (names are case-insensitive, as on Windows) ---- */

static pthread_mutex_t env_lock = PTHREAD_MUTEX_INITIALIZER;

/* The variables live in the core (rl_env_*), shared with kernel32. */
static char *env_find(const char *name)
{
    return (char *)rl_env_get(name);
}

static char *CDECL crt_getenv(const char *name)
{
    if (!name)
        return NULL;
    pthread_mutex_lock(&env_lock);
    char *v = env_find(name);
    pthread_mutex_unlock(&env_lock);
    return v;
}
RL_EXPORT(MSVCR, "getenv", crt_getenv);

/* _wgetenv hands out pointers that stay valid, one cached copy per name. */
struct wenv_entry {
    struct wenv_entry *next;
    char *name;
    WCHAR *value;
};
static struct wenv_entry *wenv_cache;

static WCHAR *CDECL crt_wgetenv(const WCHAR *wname)
{
    if (!wname)
        return NULL;
    char *name = rl_w2utf8_dup(wname);
    pthread_mutex_lock(&env_lock);
    const char *v = env_find(name);
    WCHAR *result = NULL;
    if (v) {
        struct wenv_entry *e = wenv_cache;
        while (e && strcasecmp(e->name, name))
            e = e->next;
        if (!e) {
            e = calloc(1, sizeof *e);
            e->name = strdup(name);
            e->next = wenv_cache;
            wenv_cache = e;
        }
        WCHAR *nv = rl_utf82w_dup(v);
        /* The previous copy is kept alive on purpose: callers may still hold it. */
        e->value = nv;
        result = nv;
    }
    pthread_mutex_unlock(&env_lock);
    free(name);
    return result;
}
RL_EXPORT(MSVCR, "_wgetenv", crt_wgetenv);

/* "NAME=value" sets, "NAME=" removes. */
static int putenv_utf8(const char *s)
{
    if (!s) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    const char *eq = strchr(s, '=');
    if (!eq || eq == s) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    char *name = strndup(s, (size_t)(eq - s));
    pthread_mutex_lock(&env_lock);
    int r = rl_env_set(name, eq[1] ? eq + 1 : NULL);
    pthread_mutex_unlock(&env_lock);
    free(name);
    if (r) {
        crt_set_errno_host(CRT_ENOMEM);
        return -1;
    }
    return 0;
}

static int CDECL crt_putenv(const char *s) { return putenv_utf8(s); }
RL_EXPORT(MSVCR, "_putenv", crt_putenv);

static int CDECL crt_wputenv(const WCHAR *s)
{
    if (!s) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    char *u = rl_w2utf8_dup(s);
    int r = putenv_utf8(u);
    free(u);
    return r;
}
RL_EXPORT(MSVCR, "_wputenv", crt_wputenv);

/* ---- Locale: only "C" exists ---- */

static char crt_locale_name[] = "C";
static char *CDECL crt_setlocale(int category, const char *locale) { return crt_locale_name; }
RL_EXPORT(MSVCR, "setlocale", crt_setlocale);

/* ---- Process ---- */

static int CDECL crt_getpid(void) { return (int)getpid(); }
RL_EXPORT(MSVCR, "_getpid", crt_getpid);

static int CDECL crt_isatty(int fd) { return isatty(fd); }
RL_EXPORT(MSVCR, "_isatty", crt_isatty);

/* Text mode is the only mode the stdio layer reports (_O_TEXT). */
static int CDECL crt_setmode(int fd, int mode) { return 0x4000; }
RL_EXPORT(MSVCR, "_setmode", crt_setmode);

/* ---- _splitpath / _makepath ---- */

#define IS_SLASH(c) ((c) == '/' || (c) == '\\')

#define SPLITPATH(NAME, CT)                                                            \
    static void CDECL NAME(const CT *path, CT *drive, CT *dir, CT *fname, CT *ext)     \
    {                                                                                  \
        const CT *p = path;                                                            \
        if (p[0] && p[1] == ':') {                                                     \
            if (drive) { drive[0] = p[0]; drive[1] = ':'; drive[2] = 0; }              \
            p += 2;                                                                    \
        } else if (drive) {                                                            \
            drive[0] = 0;                                                              \
        }                                                                              \
        const CT *slash = NULL, *dot = NULL, *q;                                       \
        for (q = p; *q; q++)                                                           \
            if (IS_SLASH(*q))                                                          \
                slash = q;                                                             \
        const CT *rest = slash ? slash + 1 : p;                                        \
        for (q = rest; *q; q++)                                                        \
            if (*q == '.')                                                             \
                dot = q;                                                               \
        if (dir) {                                                                     \
            size_t n = (size_t)(rest - p);                                             \
            memcpy(dir, p, n * sizeof(CT));                                            \
            dir[n] = 0;                                                                \
        }                                                                              \
        const CT *name_end = dot ? dot : q;                                            \
        if (fname) {                                                                   \
            size_t n = (size_t)(name_end - rest);                                      \
            memcpy(fname, rest, n * sizeof(CT));                                       \
            fname[n] = 0;                                                              \
        }                                                                              \
        if (ext) {                                                                     \
            size_t n = (size_t)(q - name_end);                                         \
            memcpy(ext, name_end, n * sizeof(CT));                                     \
            ext[n] = 0;                                                                \
        }                                                                              \
    }

SPLITPATH(crt_splitpath, char)
RL_EXPORT(MSVCR, "_splitpath", crt_splitpath);
SPLITPATH(crt_wsplitpath, WCHAR)
RL_EXPORT(MSVCR, "_wsplitpath", crt_wsplitpath);

#define MAKEPATH(NAME, CT)                                                             \
    static void CDECL NAME(CT *path, const CT *drive, const CT *dir, const CT *fname,  \
                           const CT *ext)                                              \
    {                                                                                  \
        CT *o = path;                                                                  \
        if (drive && *drive) {                                                         \
            *o++ = *drive;                                                             \
            *o++ = ':';                                                                \
        }                                                                              \
        if (dir && *dir) {                                                             \
            const CT *d = dir;                                                         \
            CT last = 0;                                                               \
            while (*d)                                                                 \
                last = *o++ = *d++;                                                    \
            if (!IS_SLASH(last))                                                       \
                *o++ = '\\';                                                           \
        }                                                                              \
        if (fname)                                                                     \
            while (*fname)                                                             \
                *o++ = *fname++;                                                       \
        if (ext && *ext) {                                                             \
            if (*ext != '.')                                                           \
                *o++ = '.';                                                            \
            while (*ext)                                                               \
                *o++ = *ext++;                                                         \
        }                                                                              \
        *o = 0;                                                                        \
    }

MAKEPATH(crt_makepath, char)
RL_EXPORT(MSVCR, "_makepath", crt_makepath);
MAKEPATH(crt_wmakepath, WCHAR)
RL_EXPORT(MSVCR, "_wmakepath", crt_wmakepath);
