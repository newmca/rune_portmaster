/* kernel32 memory: heaps, Global/Local allocation, VirtualAlloc and friends,
 * pointer probing and memory status. */
#define _GNU_SOURCE
#include "k32_sys.h"

#include <errno.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysinfo.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

#define PAGE_SIZE_      4096u
#define ALLOC_GRANULARITY 0x10000u

/* ====================================================================
 * Heaps
 *
 * Every block carries a 16-byte header (keeps the 16-byte alignment glibc
 * gives malloc) holding the requested size, so HeapSize is exact, and the
 * owning heap. Blocks of private heaps are also chained so HeapDestroy can
 * release them; the process heap needs no chain.
 * ==================================================================== */

#define HEAP_NO_SERIALIZE             0x01
#define HEAP_GENERATE_EXCEPTIONS      0x04
#define HEAP_ZERO_MEMORY              0x08
#define HEAP_REALLOC_IN_PLACE_ONLY    0x10
#define HEAP_MAGIC                    0x50414548u   /* "HEAP" */
#define PROCESS_HEAP_HANDLE           ((HANDLE)(uintptr_t)0x00150000)   /* PEB->ProcessHeap, see core_thread.c */
#define MAX_HEAP_REQUEST              0x7ffff000u

struct heap;
struct hhdr {
    uint32_t size;
    struct heap *heap;
    struct hhdr *prev, *next;
};
_Static_assert(sizeof(struct hhdr) == 16, "heap header keeps 16-byte alignment (i386 build)");

struct heap {
    uint32_t magic;
    DWORD flags;
    int is_process;
    pthread_mutex_t lock;   /* guards the block chain of private heaps */
    struct hhdr *head;
};

static struct heap process_heap = { HEAP_MAGIC, 0, 1, PTHREAD_MUTEX_INITIALIZER, NULL };

static struct heap *heap_from_handle(HANDLE h)
{
    if (h == PROCESS_HEAP_HANDLE)
        return &process_heap;
    struct heap *p = h;
    if (!p || ((uintptr_t)p & 3) || p->magic != HEAP_MAGIC) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return NULL;
    }
    return p;
}

static void chain_link(struct hhdr *b)
{
    struct heap *h = b->heap;
    if (h->is_process)
        return;
    pthread_mutex_lock(&h->lock);
    b->prev = NULL;
    b->next = h->head;
    if (h->head)
        h->head->prev = b;
    h->head = b;
    pthread_mutex_unlock(&h->lock);
}

static void chain_unlink_locked(struct hhdr *b)
{
    if (b->prev)
        b->prev->next = b->next;
    else
        b->heap->head = b->next;
    if (b->next)
        b->next->prev = b->prev;
}

static void *heap_alloc(struct heap *h, DWORD flags, SIZE_T size)
{
    if (size > MAX_HEAP_REQUEST) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    struct hhdr *b = (flags & HEAP_ZERO_MEMORY) ? calloc(1, size + sizeof *b) : malloc(size + sizeof *b);
    if (!b) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    b->size = (uint32_t)size;
    b->heap = h;
    chain_link(b);
    return b + 1;
}

static void heap_free(void *p)
{
    struct hhdr *b = (struct hhdr *)p - 1;
    if (!b->heap->is_process) {
        pthread_mutex_lock(&b->heap->lock);
        chain_unlink_locked(b);
        pthread_mutex_unlock(&b->heap->lock);
    }
    free(b);
}

