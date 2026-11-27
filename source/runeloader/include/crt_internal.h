/* Shared declarations of the msvcr90/msvcp90 implementation (src/crt_*.c). */
#pragma once

#include "rl.h"

#include <stdarg.h>
#include <stddef.h>

_Static_assert(sizeof(va_list) == sizeof(void *), "i386 va_list is a plain pointer");

/* A va_list as the game passes it (the address of its next stack argument). */
static inline va_list crt_va_from_ptr(void *p)
{
    va_list ap;
    __builtin_memcpy(&ap, &p, sizeof p);
    return ap;
}

/* ---- errno (MSVC numbering, per thread) ---- */
#define CRT_EPERM 1
#define CRT_ENOENT 2
#define CRT_EIO 5
#define CRT_EBADF 9
#define CRT_ENOMEM 12
#define CRT_EACCES 13
#define CRT_EEXIST 17
#define CRT_ENOTDIR 20
#define CRT_EISDIR 21
#define CRT_EINVAL 22
#define CRT_EMFILE 24
#define CRT_ENOSPC 28
#define CRT_EDOM 33
#define CRT_ERANGE 34
#define CRT_ENAMETOOLONG 38
#define CRT_ENOTEMPTY 41
#define CRT_EILSEQ 42
#define CRT_STRUNCATE 80

extern __thread int crt_errno;
/* Sets crt_errno from a host (Linux) errno value. */
void crt_set_errno_host(int host_errno);

/* ---- Heap (host malloc; memory handed to the game must be freed with the
 * CRT's free, so everything in the CRT allocates through these) ---- */
void *crt_alloc(size_t n);        /* never returns NULL for n > 0: fatal on exhaustion */

/* ---- printf engine (crt_printf.c) ----
 * The engine pushes characters into a sink. Narrow formats produce bytes,
 * wide formats produce UTF-16 units; the sink decides how to store them. */
typedef struct crt_sink {
    void (*put)(struct crt_sink *s, unsigned ch);
    size_t count;                  /* characters produced so far (maintained by the engine) */
} crt_sink;

/* Formats into sink; returns the number of characters produced, or -1 for a
 * malformed format. ap is consumed. */
int crt_format(crt_sink *s, const void *fmt, int fmt_wide, va_list ap);

/* Buffer sinks used by the sprintf family. */
typedef struct {
    crt_sink base;
    void *buf;
    size_t cap;                    /* characters that may be stored */
    int wide;
} crt_bufsink;
void crt_bufsink_init(crt_bufsink *b, void *buf, size_t cap, int wide);

/* Result of vsnprintf-style output into a bounded buffer with MSVC
 * semantics (_vsnprintf/_vsnwprintf). */
int crt_vsnprintf_msvc(void *buf, size_t count, const void *fmt, int wide, va_list ap);

/* ---- scanf engine (crt_scanf.c) ---- */
int crt_sscanf_engine(const void *src, int src_wide, const void *fmt, int fmt_wide, va_list ap);

/* ---- number parsing (crt_string.c) ----
 * Parses an integer like MSVC's strtoul family. s is narrow or wide. */
unsigned long long crt_parse_integer(const void *s, int wide, const void **end, int base,
                                     int is_signed, int bits, int *overflow);
/* Parses a decimal floating-point number (digits, '.', exponent). Returns
 * the value and sets *end; *end == s if there is no number. */
double crt_parse_double(const void *s, int wide, const void **end);

/* ---- file system helpers (crt_stdio.c) ---- */
int crt_is_wspace(unsigned c);

/* ---- startup (crt_start.c) ---- */
void crt_run_exit_handlers(void);
/* Splits a command line with the MSVC rules; *pargv is one malloc block. */
void crt_parse_cmdline(const char *cl, int *pargc, char ***pargv);
/* Flushes every open stdio stream (crt_stdio.c). */
void crt_flush_all(void);
