/* kernel32 directory enumeration: FindFirstFile / FindNextFile / FindClose.
 *
 * FindFirstFile snapshots the names that match the pattern (sorted the way
 * NTFS lists them, "." and ".." first) and FindNextFile stats them one by
 * one, so a find handle never keeps a DIR open and files created while
 * enumerating do not confuse it. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "k32_file.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct k32_find {
    struct rl_object obj;
    char *dir;       /* host directory */
    char **names;    /* matching host names, sorted */
    int count, next;
};

static void find_destroy(struct rl_object *o)
{
    struct k32_find *f = (struct k32_find *)o;
    for (int i = 0; i < f->count; i++)
        free(f->names[i]);
    free(f->names);
    free(f->dir);
    free(f);
}

/* ---- Wildcards ---- */

static int wild_has(LPCWSTR p)
{
    for (; *p; p++)
        if (*p == '*' || *p == '?')
            return 1;
    return 0;
}

static int has_dot(const WCHAR *s)
{
    for (; *s; s++)
        if (*s == '.')
            return 1;
    return 0;
}

/* '*' matches any run, '?' one character, everything else compares without
 * regard to case. The pattern must match the whole name. */
static int wild_match(const WCHAR *p, const WCHAR *n)
{
    const WCHAR *star_p = NULL, *star_n = NULL;
    while (*n) {
        if (*p == '*') {
            star_p = ++p;
            star_n = n;
        } else if (*p == '?' || (*p && rl_towlower(*p) == rl_towlower(*n))) {
            p++;
            n++;
        } else if (star_p) {
            p = star_p;
            n = ++star_n;
        } else {
            return 0;
        }
    }
    while (*p == '*')
        p++;
    return !*p;
}

/* The Win32 flavour: the dot before a trailing star (or at the very end) is
 * optional, so "*.*" matches names without a dot and "foo." matches "foo". */
static int name_matches(const WCHAR *pat, size_t plen, const WCHAR *name)
{
    if (wild_match(pat, name))
        return 1;
    int tail_star = plen >= 2 && pat[plen - 2] == '.' && pat[plen - 1] == '*';
    int tail_dot = plen >= 1 && pat[plen - 1] == '.';
    if ((tail_star || tail_dot) && !has_dot(name)) {
        WCHAR shorter[K32F_WPATH_MAX];
        size_t cut = tail_star ? 2 : 1;
        memcpy(shorter, pat, (plen - cut) * sizeof(WCHAR));
        shorter[plen - cut] = 0;
        return wild_match(shorter, name);
    }
    return 0;
}

/* ---- Snapshot ---- */

static int dot_rank(const char *n)
{
    return !strcmp(n, ".") ? 0 : !strcmp(n, "..") ? 1 : 2;
}

static int name_cmp(const void *a, const void *b)
{
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    int rx = dot_rank(x), ry = dot_rank(y);
    if (rx != ry)
        return rx - ry;
    int c = strcasecmp(x, y);
    return c ? c : strcmp(x, y);
}

static int snapshot_add(struct k32_find *f, int *cap, const char *name)
{
    if (f->count == *cap) {
        int ncap = *cap ? *cap * 2 : 64;
        char **n = realloc(f->names, ncap * sizeof *n);
        if (!n)
            return -1;
        f->names = n;
        *cap = ncap;
    }
    char *dup = strdup(name);
    if (!dup)
        return -1;
    f->names[f->count++] = dup;
    return 0;
}

/* Fills data with the entry at f->next, skipping names that vanished since
 * the snapshot. Returns 0 when the list is exhausted. */
static int find_fill(struct k32_find *f, WIN32_FIND_DATAW *d)
{
    while (f->next < f->count) {
        const char *name = f->names[f->next++];
        char path[K32F_HOST_MAX];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", f->dir, name);
        if (stat(path, &st) != 0 && lstat(path, &st) != 0)
            continue;
        memset(d, 0, sizeof *d);
        d->dwFileAttributes = k32f_attrs(&st);
        k32f_stat_times(&st, &d->ftCreationTime, &d->ftLastAccessTime, &d->ftLastWriteTime);
        if (!S_ISDIR(st.st_mode)) {
            d->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
            d->nFileSizeLow = (DWORD)st.st_size;
        }
        rl_utf82w(name, d->cFileName, MAX_PATH);
        return 1;
    }
    return 0;
}

static struct k32_find *find_new(const char *dir)
{
    struct k32_find *f = calloc(1, sizeof *f);
    if (!f)
        return NULL;
    f->obj.type = RL_H_FIND;
    f->obj.refcount = 1;
    f->obj.destroy = find_destroy;
    f->dir = strdup(dir);
    return f;
}