static void *heap_realloc(DWORD flags, void *p, SIZE_T size)
{
    struct hhdr *b = (struct hhdr *)p - 1;
    struct heap *h = b->heap;
    size_t old = b->size;
    if (size > MAX_HEAP_REQUEST) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    if (flags & HEAP_REALLOC_IN_PLACE_ONLY) {
        /* glibc cannot be told "do not move", but the slack malloc already
         * granted can be used without moving. */
        if (size + sizeof *b > malloc_usable_size(b)) {
            rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
        b->size = (uint32_t)size;
        if ((flags & HEAP_ZERO_MEMORY) && size > old)
            memset((char *)p + old, 0, size - old);
        return p;
    }
    int tracked = !h->is_process;
    if (tracked)
        pthread_mutex_lock(&h->lock);   /* neighbours' links must not change while the block moves */
    struct hhdr *nb = realloc(b, size + sizeof *b);
    if (!nb) {
        if (tracked)
            pthread_mutex_unlock(&h->lock);
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    if (tracked) {
        if (nb != b) {
            if (nb->prev) nb->prev->next = nb; else h->head = nb;
            if (nb->next) nb->next->prev = nb;
        }
        pthread_mutex_unlock(&h->lock);
    }
    nb->size = (uint32_t)size;
    if ((flags & HEAP_ZERO_MEMORY) && size > old)
        memset((char *)(nb + 1) + old, 0, size - old);
    return nb + 1;
}

static HANDLE WINAPI k32_GetProcessHeap(void)
{
    return PROCESS_HEAP_HANDLE;
}
RL_EXPORT("kernel32.dll", "GetProcessHeap", k32_GetProcessHeap);

static HANDLE WINAPI k32_HeapCreate(DWORD options, SIZE_T initial, SIZE_T max)
{
    struct heap *h = calloc(1, sizeof *h);
    if (!h) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    h->magic = HEAP_MAGIC;
    h->flags = options;
    pthread_mutex_init(&h->lock, NULL);
    return h;
}
RL_EXPORT("kernel32.dll", "HeapCreate", k32_HeapCreate);

static BOOL WINAPI k32_HeapDestroy(HANDLE hh)
{
    struct heap *h = heap_from_handle(hh);
    if (!h)
        return FALSE;
    if (h->is_process) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    pthread_mutex_lock(&h->lock);
    h->magic = 0;   /* later use of the stale handle is rejected */
    for (struct hhdr *b = h->head, *next; b; b = next) {
        next = b->next;
        free(b);
    }
    pthread_mutex_unlock(&h->lock);
    pthread_mutex_destroy(&h->lock);
    free(h);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "HeapDestroy", k32_HeapDestroy);

static LPVOID WINAPI k32_HeapAlloc(HANDLE hh, DWORD flags, SIZE_T size)
{
    struct heap *h = heap_from_handle(hh);
    return h ? heap_alloc(h, flags | h->flags, size) : NULL;
}
RL_EXPORT("kernel32.dll", "HeapAlloc", k32_HeapAlloc);

static LPVOID WINAPI k32_HeapReAlloc(HANDLE hh, DWORD flags, LPVOID p, SIZE_T size)
{
    struct heap *h = heap_from_handle(hh);
    if (!h)
        return NULL;
    if (!p) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    return heap_realloc(flags | h->flags, p, size);
}
RL_EXPORT("kernel32.dll", "HeapReAlloc", k32_HeapReAlloc);

static BOOL WINAPI k32_HeapFree(HANDLE hh, DWORD flags, LPVOID p)
{
    if (!heap_from_handle(hh))
        return FALSE;
    if (p)
        heap_free(p);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "HeapFree", k32_HeapFree);

static SIZE_T WINAPI k32_HeapSize(HANDLE hh, DWORD flags, LPCVOID p)
{
    if (!heap_from_handle(hh) || !p)
        return (SIZE_T)-1;
    return ((const struct hhdr *)p - 1)->size;
}
RL_EXPORT("kernel32.dll", "HeapSize", k32_HeapSize);

/* ====================================================================
 * Global / Local
 *
 * Both families are the process heap. Moveable blocks are not really
 * movable: the "handle" is the pointer and GlobalLock returns it as is.
 * ==================================================================== */

#define LMEM_MOVEABLE 0x0002
#define LMEM_ZEROINIT 0x0040
#define LMEM_MODIFY   0x0080

void *k32_local_alloc(DWORD flags, SIZE_T size)
{
    return heap_alloc(&process_heap, (flags & LMEM_ZEROINIT) ? HEAP_ZERO_MEMORY : 0, size);
}

static HANDLE WINAPI k32_LocalAlloc(UINT flags, SIZE_T size)
{
    return k32_local_alloc(flags, size);
}
RL_EXPORT("kernel32.dll", "LocalAlloc", k32_LocalAlloc);
RL_EXPORT("kernel32.dll", "GlobalAlloc", k32_LocalAlloc);

static HANDLE WINAPI k32_LocalFree(HANDLE h)
{
    if (h)
        heap_free(h);
    return NULL;   /* NULL means success */
}
RL_EXPORT("kernel32.dll", "LocalFree", k32_LocalFree);
RL_EXPORT("kernel32.dll", "GlobalFree", k32_LocalFree);

static HANDLE WINAPI k32_LocalReAlloc(HANDLE h, SIZE_T size, UINT flags)
{
    if (!h) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return NULL;
    }
    if (flags & LMEM_MODIFY)
        return h;   /* only the (meaningless here) flags change */
    DWORD hf = 0;
    if (flags & LMEM_ZEROINIT)
        hf |= HEAP_ZERO_MEMORY;
    if (!(flags & LMEM_MOVEABLE))
        hf |= HEAP_REALLOC_IN_PLACE_ONLY;   /* a fixed block may only grow where it stands */
    return heap_realloc(hf, h, size);
}
RL_EXPORT("kernel32.dll", "LocalReAlloc", k32_LocalReAlloc);
RL_EXPORT("kernel32.dll", "GlobalReAlloc", k32_LocalReAlloc);

static SIZE_T WINAPI k32_LocalSize(HANDLE h)
{
    if (!h) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    return ((const struct hhdr *)h - 1)->size;
}
RL_EXPORT("kernel32.dll", "GlobalSize", k32_LocalSize);
RL_EXPORT("kernel32.dll", "LocalSize", k32_LocalSize);

static LPVOID WINAPI k32_GlobalLock(HANDLE h)
{
    if (!h)
        rl_set_last_error(ERROR_INVALID_HANDLE);
    return h;
}
RL_EXPORT("kernel32.dll", "GlobalLock", k32_GlobalLock);
RL_EXPORT("kernel32.dll", "LocalLock", k32_GlobalLock);

static BOOL WINAPI k32_GlobalUnlock(HANDLE h)
{
    rl_set_last_error(ERROR_SUCCESS);   /* lock count is zero: FALSE with NO_ERROR */
    return FALSE;
}
RL_EXPORT("kernel32.dll", "GlobalUnlock", k32_GlobalUnlock);
RL_EXPORT("kernel32.dll", "LocalUnlock", k32_GlobalUnlock);

/* ====================================================================
 * /proc/self/maps: the host's view of every mapping, used for pointer
 * probing and for VirtualQuery/VirtualProtect on memory VirtualAlloc did
 * not create (PE images, stacks, the C heap).
 * ==================================================================== */

struct mapping {
    uintptr_t start, end;
    int prot;   /* PROT_* */
};

/* Finds the mapping containing addr. If none does, *next is the start of
 * the following mapping (0 if none) and the return value is 0. */
static int maps_find(uintptr_t addr, struct mapping *m, uintptr_t *next)
{
    FILE *f = fopen("/proc/self/maps", "r");
    char line[512];
    int found = 0;
    *next = 0;
    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long s, e;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &s, &e, perms) != 3)
            continue;
        if (addr >= s && addr < e) {
            m->start = s;
            m->end = e;
            m->prot = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) |
                      (perms[2] == 'x' ? PROT_EXEC : 0);
            found = 1;
            break;
        }
        if (s > addr && (!*next || s < *next))
            *next = s;
    }
    fclose(f);
    return found;
}

