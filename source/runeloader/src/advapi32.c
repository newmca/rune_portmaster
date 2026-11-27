/* advapi32: an in-memory registry, the user name and RtlGenRandom.
 *
 * The registry starts with the keys the game's Steam install script
 * (installscript.vdf) creates and keeps whatever the game writes for the
 * life of the process. Key and value names compare case-insensitively, as
 * on Windows. Data is stored as the W functions see it; the A functions
 * convert names and string data to and from Windows-1252.
 *
 * Who uses it: Engine.dll reads HKLM\software\mpath\mplayer\main
 * "root directory" (an old matchmaking client, absent here: the game
 * handles ERROR_FILE_NOT_FOUND); the Human Head keys are what the Windows
 * install leaves for patchers and mod installers. Semantics follow Wine's
 * advapi32/kernelbase registry code where Windows documents little. */
#define _GNU_SOURCE
#include "rl.h"
#include "misc_win.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>

struct reg_value {
    struct reg_value *next;
    WCHAR *name;              /* "" for the default value */
    DWORD type;
    DWORD size;
    BYTE *data;
};

struct reg_key {
    WCHAR *name;
    struct reg_key *parent;
    struct reg_key *children; /* sorted case-insensitively, like Windows enumerates */
    struct reg_key *next;
    struct reg_value *values; /* in creation order */
    WCHAR *klass;
    FILETIME mtime;
    int deleted;
    int root;
};

/* Opened keys are kernel handles, as on Windows (CloseHandle works too).
 * Key nodes are never freed, so a handle to a deleted key stays safe. */
#define REG_HANDLE_MAGIC 0x4b474552u
struct reg_handle {
    struct rl_object obj;
    uint32_t magic;
    struct reg_key *key;
};

#define NUM_ROOTS 6
static struct reg_key *roots[NUM_ROOTS];
static pthread_mutex_t reg_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t reg_once = PTHREAD_ONCE_INIT;

/* ---- String helpers ---- */

static int is_string_type(DWORD type)
{
    return type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ;
}

static int wcsnicmp_len(LPCWSTR a, LPCWSTR b, size_t blen)
{
    for (size_t i = 0; i < blen; i++) {
        WCHAR ca = rl_towupper(a[i]), cb = rl_towupper(b[i]);
        if (ca != cb)
            return ca < cb ? -1 : 1;
        if (!ca)
            return 0;
    }
    return a[blen] ? 1 : 0;
}

static WCHAR *wcsndup(LPCWSTR s, size_t len)
{
    WCHAR *d = malloc((len + 1) * sizeof(WCHAR));
    memcpy(d, s, len * sizeof(WCHAR));
    d[len] = 0;
    return d;
}

/* Windows-1252 string to a malloc'd UTF-16 one; NULL stays NULL. */
static WCHAR *a2w_dup(LPCSTR s)
{
    if (!s)
        return NULL;
    size_t n = strlen(s);
    WCHAR *w = malloc((n + 1) * sizeof(WCHAR));
    rl_a2w(s, (int)n, w, n + 1);
    return w;
}

/* count bytes of 1252 text to UTF-16 (embedded NULs kept), *out_size bytes. */
static BYTE *a2w_data(const BYTE *a, DWORD count, DWORD *out_size)
{
    WCHAR *w = malloc(count * sizeof(WCHAR) + 2);
    for (DWORD i = 0; i < count; i++)
        w[i] = rl_cp1252_to_wc(a[i]);
    *out_size = count * sizeof(WCHAR);
    return (BYTE *)w;
}

static BYTE *w2a_data(const BYTE *wdata, DWORD size, DWORD *out_size)
{
    DWORD n = size / sizeof(WCHAR);
    BYTE *a = malloc(n + 1);
    for (DWORD i = 0; i < n; i++) {
        WCHAR c;
        memcpy(&c, wdata + i * sizeof(WCHAR), sizeof c);
        int b = rl_wc_to_cp1252(c);
        a[i] = b < 0 ? '?' : (BYTE)b;
    }
    *out_size = n;
    return a;
}

/* ---- Tree ---- */

static FILETIME now_filetime(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ULONGLONG t = rl_unix_to_filetime(ts.tv_sec, ts.tv_nsec);
    FILETIME ft = { (DWORD)t, (DWORD)(t >> 32) };
    return ft;
}

static struct reg_key *key_alloc(LPCWSTR name, size_t len)
{
    struct reg_key *k = calloc(1, sizeof *k);
    k->name = wcsndup(name, len);
    k->mtime = now_filetime();
    return k;
}

