/* msvcr90: heap functions. The host allocator serves the game; everything
 * the CRT hands out (strings, std::string buffers, onexit tables) comes from
 * it too, so the game's free() works on all of it. */
#define _GNU_SOURCE
#include "crt_internal.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

static void *CDECL crt_malloc(size_t n) { return malloc(n); }
RL_EXPORT("msvcr90.dll", "malloc", crt_malloc);

static void CDECL crt_free(void *p) { free(p); }
RL_EXPORT("msvcr90.dll", "free", crt_free);

static void *CDECL crt_calloc(size_t n, size_t size) { return calloc(n, size); }
RL_EXPORT("msvcr90.dll", "calloc", crt_calloc);

/* MSVC: realloc(p, 0) frees p and returns NULL. */
static void *CDECL crt_realloc(void *p, size_t n)
{
    if (p && n == 0) {
        free(p);
        return NULL;
    }
    return realloc(p, n);
}
RL_EXPORT("msvcr90.dll", "realloc", crt_realloc);

static size_t CDECL crt_msize(void *p) { return p ? malloc_usable_size(p) : (size_t)-1; }
RL_EXPORT("msvcr90.dll", "_msize", crt_msize);

static void *CDECL crt_aligned_malloc(size_t size, size_t align)
{
    void *p = NULL;
    if (align < sizeof(void *))
        align = sizeof(void *);
    if (align & (align - 1)) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    if (posix_memalign(&p, align, size ? size : 1))
        return NULL;
    return p;
}
RL_EXPORT("msvcr90.dll", "_aligned_malloc", crt_aligned_malloc);

static void CDECL crt_aligned_free(void *p) { free(p); }
RL_EXPORT("msvcr90.dll", "_aligned_free", crt_aligned_free);

/* operator new/delete. MSVC throws std::bad_alloc on failure; nothing in the
 * game recovers from that, so running out of memory is fatal. */
static void *CDECL crt_operator_new(size_t n) { return crt_alloc(n); }
RL_EXPORT("msvcr90.dll", "??2@YAPAXI@Z", crt_operator_new);
RL_EXPORT("msvcr90.dll", "??_U@YAPAXI@Z", crt_operator_new);

static void CDECL crt_operator_delete(void *p) { free(p); }
RL_EXPORT("msvcr90.dll", "??3@YAXPAX@Z", crt_operator_delete);
RL_EXPORT("msvcr90.dll", "??_V@YAXPAX@Z", crt_operator_delete);