/* True if every byte of [p, p+n) lies in mappings with all of `need`. */
static int range_accessible(const void *p, SIZE_T n, int need)
{
    uintptr_t a = (uintptr_t)p;
    if (!n)
        return 1;
    if (a + n < a)
        return 0;
    /* Windows never maps the first 64 KB; under box64's 32-bit mode
     * /proc/self/maps does not reliably show the 32-bit address space, so
     * NULL-pointer checks must not depend on it. */
    if (a < 0x10000)
        return 0;
    uintptr_t end = a + n;
    while (a < end) {
        struct mapping m;
        uintptr_t next;
        if (!maps_find(a, &m, &next) || (m.prot & need) != need)
            return 0;
        a = m.end;
    }
    return 1;
}

static BOOL WINAPI k32_IsBadReadPtr(LPCVOID p, UINT n)
{
    return !range_accessible(p, n, PROT_READ);
}
RL_EXPORT("kernel32.dll", "IsBadReadPtr", k32_IsBadReadPtr);

static BOOL WINAPI k32_IsBadWritePtr(LPVOID p, UINT n)
{
    return !range_accessible(p, n, PROT_WRITE);
}
RL_EXPORT("kernel32.dll", "IsBadWritePtr", k32_IsBadWritePtr);

/* ====================================================================
 * Virtual memory
 *
 * Each VirtualAlloc reservation is one mmap(PROT_NONE) plus a per-page
 * table (committed bit and PAGE_* protection). Commit is mprotect, decommit
 * re-maps the pages so they come back zeroed.
 * ==================================================================== */