static struct reg_key *find_child(struct reg_key *k, LPCWSTR name, size_t len)
{
    for (struct reg_key *c = k->children; c; c = c->next)
        if (!wcsnicmp_len(c->name, name, len))
            return c;
    return NULL;
}

static struct reg_key *add_child(struct reg_key *k, LPCWSTR name, size_t len)
{
    struct reg_key *c = key_alloc(name, len);
    c->parent = k;
    struct reg_key **pp = &k->children;
    while (*pp && rl_wcsicmp((*pp)->name, c->name) < 0)
        pp = &(*pp)->next;
    c->next = *pp;
    *pp = c;
    k->mtime = c->mtime;
    return c;
}

/* Follows a backslash-separated subkey path from k, creating missing keys
 * if asked. Empty components are skipped, as Windows does. */
static struct reg_key *walk(struct reg_key *k, LPCWSTR path, int create, int *created, LONG *err)
{
    if (created)
        *created = 0;
    if (!path)
        return k;
    if (path[0] == '\\') {
        *err = ERROR_BAD_PATHNAME;
        return NULL;
    }
    const WCHAR *p = path;
    while (*p) {
        const WCHAR *e = p;
        while (*e && *e != '\\')
            e++;
        size_t len = (size_t)(e - p);
        if (len) {
            if (len > 255) {
                *err = ERROR_INVALID_PARAMETER;
                return NULL;
            }
            struct reg_key *c = find_child(k, p, len);
            if (!c) {
                if (!create) {
                    *err = ERROR_FILE_NOT_FOUND;
                    return NULL;
                }
                c = add_child(k, p, len);
                if (created)
                    *created = 1;
            }
            k = c;
        }
        p = *e ? e + 1 : e;
    }
    return k;
}

static struct reg_value *find_value(struct reg_key *k, LPCWSTR name)
{
    static const WCHAR empty[1] = { 0 };
    if (!name)
        name = empty;
    for (struct reg_value *v = k->values; v; v = v->next)
        if (!rl_wcsicmp(v->name, name))
            return v;
    return NULL;
}

/* Takes ownership of data. */
static void store_value(struct reg_key *k, LPCWSTR name, DWORD type, BYTE *data, DWORD size)
{
    static const WCHAR empty[1] = { 0 };
    struct reg_value *v = find_value(k, name);
    if (!v) {
        v = calloc(1, sizeof *v);
        v->name = rl_wcsdup(name ? name : empty);
        struct reg_value **pp = &k->values;
        while (*pp)
            pp = &(*pp)->next;
        *pp = v;
    } else {
        free(v->data);
    }
    v->type = type;
    v->data = data;
    v->size = size;
    k->mtime = now_filetime();
}

static void seed_string(struct reg_key *root, const char *path, const char *name, const char *value)
{
    WCHAR *wpath = rl_utf82w_dup(path), *wname = rl_utf82w_dup(name), *wval = rl_utf82w_dup(value);
    LONG err;
    struct reg_key *k = walk(root, wpath, 1, NULL, &err);
    if (k && name)
        store_value(k, wname, REG_SZ, (BYTE *)wval, (DWORD)((rl_wcslen(wval) + 1) * sizeof(WCHAR)));
    else
        free(wval);
    free(wpath);
    free(wname);
}

static void reg_init(void)
{
    static const char *const names[NUM_ROOTS] = {
        "HKEY_CLASSES_ROOT", "HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE",
        "HKEY_USERS", "HKEY_PERFORMANCE_DATA", "HKEY_CURRENT_CONFIG",
    };
    for (int i = 0; i < NUM_ROOTS; i++) {
        WCHAR *w = rl_utf82w_dup(names[i]);
        roots[i] = key_alloc(w, rl_wcslen(w));
        roots[i]->root = 1;
        free(w);
    }
    struct reg_key *hklm = roots[2];
    /* HKCR is a view of HKLM\Software\Classes. */
    WCHAR *classes = rl_utf82w_dup("SOFTWARE\\Classes");
    LONG err;
    struct reg_key *cr = walk(hklm, classes, 1, NULL, &err);
    free(classes);
    cr->root = 1;
    free(roots[0]->name);
    free(roots[0]);
    roots[0] = cr;

    /* What installscript.vdf creates; %INSTALLDIR% is C:\Rune to the game. */
    const char *hh = "SOFTWARE\\Human Head Studios\\Installed Apps\\";
    char path[256];
    snprintf(path, sizeof path, "%sRune", hh);
    seed_string(hklm, path, "Folder", RL_GAME_WROOT_A);
    seed_string(hklm, path, "Version", "110");
    snprintf(path, sizeof path, "%sRune - Halls of Valhalla", hh);
    seed_string(hklm, path, "Folder", RL_GAME_WROOT_A);
    seed_string(hklm, path, "Version", "110 HOV");
    seed_string(hklm, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion", "ProgramFilesDir",
                "C:\\Program Files");
    seed_string(roots[1], "Software", NULL, NULL);
    seed_string(roots[3], ".DEFAULT", NULL, NULL);
}