static HANDLE WINAPI k32_FindFirstFileW(LPCWSTR pattern, LPWIN32_FIND_DATAW data)
{
    if (!pattern || !pattern[0] || rl_wcslen(pattern) >= K32F_WPATH_MAX) {
        rl_set_last_error(pattern && pattern[0] ? ERROR_FILENAME_EXCED_RANGE : ERROR_PATH_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }

    /* Split at the last separator; the directory part keeps its separator so
     * "C:\*.u" has the directory "C:\". */
    size_t plen = rl_wcslen(pattern), split = plen;
    while (split > 0 && pattern[split - 1] != '\\' && pattern[split - 1] != '/')
        split--;
    WCHAR dirw[K32F_WPATH_MAX];
    const WCHAR *namepat;
    if (split) {
        memcpy(dirw, pattern, split * sizeof(WCHAR));
        namepat = pattern + split;
    } else if (plen >= 2 && pattern[1] == ':') {   /* "C:*.u": current directory of C: */
        split = 2;
        memcpy(dirw, pattern, 2 * sizeof(WCHAR));
        namepat = pattern + 2;
    } else {
        dirw[0] = '.';
        split = 1;
        namepat = pattern;
    }
    dirw[split] = 0;

    char dirhost[K32F_HOST_MAX];
    if (k32f_host_path(dirw, dirhost, sizeof dirhost))
        return INVALID_HANDLE_VALUE;

    struct k32_find *f = find_new(dirhost);
    if (!f || !f->dir) {
        if (f)
            rl_object_release(&f->obj);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return INVALID_HANDLE_VALUE;
    }

    int cap = 0, oom = 0;
    if (!wild_has(namepat)) {
        /* One exact name, returned with its on-disk spelling. */
        char full[K32F_HOST_MAX];
        struct stat st;
        if (!*namepat) {   /* "dir\": nothing to find */
            rl_object_release(&f->obj);
            rl_set_last_error(ERROR_FILE_NOT_FOUND);
            return INVALID_HANDLE_VALUE;
        }
        if (k32f_host_path(pattern, full, sizeof full)) {
            rl_object_release(&f->obj);
            return INVALID_HANDLE_VALUE;
        }
        if (stat(full, &st) != 0) {
            DWORD err = k32f_errno_to_win(full, errno);
            rl_object_release(&f->obj);
            rl_set_last_error(err);
            return INVALID_HANDLE_VALUE;
        }
        const char *slash = strrchr(full, '/');
        free(f->dir);
        if (slash) {
            f->dir = strndup(full, slash == full ? 1 : (size_t)(slash - full));
            oom = snapshot_add(f, &cap, slash + 1);
        } else {
            f->dir = strdup(".");
            oom = snapshot_add(f, &cap, full);
        }
    } else {
        DIR *d = opendir(dirhost);
        if (!d) {
            rl_set_last_error(errno == ENOENT || errno == ENOTDIR ? ERROR_PATH_NOT_FOUND
                                                                 : k32f_errno_to_win(dirhost, errno));
            rl_object_release(&f->obj);
            return INVALID_HANDLE_VALUE;
        }
        size_t nplen = rl_wcslen(namepat);
        struct dirent *de;
        while (!oom && (de = readdir(d))) {
            WCHAR wname[K32F_WPATH_MAX];
            rl_utf82w(de->d_name, wname, K32F_WPATH_MAX);
            if (name_matches(namepat, nplen, wname))
                oom = snapshot_add(f, &cap, de->d_name);
        }
        closedir(d);
    }
    if (oom || !f->dir) {
        rl_object_release(&f->obj);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return INVALID_HANDLE_VALUE;
    }
    qsort(f->names, f->count, sizeof *f->names, name_cmp);

    if (!find_fill(f, data)) {
        rl_object_release(&f->obj);
        rl_set_last_error(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h = rl_handle_new(&f->obj);
    if (!h) {
        rl_object_release(&f->obj);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}
RL_EXPORT("kernel32.dll", "FindFirstFileW", k32_FindFirstFileW);

static BOOL WINAPI k32_FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW data)
{
    struct k32_find *f = (struct k32_find *)rl_handle_get(h, RL_H_FIND);
    if (!f)
        return FALSE;
    int ok = find_fill(f, data);
    rl_object_release(&f->obj);
    if (!ok)
        rl_set_last_error(ERROR_NO_MORE_FILES);
    return ok;
}
RL_EXPORT("kernel32.dll", "FindNextFileW", k32_FindNextFileW);

static BOOL WINAPI k32_FindClose(HANDLE h)
{
    struct rl_object *o = rl_handle_get(h, RL_H_FIND);
    if (!o)
        return FALSE;
    rl_object_release(o);
    return rl_handle_close(h);
}
RL_EXPORT("kernel32.dll", "FindClose", k32_FindClose);

/* ---- ANSI variants: names go through code page 1252 ---- */

_Static_assert(offsetof(WIN32_FIND_DATAW, cFileName) == offsetof(WIN32_FIND_DATAA, cFileName),
               "find data headers must match");

static void find_data_to_a(const WIN32_FIND_DATAW *w, LPWIN32_FIND_DATAA a)
{
    memcpy(a, w, offsetof(WIN32_FIND_DATAA, cFileName));
    rl_w2a(w->cFileName, -1, a->cFileName, sizeof a->cFileName);
    a->cAlternateFileName[0] = 0;
}

static HANDLE WINAPI k32_FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA data)
{
    WCHAR w[K32F_WPATH_MAX];
    WIN32_FIND_DATAW wd;
    if (!pattern) {
        rl_set_last_error(ERROR_PATH_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    if (k32f_a2w(pattern, w))
        return INVALID_HANDLE_VALUE;
    HANDLE h = k32_FindFirstFileW(w, &wd);
    if (h != INVALID_HANDLE_VALUE)
        find_data_to_a(&wd, data);
    return h;
}
RL_EXPORT("kernel32.dll", "FindFirstFileA", k32_FindFirstFileA);

static BOOL WINAPI k32_FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA data)
{
    WIN32_FIND_DATAW wd;
    if (!k32_FindNextFileW(h, &wd))
        return FALSE;
    find_data_to_a(&wd, data);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "FindNextFileA", k32_FindNextFileA);