#define PAGE_NOACCESS          0x01
#define PAGE_READONLY          0x02
#define PAGE_READWRITE         0x04
#define PAGE_WRITECOPY         0x08
#define PAGE_EXECUTE           0x10
#define PAGE_EXECUTE_READ      0x20
#define PAGE_EXECUTE_READWRITE 0x40
#define PAGE_EXECUTE_WRITECOPY 0x80
#define PAGE_GUARD             0x100
#define MEM_COMMIT             0x1000
#define MEM_RESERVE            0x2000
#define MEM_DECOMMIT           0x4000
#define MEM_RELEASE            0x8000
#define MEM_FREE               0x10000
#define MEM_PRIVATE            0x20000
#define MEM_IMAGE              0x1000000
#define MEM_RESET              0x80000

#define PG_COMMITTED 0x80000000u

struct vregion {
    struct vregion *next;
    uintptr_t base;
    size_t size;            /* bytes, page multiple */
    DWORD alloc_protect;    /* flProtect of the reserving call */
    uint32_t *pages;        /* per page: PG_COMMITTED | PAGE_* */
};

static struct vregion *vregions;
static pthread_mutex_t vm_lock = PTHREAD_MUTEX_INITIALIZER;

/* PAGE_* to PROT_*; -1 for a value Windows rejects. PAGE_GUARD pages are
 * inaccessible: guard-page exceptions are not emulated. */
static int prot_to_posix(DWORD p)
{
    int guard = (p & PAGE_GUARD) != 0;
    switch (p & ~(DWORD)(PAGE_GUARD | 0x200 | 0x400)) {
    case PAGE_NOACCESS: return PROT_NONE;
    case PAGE_READONLY: return guard ? PROT_NONE : PROT_READ;
    case PAGE_READWRITE: case PAGE_WRITECOPY: return guard ? PROT_NONE : PROT_READ | PROT_WRITE;
    case PAGE_EXECUTE: case PAGE_EXECUTE_READ: return guard ? PROT_NONE : PROT_READ | PROT_EXEC;
    case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY:
        return guard ? PROT_NONE : PROT_READ | PROT_WRITE | PROT_EXEC;
    default: return -1;
    }
}

static DWORD posix_to_prot(int prot)
{
    int rwx = prot & (PROT_READ | PROT_WRITE | PROT_EXEC);
    if (rwx & PROT_EXEC)
        return (rwx & PROT_WRITE) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    if (rwx & PROT_WRITE)
        return PAGE_READWRITE;
    return rwx ? PAGE_READONLY : PAGE_NOACCESS;
}