/* ---- Handles ---- */

static int predefined_index(HKEY h)
{
    uintptr_t v = (uintptr_t)h;
    return (v >= 0x80000000u && v < 0x80000000u + NUM_ROOTS) ? (int)(v - 0x80000000u) : -1;
}

/* The key behind a handle; NULL with *err set. Call with reg_lock held. */
static struct reg_key *key_from_hkey(HKEY h, LONG *err, int allow_deleted)
{
    pthread_once(&reg_once, reg_init);
    int idx = predefined_index(h);
    if (idx >= 0)
        return roots[idx];
    /* Registry functions return their error; they leave the last error alone. */
    DWORD saved = rl_get_last_error();
    struct rl_object *o = h ? rl_handle_get(h, RL_H_REGKEY) : NULL;
    rl_set_last_error(saved);
    struct reg_key *k = NULL;
    if (o) {
        struct reg_handle *rh = (struct reg_handle *)o;
        if (rh->magic == REG_HANDLE_MAGIC)
            k = rh->key;
        rl_object_release(o);
    }
    if (!k) {
        *err = ERROR_INVALID_HANDLE;
        return NULL;
    }
    if (k->deleted && !allow_deleted) {
        *err = ERROR_KEY_DELETED;
        return NULL;
    }
    return k;
}

static HKEY handle_new(struct reg_key *k)
{
    struct reg_handle *h = calloc(1, sizeof *h);
    h->obj.type = RL_H_REGKEY;
    h->obj.refcount = 1;
    h->magic = REG_HANDLE_MAGIC;
    h->key = k;
    DWORD saved = rl_get_last_error();
    HKEY r = rl_handle_new(&h->obj);
    rl_set_last_error(saved);
    if (!r)
        free(h);
    return r;
}

/* ---- Keys ---- */

static LSTATUS reg_open(HKEY hkey, LPCWSTR subkey, PHKEY result)
{
    if (!result)
        return ERROR_INVALID_PARAMETER;
    *result = NULL;
    /* NT accepts a leading backslash below HKEY_CLASSES_ROOT only. */
    if (hkey == HKEY_CLASSES_ROOT && subkey && *subkey == '\\')
        subkey++;
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k)
        k = walk(k, subkey, 0, NULL, &err);
    if (k) {
        *result = handle_new(k);
        if (!*result)
            err = ERROR_TOO_MANY_OPEN_FILES;
    }
    pthread_mutex_unlock(&reg_lock);
    return err;
}

static LSTATUS reg_create(HKEY hkey, LPCWSTR subkey, LPCWSTR klass, PHKEY result, LPDWORD disp)
{
    if (!result)
        return ERROR_BADKEY;
    if (hkey == HKEY_CLASSES_ROOT && subkey && *subkey == '\\')
        subkey++;
    LONG err = ERROR_SUCCESS;
    int created = 0;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k)
        k = walk(k, subkey, 1, &created, &err);
    if (k) {
        if (created && klass && *klass)
            k->klass = rl_wcsdup(klass);
        *result = handle_new(k);
        if (!*result)
            err = ERROR_TOO_MANY_OPEN_FILES;
        else if (disp)
            *disp = created ? REG_CREATED_NEW_KEY : REG_OPENED_EXISTING_KEY;
    }
    pthread_mutex_unlock(&reg_lock);
    return err;
}

static LSTATUS WINAPI adv_RegOpenKeyExW(HKEY hkey, LPCWSTR subkey, DWORD options, REGSAM sam, PHKEY result)
{
    LSTATUS r = reg_open(hkey, subkey, result);
    if (rl_log_level >= RL_LOG_DEBUG) {
        char name[512];
        rl_w2utf8(subkey ? subkey : (const WCHAR[]){ 0 }, name, sizeof name);
        DEBUG("RegOpenKeyEx(%p, \"%s\") = %d", hkey, name, (int)r);
    }
    return r;
}
RL_EXPORT("advapi32.dll", "RegOpenKeyExW", adv_RegOpenKeyExW);

