/* Shared services of the win package: the user lock, the handle table for
 * windows, menus, icons and GDI objects, string helpers and a resource
 * directory walker for mapped PE images. */
#include "user32_private.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- Lock ---- */

static pthread_mutex_t user_mutex;
static pthread_once_t user_once = PTHREAD_ONCE_INIT;

static void init_mutex(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&user_mutex, &a);
    pthread_mutexattr_destroy(&a);
}

void win_lock(void)
{
    pthread_once(&user_once, init_mutex);
    pthread_mutex_lock(&user_mutex);
}

void win_unlock(void)
{
    pthread_mutex_unlock(&user_mutex);
}

/* ---- Handle table ---- */

#define WH_SLOTS 16384
static struct { void *obj; uint16_t uniq; uint8_t type; } slots[WH_SLOTS];
static int next_slot = 1;

static int slot_of(HANDLE h, int *uniq)
{
    uintptr_t v = (uintptr_t)h;
    if (v & 3 || v >> 31)
        return -1;
    int idx = (int)((v & 0xffff) >> 2);
    *uniq = (int)(v >> 16);
    if (idx <= 0 || idx >= WH_SLOTS || !*uniq)
        return -1;
    return idx;
}

HANDLE wh_alloc(void *obj, int type)
{
    win_lock();
    int i, n;
    for (n = 0, i = next_slot; n < WH_SLOTS; n++, i = (i + 1) % WH_SLOTS)
        if (i > 0 && !slots[i].obj)
            break;
    if (n == WH_SLOTS) {
        win_unlock();
        ERR("user handle table full");
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    slots[i].obj = obj;
    slots[i].type = (uint8_t)type;
    slots[i].uniq = (uint16_t)(slots[i].uniq % 0x7fff + 1);
    next_slot = i + 1;
    HANDLE h = (HANDLE)(uintptr_t)(((uintptr_t)slots[i].uniq << 16) | ((uintptr_t)i << 2));
    win_unlock();
    return h;
}

void *wh_get(HANDLE h, int type)
{
    int uniq, i = slot_of(h, &uniq);
    if (i < 0)
        return NULL;
    void *obj = NULL;
    win_lock();
    if (slots[i].obj && slots[i].uniq == uniq && (type == WH_ANY || slots[i].type == type))
        obj = slots[i].obj;
    win_unlock();
    return obj;
}

int wh_type(HANDLE h)
{
    int uniq, i = slot_of(h, &uniq);
    if (i < 0)
        return 0;
    int t = 0;
    win_lock();
    if (slots[i].obj && slots[i].uniq == uniq)
        t = slots[i].type;
    win_unlock();
    return t;
}

void wh_free(HANDLE h)
{
    int uniq, i = slot_of(h, &uniq);
    if (i < 0)
        return;
    win_lock();
    if (slots[i].obj && slots[i].uniq == uniq) {
        slots[i].obj = NULL;
        slots[i].type = 0;
    }
    win_unlock();
}

int wh_next(int type, int index, void **obj, HANDLE *h)
{
    win_lock();
    for (int i = index < 1 ? 1 : index; i < WH_SLOTS; i++) {
        if (slots[i].obj && (type == WH_ANY || slots[i].type == type)) {
            *obj = slots[i].obj;
            *h = (HANDLE)(uintptr_t)(((uintptr_t)slots[i].uniq << 16) | ((uintptr_t)i << 2));
            win_unlock();
            return i + 1;
        }
    }
    win_unlock();
    return -1;
}

/* ---- Time ---- */

DWORD win_ticks(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

/* ---- Strings ---- */

WCHAR *win_a2w_dup(LPCSTR s)
{
    if (!s || IS_INTRESOURCE(s))
        return (WCHAR *)s;
    size_t n = strlen(s);
    WCHAR *w = malloc((n + 1) * sizeof(WCHAR));
    rl_a2w(s, (int)n, w, n + 1);
    w[n] = 0;
    return w;
}

char *win_w2a_dup(LPCWSTR s)
{
    if (!s || IS_INTRESOURCE(s))
        return (char *)s;
    size_t n = rl_wcslen(s);
    char *a = malloc(n * 2 + 1);
    size_t m = rl_w2a(s, (int)n, a, n * 2 + 1);
    a[m] = 0;
    return a;
}

int win_name_eq(LPCWSTR a, LPCWSTR b)
{
    if (IS_INTRESOURCE(a) || IS_INTRESOURCE(b))
        return a == b;
    return !rl_wcsicmp(a, b);
}

/* ---- Resources ----
 * Layout (PE/COFF spec): a three level directory tree (type, name,
 * language) of IMAGE_RESOURCE_DIRECTORY nodes, each followed by named
 * entries (sorted, upper case) and then id entries. */

typedef struct {
    DWORD Characteristics, TimeDateStamp;
    WORD MajorVersion, MinorVersion, NumberOfNamedEntries, NumberOfIdEntries;
} RES_DIR;
typedef struct { DWORD Name, OffsetToData; } RES_ENTRY;
typedef struct { DWORD OffsetToData, Size, CodePage, Reserved; } RES_DATA;
_Static_assert(sizeof(RES_DIR) == 16 && sizeof(RES_ENTRY) == 8 && sizeof(RES_DATA) == 16, "resource layout");

struct res_view {
    const uint8_t *base;
    uint32_t image_size;
    const uint8_t *root;
    uint32_t root_size;
};

static int res_view(HMODULE mod, struct res_view *v)
{
    if (!mod) {
        if (!rl_exe_module || !rl_exe_module->base)
            return 0;
        mod = (HMODULE)rl_exe_module->base;
    }
    const uint8_t *b = mod;
    if (b[0] != 'M' || b[1] != 'Z')
        return 0;
    uint32_t lfanew;
    memcpy(&lfanew, b + 0x3c, 4);
    const uint8_t *nt = b + lfanew;
    if (memcmp(nt, "PE\0\0", 4))
        return 0;
    const uint8_t *opt = nt + 24;
    uint16_t magic;
    memcpy(&magic, opt, 2);
    if (magic != 0x10b)
        return 0;
    uint32_t size_image, ndirs, rva, size;
    memcpy(&size_image, opt + 56, 4);
    memcpy(&ndirs, opt + 92, 4);
    if (ndirs < 3)
        return 0;
    memcpy(&rva, opt + 96 + 2 * 8, 4);
    memcpy(&size, opt + 96 + 2 * 8 + 4, 4);
    if (!rva || !size || rva >= size_image || size > size_image - rva)
        return 0;
    v->base = b;
    v->image_size = size_image;
    v->root = b + rva;
    v->root_size = size;
    return 1;
}

/* Entry of dir matching id (an integer or a string; "#123" means 123), or
 * the first entry if id is the wildcard (uintptr_t)-1. */
static const RES_ENTRY *res_lookup(const struct res_view *v, const RES_DIR *dir, LPCWSTR id)
{
    if ((const uint8_t *)dir < v->root || (const uint8_t *)(dir + 1) > v->root + v->root_size)
        return NULL;
    const RES_ENTRY *e = (const RES_ENTRY *)(dir + 1);
    int named = dir->NumberOfNamedEntries, total = named + dir->NumberOfIdEntries;
    if ((const uint8_t *)(e + total) > v->root + v->root_size)
        return NULL;
    if (id == (LPCWSTR)(uintptr_t)-1)
        return total ? e : NULL;
    uintptr_t num = 0;
    int is_num = IS_INTRESOURCE(id);
    if (is_num) {
        num = (uintptr_t)id;
    } else if (id[0] == '#') {
        is_num = 1;
        for (LPCWSTR p = id + 1; *p >= '0' && *p <= '9'; p++)
            num = num * 10 + (*p - '0');
    }
    if (is_num) {
        for (int i = named; i < total; i++)
            if (!(e[i].Name & 0x80000000u) && e[i].Name == num)
                return &e[i];
        return NULL;
    }
    size_t len = rl_wcslen(id);
    for (int i = 0; i < named; i++) {
        if (!(e[i].Name & 0x80000000u))
            continue;
        uint32_t off = e[i].Name & 0x7fffffffu;
        if (off + 2 > v->root_size)
            continue;
        const uint8_t *s = v->root + off;
        uint16_t n;
        memcpy(&n, s, 2);
        if (n != len || off + 2 + 2u * n > v->root_size)
            continue;
        int eq = 1;
        for (size_t k = 0; k < len && eq; k++) {
            WCHAR c;
            memcpy(&c, s + 2 + 2 * k, 2);
            eq = rl_towupper(c) == rl_towupper(id[k]);
        }
        if (eq)
            return &e[i];
    }
    return NULL;
}

static const RES_DIR *res_subdir(const struct res_view *v, const RES_ENTRY *e)
{
    if (!e || !(e->OffsetToData & 0x80000000u))
        return NULL;
    uint32_t off = e->OffsetToData & 0x7fffffffu;
    if (off + sizeof(RES_DIR) > v->root_size)
        return NULL;
    return (const RES_DIR *)(v->root + off);
}

const void *win_find_resource(HMODULE mod, LPCWSTR type, LPCWSTR name, DWORD *size)
{
    struct res_view v;
    if (!res_view(mod, &v)) {
        rl_set_last_error(ERROR_RESOURCE_DATA_NOT_FOUND);
        return NULL;
    }
    const RES_DIR *d = res_subdir(&v, res_lookup(&v, (const RES_DIR *)v.root, type));
    if (!d) {
        rl_set_last_error(ERROR_RESOURCE_TYPE_NOT_FOUND);
        return NULL;
    }
    d = res_subdir(&v, res_lookup(&v, d, name));
    if (!d) {
        rl_set_last_error(ERROR_RESOURCE_NAME_NOT_FOUND);
        return NULL;
    }
    /* Language: the game ships one per resource; take the first. */
    const RES_ENTRY *le = res_lookup(&v, d, (LPCWSTR)(uintptr_t)-1);
    if (!le || (le->OffsetToData & 0x80000000u) || le->OffsetToData + sizeof(RES_DATA) > v.root_size) {
        rl_set_last_error(ERROR_RESOURCE_NAME_NOT_FOUND);
        return NULL;
    }
    const RES_DATA *data = (const RES_DATA *)(v.root + le->OffsetToData);
    if (data->OffsetToData >= v.image_size || data->Size > v.image_size - data->OffsetToData) {
        rl_set_last_error(ERROR_RESOURCE_DATA_NOT_FOUND);
        return NULL;
    }
    if (size)
        *size = data->Size;
    return v.base + data->OffsetToData;
}