static struct vregion *vregion_find(uintptr_t addr)
{
    for (struct vregion *r = vregions; r; r = r->next)
        if (addr >= r->base && addr < r->base + r->size)
            return r;
    return NULL;
}

static uintptr_t page_down(uintptr_t a) { return a & ~(uintptr_t)(PAGE_SIZE_ - 1); }
static uintptr_t page_up(uintptr_t a) { return (a + PAGE_SIZE_ - 1) & ~(uintptr_t)(PAGE_SIZE_ - 1); }

/* Maps a PROT_NONE reservation of `size` bytes: at `want` if non-zero
 * (MAP_FIXED_NOREPLACE semantics, never over something else), otherwise
 * anywhere on a 64 KB boundary like Windows. Returns the base or 0. */
static uintptr_t reserve_pages(uintptr_t want, size_t size)
{
    int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
    if (want) {
        void *p = mmap((void *)want, size, PROT_NONE, flags | MAP_FIXED_NOREPLACE, -1, 0);
        if (p == MAP_FAILED)
            return 0;
        if ((uintptr_t)p != want) {   /* kernel without MAP_FIXED_NOREPLACE treated it as a hint */
            munmap(p, size);
            return 0;
        }
        return want;
    }
    size_t span = size + ALLOC_GRANULARITY - PAGE_SIZE_;
    void *p = mmap(NULL, span, PROT_NONE, flags, -1, 0);
    if (p == MAP_FAILED)
        return 0;
    uintptr_t lo = (uintptr_t)p, base = (lo + ALLOC_GRANULARITY - 1) & ~(uintptr_t)(ALLOC_GRANULARITY - 1);
    if (base > lo)
        munmap((void *)lo, base - lo);
    uintptr_t hi = lo + span, end = base + size;
    if (hi > end)
        munmap((void *)end, hi - end);
    return base;
}

static struct vregion *vregion_create(uintptr_t base, size_t size, DWORD protect)
{
    struct vregion *r = calloc(1, sizeof *r);
    if (r)
        r->pages = calloc(size / PAGE_SIZE_, sizeof *r->pages);
    if (!r || !r->pages) {
        free(r);
        return NULL;
    }
    r->base = base;
    r->size = size;
    r->alloc_protect = protect;
    r->next = vregions;
    vregions = r;
    return r;
}

/* Commits [a, a+len) of region r. Lock held. */
static int vregion_commit(struct vregion *r, uintptr_t a, size_t len, DWORD protect)
{
    int posix = prot_to_posix(protect);
    if (mprotect((void *)a, len, posix)) {
        rl_set_last_error(rl_errno_to_win32(errno));
        return -1;
    }
    for (uintptr_t p = a; p < a + len; p += PAGE_SIZE_)
        r->pages[(p - r->base) / PAGE_SIZE_] = PG_COMMITTED | (protect & 0x7ff);
    return 0;
}