static LSTATUS WINAPI adv_RegOpenKeyExA(HKEY hkey, LPCSTR subkey, DWORD options, REGSAM sam, PHKEY result)
{
    WCHAR *w = a2w_dup(subkey);
    LSTATUS r = adv_RegOpenKeyExW(hkey, w, options, sam, result);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegOpenKeyExA", adv_RegOpenKeyExA);

/* Legacy: an empty subkey returns the handle passed in, not a new one. */
static LSTATUS WINAPI adv_RegOpenKeyW(HKEY hkey, LPCWSTR subkey, PHKEY result)
{
    if (!result)
        return ERROR_INVALID_PARAMETER;
    if (!subkey || !*subkey) {
        *result = hkey;
        return ERROR_SUCCESS;
    }
    return adv_RegOpenKeyExW(hkey, subkey, 0, KEY_ALL_ACCESS, result);
}
RL_EXPORT("advapi32.dll", "RegOpenKeyW", adv_RegOpenKeyW);

static LSTATUS WINAPI adv_RegOpenKeyA(HKEY hkey, LPCSTR subkey, PHKEY result)
{
    WCHAR *w = a2w_dup(subkey);
    LSTATUS r = adv_RegOpenKeyW(hkey, w, result);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegOpenKeyA", adv_RegOpenKeyA);

static LSTATUS WINAPI adv_RegCreateKeyExW(HKEY hkey, LPCWSTR subkey, DWORD reserved, LPWSTR klass,
                                          DWORD options, REGSAM sam, LPSECURITY_ATTRIBUTES sa,
                                          PHKEY result, LPDWORD disp)
{
    if (reserved)
        return ERROR_INVALID_PARAMETER;
    return reg_create(hkey, subkey, klass, result, disp);
}
RL_EXPORT("advapi32.dll", "RegCreateKeyExW", adv_RegCreateKeyExW);

static LSTATUS WINAPI adv_RegCreateKeyExA(HKEY hkey, LPCSTR subkey, DWORD reserved, LPSTR klass,
                                          DWORD options, REGSAM sam, LPSECURITY_ATTRIBUTES sa,
                                          PHKEY result, LPDWORD disp)
{
    if (reserved)
        return ERROR_INVALID_PARAMETER;
    WCHAR *w = a2w_dup(subkey), *wc = a2w_dup(klass);
    LSTATUS r = reg_create(hkey, w, wc, result, disp);
    free(w);
    free(wc);
    return r;
}
RL_EXPORT("advapi32.dll", "RegCreateKeyExA", adv_RegCreateKeyExA);

static LSTATUS WINAPI adv_RegCreateKeyW(HKEY hkey, LPCWSTR subkey, PHKEY result)
{
    if (!result)
        return ERROR_INVALID_HANDLE;
    if (!subkey || !*subkey) {
        *result = hkey;
        return ERROR_SUCCESS;
    }
    return reg_create(hkey, subkey, NULL, result, NULL);
}
RL_EXPORT("advapi32.dll", "RegCreateKeyW", adv_RegCreateKeyW);

static LSTATUS WINAPI adv_RegCreateKeyA(HKEY hkey, LPCSTR subkey, PHKEY result)
{
    WCHAR *w = a2w_dup(subkey);
    LSTATUS r = adv_RegCreateKeyW(hkey, w, result);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegCreateKeyA", adv_RegCreateKeyA);

static LSTATUS WINAPI adv_RegCloseKey(HKEY hkey)
{
    if (predefined_index(hkey) >= 0)
        return ERROR_SUCCESS;
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 1);
    pthread_mutex_unlock(&reg_lock);
    if (!k)
        return err;
    DWORD saved = rl_get_last_error();
    rl_handle_close(hkey);
    rl_set_last_error(saved);
    return ERROR_SUCCESS;
}
RL_EXPORT("advapi32.dll", "RegCloseKey", adv_RegCloseKey);

static LSTATUS WINAPI adv_RegFlushKey(HKEY hkey)
{
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    key_from_hkey(hkey, &err, 0);
    pthread_mutex_unlock(&reg_lock);
    return err;
}
RL_EXPORT("advapi32.dll", "RegFlushKey", adv_RegFlushKey);

/* Deleting "" deletes hkey itself (Wine: RegDeleteKeyExW opens the subkey
 * and calls NtDeleteKey on it). Keys with subkeys cannot be deleted. */
static LSTATUS WINAPI adv_RegDeleteKeyW(HKEY hkey, LPCWSTR subkey)
{
    if (!subkey)
        return ERROR_INVALID_PARAMETER;
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k)
        k = walk(k, subkey, 0, NULL, &err);
    if (k) {
        if (k->root || k->children) {
            err = ERROR_ACCESS_DENIED;
        } else {
            struct reg_key **pp = &k->parent->children;
            while (*pp != k)
                pp = &(*pp)->next;
            *pp = k->next;
            k->deleted = 1;
            k->parent->mtime = now_filetime();
        }
    }
    pthread_mutex_unlock(&reg_lock);
    return err;
}
RL_EXPORT("advapi32.dll", "RegDeleteKeyW", adv_RegDeleteKeyW);

static LSTATUS WINAPI adv_RegDeleteKeyA(HKEY hkey, LPCSTR subkey)
{
    if (!subkey)
        return ERROR_INVALID_PARAMETER;
    WCHAR *w = a2w_dup(subkey);
    LSTATUS r = adv_RegDeleteKeyW(hkey, w);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegDeleteKeyA", adv_RegDeleteKeyA);

/* ---- Values ---- */

static LSTATUS set_value(HKEY hkey, LPCWSTR name, DWORD type, const BYTE *data, DWORD count, int ansi)
{
    if (!data && count)
        return ERROR_NOACCESS;
    BYTE *copy;
    DWORD size;
    if (ansi && is_string_type(type)) {
        copy = a2w_data(data, count, &size);
    } else {
        copy = malloc(count ? count : 1);
        if (count)
            memcpy(copy, data, count);
        size = count;
    }
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k)
        store_value(k, name, type, copy, size);
    else
        free(copy);
    pthread_mutex_unlock(&reg_lock);
    return err;
}

static LSTATUS WINAPI adv_RegSetValueExW(HKEY hkey, LPCWSTR name, DWORD reserved, DWORD type,
                                         const BYTE *data, DWORD count)
{
    return set_value(hkey, name, type, data, count, 0);
}
RL_EXPORT("advapi32.dll", "RegSetValueExW", adv_RegSetValueExW);

static LSTATUS WINAPI adv_RegSetValueExA(HKEY hkey, LPCSTR name, DWORD reserved, DWORD type,
                                         const BYTE *data, DWORD count)
{
    WCHAR *w = a2w_dup(name);
    LSTATUS r = set_value(hkey, w, type, data, count, 1);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegSetValueExA", adv_RegSetValueExA);

/* Legacy: sets the default value of subkey (created if needed) to a string. */
static LSTATUS WINAPI adv_RegSetValueW(HKEY hkey, LPCWSTR subkey, DWORD type, LPCWSTR data, DWORD count)
{
    if (type != REG_SZ || !data)
        return ERROR_INVALID_PARAMETER;
    HKEY sub = hkey;
    LSTATUS r = ERROR_SUCCESS;
    if (subkey && *subkey && (r = reg_create(hkey, subkey, NULL, &sub, NULL)))
        return r;
    r = set_value(sub, NULL, REG_SZ, (const BYTE *)data, (DWORD)((rl_wcslen(data) + 1) * sizeof(WCHAR)), 0);
    if (sub != hkey)
        adv_RegCloseKey(sub);
    return r;
}
RL_EXPORT("advapi32.dll", "RegSetValueW", adv_RegSetValueW);

static LSTATUS WINAPI adv_RegSetValueA(HKEY hkey, LPCSTR subkey, DWORD type, LPCSTR data, DWORD count)
{
    if (type != REG_SZ || !data)
        return ERROR_INVALID_PARAMETER;
    WCHAR *ws = a2w_dup(subkey), *wd = a2w_dup(data);
    LSTATUS r = adv_RegSetValueW(hkey, ws, type, wd, count);
    free(ws);
    free(wd);
    return r;
}
RL_EXPORT("advapi32.dll", "RegSetValueA", adv_RegSetValueA);

/* Copies a value out with Windows' size rules: no buffer -> just the size;
 * buffer too small -> ERROR_MORE_DATA and the size needed. String data is
 * converted for the A functions, so sizes are in that encoding. */
static LSTATUS copy_value_data(const struct reg_value *v, LPDWORD type, LPBYTE data, LPDWORD count, int ansi)
{
    if (type)
        *type = v->type;
    const BYTE *src = v->data;
    DWORD size = v->size;
    BYTE *conv = NULL;
    if (ansi && is_string_type(v->type))
        src = conv = w2a_data(v->data, v->size, &size);
    LSTATUS r = ERROR_SUCCESS;
    if (data) {
        if (*count < size)
            r = ERROR_MORE_DATA;
        else
            memcpy(data, src, size);
    }
    if (count)
        *count = size;
    free(conv);
    return r;
}

static LSTATUS query_value(HKEY hkey, LPCWSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data,
                           LPDWORD count, int ansi)
{
    if (reserved || (data && !count))
        return ERROR_INVALID_PARAMETER;
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k) {
        struct reg_value *v = find_value(k, name);
        err = v ? copy_value_data(v, type, data, count, ansi) : ERROR_FILE_NOT_FOUND;
    }
    pthread_mutex_unlock(&reg_lock);
    if (rl_log_level >= RL_LOG_DEBUG) {
        char n[256];
        rl_w2utf8(name ? name : (const WCHAR[]){ 0 }, n, sizeof n);
        DEBUG("RegQueryValueEx%s(%p, \"%s\") = %d", ansi ? "A" : "W", hkey, n, (int)err);
    }
    return err;
}

static LSTATUS WINAPI adv_RegQueryValueExW(HKEY hkey, LPCWSTR name, LPDWORD reserved, LPDWORD type,
                                           LPBYTE data, LPDWORD count)
{
    return query_value(hkey, name, reserved, type, data, count, 0);
}
RL_EXPORT("advapi32.dll", "RegQueryValueExW", adv_RegQueryValueExW);

static LSTATUS WINAPI adv_RegQueryValueExA(HKEY hkey, LPCSTR name, LPDWORD reserved, LPDWORD type,
                                           LPBYTE data, LPDWORD count)
{
    WCHAR *w = a2w_dup(name);
    LSTATUS r = query_value(hkey, w, reserved, type, data, count, 1);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegQueryValueExA", adv_RegQueryValueExA);

/* Legacy: the default value of subkey; an unset default reads as "". */
static LSTATUS legacy_query(HKEY hkey, LPCWSTR subkey, LPBYTE data, LONG *count, int ansi)
{
    HKEY sub = hkey;
    LSTATUS r;
    if (subkey && *subkey && (r = reg_open(hkey, subkey, &sub)))
        return r;
    r = query_value(sub, NULL, NULL, NULL, data, (LPDWORD)count, ansi);
    if (sub != hkey)
        adv_RegCloseKey(sub);
    if (r == ERROR_FILE_NOT_FOUND) {
        DWORD unit = ansi ? 1 : sizeof(WCHAR);
        if (data)
            memset(data, 0, unit);
        if (count)
            *count = (LONG)unit;
        r = ERROR_SUCCESS;
    }
    return r;
}

static LSTATUS WINAPI adv_RegQueryValueW(HKEY hkey, LPCWSTR subkey, LPWSTR data, LONG *count)
{
    return legacy_query(hkey, subkey, (LPBYTE)data, count, 0);
}
RL_EXPORT("advapi32.dll", "RegQueryValueW", adv_RegQueryValueW);

static LSTATUS WINAPI adv_RegQueryValueA(HKEY hkey, LPCSTR subkey, LPSTR data, LONG *count)
{
    WCHAR *w = a2w_dup(subkey);
    LSTATUS r = legacy_query(hkey, w, (LPBYTE)data, count, 1);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegQueryValueA", adv_RegQueryValueA);

static LSTATUS WINAPI adv_RegDeleteValueW(HKEY hkey, LPCWSTR name)
{
    static const WCHAR empty[1] = { 0 };
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k) {
        err = ERROR_FILE_NOT_FOUND;
        for (struct reg_value **pp = &k->values; *pp; pp = &(*pp)->next) {
            if (!rl_wcsicmp((*pp)->name, name ? name : empty)) {
                struct reg_value *v = *pp;
                *pp = v->next;
                free(v->name);
                free(v->data);
                free(v);
                k->mtime = now_filetime();
                err = ERROR_SUCCESS;
                break;
            }
        }
    }
    pthread_mutex_unlock(&reg_lock);
    return err;
}
RL_EXPORT("advapi32.dll", "RegDeleteValueW", adv_RegDeleteValueW);

static LSTATUS WINAPI adv_RegDeleteValueA(HKEY hkey, LPCSTR name)
{
    WCHAR *w = a2w_dup(name);
    LSTATUS r = adv_RegDeleteValueW(hkey, w);
    free(w);
    return r;
}
RL_EXPORT("advapi32.dll", "RegDeleteValueA", adv_RegDeleteValueA);

/* ---- Enumeration ---- */

/* Copies a name into a caller buffer of *len characters (W or 1252). On
 * success *len becomes the length without the terminator; if it does not
 * fit, ERROR_MORE_DATA and *len stays as it was (Windows behaviour). */
static LSTATUS copy_name(LPCWSTR name, void *buf, LPDWORD len, int ansi)
{
    size_t n = rl_wcslen(name);
    if (n >= *len)
        return ERROR_MORE_DATA;
    if (ansi)
        rl_w2a(name, (int)n, buf, n + 1);
    else
        memcpy(buf, name, (n + 1) * sizeof(WCHAR));
    *len = (DWORD)n;
    return ERROR_SUCCESS;
}

static LSTATUS enum_key(HKEY hkey, DWORD index, void *name, LPDWORD name_len, LPDWORD reserved,
                        void *klass, LPDWORD class_len, LPFILETIME ft, int ansi)
{
    if (!name || !name_len || reserved)
        return ERROR_INVALID_PARAMETER;
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k) {
        struct reg_key *c = k->children;
        for (DWORD i = 0; c && i < index; i++)
            c = c->next;
        if (!c) {
            err = ERROR_NO_MORE_ITEMS;
        } else {
            static const WCHAR empty[1] = { 0 };
            LPCWSTR cls = c->klass ? c->klass : empty;
            if (class_len && rl_wcslen(cls) >= *class_len && klass) {
                err = ERROR_MORE_DATA;
            } else if (!(err = copy_name(c->name, name, name_len, ansi))) {
                if (class_len) {
                    DWORD cl = *class_len;
                    if (klass)
                        copy_name(cls, klass, &cl, ansi);
                    *class_len = (DWORD)rl_wcslen(cls);
                }
                if (ft)
                    *ft = c->mtime;
            }
        }
    }
    pthread_mutex_unlock(&reg_lock);
    return err;
}

static LSTATUS WINAPI adv_RegEnumKeyExW(HKEY hkey, DWORD index, LPWSTR name, LPDWORD name_len,
                                        LPDWORD reserved, LPWSTR klass, LPDWORD class_len, LPFILETIME ft)
{
    return enum_key(hkey, index, name, name_len, reserved, klass, class_len, ft, 0);
}
RL_EXPORT("advapi32.dll", "RegEnumKeyExW", adv_RegEnumKeyExW);

static LSTATUS WINAPI adv_RegEnumKeyExA(HKEY hkey, DWORD index, LPSTR name, LPDWORD name_len,
                                        LPDWORD reserved, LPSTR klass, LPDWORD class_len, LPFILETIME ft)
{
    return enum_key(hkey, index, name, name_len, reserved, klass, class_len, ft, 1);
}
RL_EXPORT("advapi32.dll", "RegEnumKeyExA", adv_RegEnumKeyExA);

static LSTATUS WINAPI adv_RegEnumKeyW(HKEY hkey, DWORD index, LPWSTR name, DWORD name_len)
{
    return enum_key(hkey, index, name, &name_len, NULL, NULL, NULL, NULL, 0);
}
RL_EXPORT("advapi32.dll", "RegEnumKeyW", adv_RegEnumKeyW);

static LSTATUS WINAPI adv_RegEnumKeyA(HKEY hkey, DWORD index, LPSTR name, DWORD name_len)
{
    return enum_key(hkey, index, name, &name_len, NULL, NULL, NULL, NULL, 1);
}
RL_EXPORT("advapi32.dll", "RegEnumKeyA", adv_RegEnumKeyA);

static LSTATUS enum_value(HKEY hkey, DWORD index, void *name, LPDWORD name_len, LPDWORD reserved,
                          LPDWORD type, LPBYTE data, LPDWORD count, int ansi)
{
    if (!name_len || reserved || (data && !count))
        return ERROR_INVALID_PARAMETER;
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k) {
        struct reg_value *v = k->values;
        for (DWORD i = 0; v && i < index; i++)
            v = v->next;
        if (!v) {
            err = ERROR_NO_MORE_ITEMS;
        } else if (name && rl_wcslen(v->name) >= *name_len) {
            err = ERROR_MORE_DATA;
        } else {
            DWORD nl = *name_len;
            if (name)
                copy_name(v->name, name, &nl, ansi);
            else
                nl = (DWORD)rl_wcslen(v->name);
            err = copy_value_data(v, type, data, count, ansi);
            if (!err)
                *name_len = nl;
        }
    }
    pthread_mutex_unlock(&reg_lock);
    return err;
}

static LSTATUS WINAPI adv_RegEnumValueW(HKEY hkey, DWORD index, LPWSTR name, LPDWORD name_len,
                                        LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD count)
{
    return enum_value(hkey, index, name, name_len, reserved, type, data, count, 0);
}
RL_EXPORT("advapi32.dll", "RegEnumValueW", adv_RegEnumValueW);

static LSTATUS WINAPI adv_RegEnumValueA(HKEY hkey, DWORD index, LPSTR name, LPDWORD name_len,
                                        LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD count)
{
    return enum_value(hkey, index, name, name_len, reserved, type, data, count, 1);
}
RL_EXPORT("advapi32.dll", "RegEnumValueA", adv_RegEnumValueA);

/* Counts and longest names (characters, no terminator) and data (bytes as
 * stored, i.e. UTF-16 for strings, also for the A function as in Wine). */
static LSTATUS query_info(HKEY hkey, void *klass, LPDWORD class_len, LPDWORD reserved, LPDWORD subkeys,
                          LPDWORD max_subkey, LPDWORD max_class, LPDWORD values, LPDWORD max_value_name,
                          LPDWORD max_value, LPDWORD security, LPFILETIME ft, int ansi)
{
    if (reserved)
        return ERROR_INVALID_PARAMETER;
    LONG err = ERROR_SUCCESS;
    pthread_mutex_lock(&reg_lock);
    struct reg_key *k = key_from_hkey(hkey, &err, 0);
    if (k) {
        static const WCHAR empty[1] = { 0 };
        LPCWSTR cls = k->klass ? k->klass : empty;
        if (class_len) {
            if (klass && copy_name(cls, klass, class_len, ansi))
                err = ERROR_MORE_DATA;
            else
                *class_len = (DWORD)rl_wcslen(cls);
        }
        DWORD nsub = 0, msub = 0, mcls = 0, nval = 0, mname = 0, mdata = 0;
        for (struct reg_key *c = k->children; c; c = c->next) {
            nsub++;
            DWORD l = (DWORD)rl_wcslen(c->name);
            if (l > msub)
                msub = l;
            l = c->klass ? (DWORD)rl_wcslen(c->klass) : 0;
            if (l > mcls)
                mcls = l;
        }
        for (struct reg_value *v = k->values; v; v = v->next) {
            nval++;
            DWORD l = (DWORD)rl_wcslen(v->name);
            if (l > mname)
                mname = l;
            if (v->size > mdata)
                mdata = v->size;
        }
        if (subkeys) *subkeys = nsub;
        if (max_subkey) *max_subkey = msub;
        if (max_class) *max_class = mcls;
        if (values) *values = nval;
        if (max_value_name) *max_value_name = mname;
        if (max_value) *max_value = mdata;
        if (security) *security = 0;
        if (ft) *ft = k->mtime;
    }
    pthread_mutex_unlock(&reg_lock);
    return err;
}