static LPVOID WINAPI k32_VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect)
{
    if (!(type & (MEM_COMMIT | MEM_RESERVE | MEM_RESET)) || !size ||
        (type & ~(DWORD)(MEM_COMMIT | MEM_RESERVE | MEM_RESET | 0x100000 /* TOP_DOWN */ | 0x400000 /* WRITE_WATCH */))) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if ((type & (MEM_COMMIT | MEM_RESERVE)) && prot_to_posix(protect) < 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    uintptr_t a = (uintptr_t)addr;
    LPVOID result = NULL;
    pthread_mutex_lock(&vm_lock);

    if (type & MEM_RESET) {
        /* Contents become undefined; keeping them is allowed. */
        struct vregion *r = vregion_find(a);
        if (r && a + size <= r->base + r->size)
            result = addr;
        else
            rl_set_last_error(ERROR_INVALID_ADDRESS);
        goto out;
    }

    if ((type & MEM_RESERVE) || !addr) {
        /* Reserve (and commit): a bare MEM_COMMIT without an address still
         * needs a fresh region. */
        uintptr_t base = a ? a & ~(uintptr_t)(ALLOC_GRANULARITY - 1) : 0;
        size_t span = a ? page_up(a + size) - base : page_up(size);
        if (!span || span < size) {
            rl_set_last_error(ERROR_INVALID_PARAMETER);
            goto out;
        }
        uintptr_t got = reserve_pages(base, span);
        if (!got) {
            rl_set_last_error(a ? ERROR_INVALID_ADDRESS : ERROR_NOT_ENOUGH_MEMORY);
            goto out;
        }
        struct vregion *r = vregion_create(got, span, protect);
        if (!r) {
            munmap((void *)got, span);
            rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
            goto out;
        }
        if ((type & MEM_COMMIT) && vregion_commit(r, got, span, protect)) {
            if (r == vregions)
                vregions = r->next;
            munmap((void *)got, span);
            free(r->pages);
            free(r);
            goto out;
        }
        result = (LPVOID)got;   /* Windows reports the 64 KB aligned base */
        goto out;
    }

    /* MEM_COMMIT inside an existing reservation. */
    {
        struct vregion *r = vregion_find(a);
        uintptr_t lo = page_down(a), hi = page_up(a + size);
        if (!r || hi > r->base + r->size || hi < lo) {
            rl_set_last_error(ERROR_INVALID_ADDRESS);
            goto out;
        }
        if (vregion_commit(r, lo, hi - lo, protect))
            goto out;
        result = (LPVOID)lo;
    }
out:
    pthread_mutex_unlock(&vm_lock);
    return result;
}
RL_EXPORT("kernel32.dll", "VirtualAlloc", k32_VirtualAlloc);

static BOOL WINAPI k32_VirtualFree(LPVOID addr, SIZE_T size, DWORD type)
{
    BOOL ok = FALSE;
    uintptr_t a = (uintptr_t)addr;
    if ((type != MEM_RELEASE && type != MEM_DECOMMIT) || !addr) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    pthread_mutex_lock(&vm_lock);
    struct vregion *r = vregion_find(a);
    if (!r) {
        rl_set_last_error(ERROR_INVALID_ADDRESS);
    } else if (type == MEM_RELEASE) {
        if (size || a != r->base) {
            rl_set_last_error(ERROR_INVALID_PARAMETER);
        } else {
            munmap((void *)r->base, r->size);
            for (struct vregion **p = &vregions; *p; p = &(*p)->next)
                if (*p == r) {
                    *p = r->next;
                    break;
                }
            free(r->pages);
            free(r);
            ok = TRUE;
        }
    } else {
        uintptr_t lo = page_down(a), hi;
        if (!size && a == r->base)
            hi = r->base + r->size;   /* size 0 at the base: the whole region */
        else if (!size)
            hi = lo;
        else
            hi = page_up(a + size);
        if (hi <= lo || hi > r->base + r->size) {
            rl_set_last_error(ERROR_INVALID_PARAMETER);
        } else if (mmap((void *)lo, hi - lo, PROT_NONE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) {
            rl_set_last_error(rl_errno_to_win32(errno));
        } else {
            /* A fresh mapping replaces the old pages, so a later commit is zeroed. */
            memset(&r->pages[(lo - r->base) / PAGE_SIZE_], 0, (hi - lo) / PAGE_SIZE_ * sizeof *r->pages);
            ok = TRUE;
        }
    }
    pthread_mutex_unlock(&vm_lock);
    return ok;
}
RL_EXPORT("kernel32.dll", "VirtualFree", k32_VirtualFree);

static BOOL WINAPI k32_VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, DWORD *old)
{
    int posix = prot_to_posix(protect);
    if (!old) {
        rl_set_last_error(ERROR_NOACCESS);
        return FALSE;
    }
    if (posix < 0 || !size) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    uintptr_t lo = page_down((uintptr_t)addr), hi = page_up((uintptr_t)addr + size);
    BOOL ok = FALSE;
    pthread_mutex_lock(&vm_lock);
    struct vregion *r = vregion_find(lo);
    if (r) {
        if (hi > r->base + r->size) {
            rl_set_last_error(ERROR_INVALID_ADDRESS);
        } else {
            size_t first = (lo - r->base) / PAGE_SIZE_, n = (hi - lo) / PAGE_SIZE_, i;
            for (i = 0; i < n; i++)
                if (!(r->pages[first + i] & PG_COMMITTED))
                    break;
            if (i < n) {
                rl_set_last_error(ERROR_INVALID_ADDRESS);   /* reserved but not committed */
            } else {
                *old = r->pages[first] & 0x7ff;
                ok = vregion_commit(r, lo, hi - lo, protect) == 0;
            }
        }
    } else {
        /* Not ours (PE sections, C heap): the host mapping is the truth. */
        struct mapping m;
        uintptr_t next;
        if (!maps_find(lo, &m, &next)) {
            rl_set_last_error(ERROR_INVALID_ADDRESS);
        } else {
            *old = posix_to_prot(m.prot);
            if (mprotect((void *)lo, hi - lo, posix))
                rl_set_last_error(rl_errno_to_win32(errno));
            else
                ok = TRUE;
        }
    }
    pthread_mutex_unlock(&vm_lock);
    return ok;
}
RL_EXPORT("kernel32.dll", "VirtualProtect", k32_VirtualProtect);

typedef struct {
    LPVOID BaseAddress, AllocationBase;
    DWORD AllocationProtect;
    SIZE_T RegionSize;
    DWORD State, Protect, Type;
} MEMORY_BASIC_INFORMATION;
_Static_assert(sizeof(MEMORY_BASIC_INFORMATION) == 28, "MEMORY_BASIC_INFORMATION size");

static SIZE_T WINAPI k32_VirtualQuery(LPCVOID addr, MEMORY_BASIC_INFORMATION *mbi, SIZE_T len)
{
    if (len < sizeof *mbi) {
        rl_set_last_error(ERROR_BAD_LENGTH);
        return 0;
    }
    uintptr_t a = page_down((uintptr_t)addr);
    memset(mbi, 0, sizeof *mbi);
    mbi->BaseAddress = (LPVOID)a;

    pthread_mutex_lock(&vm_lock);
    struct vregion *r = vregion_find(a);
    if (r) {
        size_t first = (a - r->base) / PAGE_SIZE_, total = r->size / PAGE_SIZE_, n = 1;
        uint32_t st = r->pages[first];
        while (first + n < total && r->pages[first + n] == st)
            n++;
        mbi->AllocationBase = (LPVOID)r->base;
        mbi->AllocationProtect = r->alloc_protect;
        mbi->RegionSize = n * PAGE_SIZE_;
        mbi->State = (st & PG_COMMITTED) ? MEM_COMMIT : MEM_RESERVE;
        mbi->Protect = (st & PG_COMMITTED) ? (st & 0x7ff) : 0;
        mbi->Type = MEM_PRIVATE;
        pthread_mutex_unlock(&vm_lock);
        return sizeof *mbi;
    }
    pthread_mutex_unlock(&vm_lock);

    struct mapping m;
    uintptr_t next;
    if (maps_find(a, &m, &next)) {
        rl_module *mod = rl_module_by_addr((void *)a);
        mbi->AllocationBase = mod ? (LPVOID)mod->base : (LPVOID)m.start;
        mbi->RegionSize = m.end - a;
        mbi->State = MEM_COMMIT;
        mbi->AllocationProtect = mbi->Protect = posix_to_prot(m.prot);
        mbi->Type = mod ? MEM_IMAGE : MEM_PRIVATE;
    } else {
        mbi->RegionSize = (next ? next : 0xffff0000u) - a;
        mbi->State = MEM_FREE;
        mbi->AllocationProtect = PAGE_NOACCESS;
    }
    return sizeof *mbi;
}
RL_EXPORT("kernel32.dll", "VirtualQuery", k32_VirtualQuery);

/* ====================================================================
 * Memory status
 * ==================================================================== */

/* GlobalMemoryStatusEx lives in k32_info.c with GlobalMemoryStatus. */