static LSTATUS WINAPI adv_RegQueryInfoKeyW(HKEY hkey, LPWSTR klass, LPDWORD class_len, LPDWORD reserved,
                                           LPDWORD subkeys, LPDWORD max_subkey, LPDWORD max_class,
                                           LPDWORD values, LPDWORD max_value_name, LPDWORD max_value,
                                           LPDWORD security, LPFILETIME ft)
{
    return query_info(hkey, klass, class_len, reserved, subkeys, max_subkey, max_class, values,
                      max_value_name, max_value, security, ft, 0);
}
RL_EXPORT("advapi32.dll", "RegQueryInfoKeyW", adv_RegQueryInfoKeyW);

static LSTATUS WINAPI adv_RegQueryInfoKeyA(HKEY hkey, LPSTR klass, LPDWORD class_len, LPDWORD reserved,
                                           LPDWORD subkeys, LPDWORD max_subkey, LPDWORD max_class,
                                           LPDWORD values, LPDWORD max_value_name, LPDWORD max_value,
                                           LPDWORD security, LPFILETIME ft)
{
    return query_info(hkey, klass, class_len, reserved, subkeys, max_subkey, max_class, values,
                      max_value_name, max_value, security, ft, 1);
}
RL_EXPORT("advapi32.dll", "RegQueryInfoKeyA", adv_RegQueryInfoKeyA);

/* ---- User name ----
 * Core.dll asks with a 256-character buffer and keeps the alphanumerics.
 * Sizes count the terminator, on success and on ERROR_INSUFFICIENT_BUFFER. */

static const char user_name[] = "Player";

static BOOL WINAPI adv_GetUserNameW(LPWSTR buf, LPDWORD size)
{
    DWORD need = (DWORD)sizeof user_name;
    if (!size) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!buf || *size < need) {
        *size = need;
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    rl_utf82w(user_name, buf, need);
    *size = need;
    return TRUE;
}
RL_EXPORT("advapi32.dll", "GetUserNameW", adv_GetUserNameW);

static BOOL WINAPI adv_GetUserNameA(LPSTR buf, LPDWORD size)
{
    DWORD need = (DWORD)sizeof user_name;
    if (!size) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!buf || *size < need) {
        *size = need;
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buf, user_name, need);
    *size = need;
    return TRUE;
}
RL_EXPORT("advapi32.dll", "GetUserNameA", adv_GetUserNameA);

/* RtlGenRandom: the static CRT in RuneI.dll finds it with GetProcAddress
 * for rand_s. */
static BOOLEAN WINAPI adv_SystemFunction036(PVOID buf, ULONG len)
{
    BYTE *p = buf;
    while (len) {
        ssize_t n = getrandom(p, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return FALSE;
        p += n;
        len -= (ULONG)n;
    }
    return TRUE;
}
RL_EXPORT("advapi32.dll", "SystemFunction036", adv_SystemFunction036);
