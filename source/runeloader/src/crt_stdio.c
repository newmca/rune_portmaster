/* msvcr90: stdio. The game never sees MSVC's FILE layout (it imports no
 * _iob and uses no macros), so a FILE* here is our own struct wrapping a
 * host FILE. Text-mode translation (CRLF), Ctrl-Z end of file and the
 * "ccs=" encodings (ANSI/UTF-8/UTF-16LE with BOM handling) are done here;
 * the host stream is always opened in binary mode.
 *
 * Only function calls on the host FILE (fgetc/fputc/...), never glibc's
 * inline macros, so this also works where the C library lives behind
 * box64's wrappers. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64   /* 64-bit st_size and off_t from the host */
#include "crt_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MSVCR "msvcr90.dll"

enum { ENC_ANSI, ENC_UTF8, ENC_UTF16 };

typedef struct crt_file {
    uint32_t magic;
    FILE *host;
    int text;           /* translate CRLF <-> LF */
    int enc;            /* ENC_*: how fgetws/fputws encode */
    int be;             /* UTF-16 file is big endian (read only) */
    int eof, err;
    int is_std;         /* stdin/stdout/stderr: never closed, no translation */
    int ctrlz;          /* text mode read a Ctrl-Z: end of file until a seek or clearerr */
    int pending;        /* one decoded unit read ahead (-1 none) */
    unsigned hi_surrogate; /* UTF-8 writer: high surrogate waiting for its pair */
} crt_file;

#define CRT_FILE_MAGIC 0x454c4946u

/* __iob_func hands out three 32-byte slots (MSVC's FILE size); the macros
 * stdin/stdout/stderr of a game that uses them point into this array. */
#define CRT_IOB_SLOT 32
static char crt_iob[3 * CRT_IOB_SLOT] __attribute__((aligned(8)));
static crt_file std_files[3];

static crt_file *std_stream(int i)
{
    crt_file *f = &std_files[i];
    if (!f->magic) {
        f->magic = CRT_FILE_MAGIC;
        f->host = i == 0 ? stdin : i == 1 ? stdout : stderr;
        f->is_std = 1;
        f->pending = -1;
    }
    return f;
}

static crt_file *F(void *p)
{
    uintptr_t off = (uintptr_t)p - (uintptr_t)crt_iob;
    if (off < sizeof crt_iob)
        return std_stream((int)(off / CRT_IOB_SLOT));
    crt_file *f = p;
    if (!f || f->magic != CRT_FILE_MAGIC) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    return f;
}

static void *CDECL crt_iob_func(void) { return crt_iob; }
RL_EXPORT(MSVCR, "__iob_func", crt_iob_func);

/* ---- Raw byte layer ---- */

/* Next byte, with CRLF -> LF and Ctrl-Z -> EOF in text mode. */
static int fio_getc(crt_file *f)
{
    if (f->ctrlz)
        return EOF;
    int c = fgetc(f->host);
    if (c == EOF) {
        f->eof = 1;
        return EOF;
    }
    if (f->text) {
        if (c == '\r') {
            int n = fgetc(f->host);
            if (n == '\n')
                return '\n';
            if (n != EOF)
                ungetc(n, f->host);
            return '\r';
        }
        if (c == 0x1a) {
            f->eof = f->ctrlz = 1;
            return EOF;
        }
    }
    return c;
}

static int fio_putc(crt_file *f, int c)
{
    if (f->text && c == '\n' && fputc('\r', f->host) == EOF) {
        f->err = 1;
        return EOF;
    }
    if (fputc(c, f->host) == EOF) {
        f->err = 1;
        return EOF;
    }
    return c;
}

/* ---- Wide layer: decoding and encoding per the stream's encoding ---- */

static int read_unit16(crt_file *f)
{
    int a = fgetc(f->host), b;
    if (a == EOF || (b = fgetc(f->host)) == EOF) {
        f->eof = 1;
        return EOF;
    }
    return f->be ? (a << 8) | b : (b << 8) | a;
}

/* Next UTF-16 unit of the stream (CRLF translated in text mode). */
static int fio_getwc(crt_file *f)
{
    if (f->pending >= 0) {
        int u = f->pending;
        f->pending = -1;
        return u;
    }
    if (f->enc == ENC_UTF16) {
        int u = read_unit16(f);
        if (u == '\r' && f->text) {
            int n = read_unit16(f);
            if (n == '\n')
                return '\n';
            if (n != EOF)
                f->pending = n;
            return '\r';
        }
        return u;
    }
    int c = fio_getc(f);
    if (c == EOF)
        return EOF;
    if (f->enc == ENC_ANSI || c < 0x80)
        return f->enc == ENC_ANSI ? rl_cp1252_to_wc((unsigned char)c) : c;

    /* UTF-8 sequence; malformed bytes become U+FFFD. */
    int need = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : -1;
    if (need < 0)
        return 0xfffd;
    unsigned cp = (unsigned)c & (0x3f >> need);
    for (int i = 0; i < need; i++) {
        int n = fio_getc(f);
        if (n == EOF || (n & 0xc0) != 0x80) {
            if (n != EOF)
                ungetc(n, f->host);
            return 0xfffd;
        }
        cp = (cp << 6) | ((unsigned)n & 0x3f);
    }
    if (cp > 0x10ffff)
        return 0xfffd;
    if (cp > 0xffff) {
        cp -= 0x10000;
        f->pending = (int)(0xdc00 | (cp & 0x3ff));
        return (int)(0xd800 | (cp >> 10));
    }
    return (int)cp;
}

static int put_unit16(crt_file *f, unsigned u)
{
    if (fputc((int)(u & 0xff), f->host) == EOF || fputc((int)(u >> 8), f->host) == EOF) {
        f->err = 1;
        return EOF;
    }
    return 0;
}

static int fio_putwc(crt_file *f, unsigned u)
{
    if (f->enc == ENC_UTF16) {
        if (f->text && u == '\n' && put_unit16(f, '\r') == EOF)
            return EOF;
        return put_unit16(f, u) == EOF ? EOF : (int)u;
    }
    if (f->enc == ENC_ANSI) {
        int c = rl_wc_to_cp1252((WCHAR)u);
        return fio_putc(f, c < 0 ? '?' : c) == EOF ? EOF : (int)u;
    }
    /* UTF-8 */
    unsigned cp = u;
    if (u >= 0xd800 && u < 0xdc00) {
        f->hi_surrogate = u;
        return (int)u;
    }
    if (u >= 0xdc00 && u < 0xe000 && f->hi_surrogate) {
        cp = 0x10000 + ((f->hi_surrogate - 0xd800) << 10) + (u - 0xdc00);
        f->hi_surrogate = 0;
    }
    int rc = 0;
    if (cp < 0x80) {
        rc = fio_putc(f, (int)cp);
    } else if (cp < 0x800) {
        rc = fio_putc(f, (int)(0xc0 | (cp >> 6))) | fio_putc(f, (int)(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        rc = fio_putc(f, (int)(0xe0 | (cp >> 12))) | fio_putc(f, (int)(0x80 | ((cp >> 6) & 0x3f))) |
             fio_putc(f, (int)(0x80 | (cp & 0x3f)));
    } else {
        rc = fio_putc(f, (int)(0xf0 | (cp >> 18))) | fio_putc(f, (int)(0x80 | ((cp >> 12) & 0x3f))) |
             fio_putc(f, (int)(0x80 | ((cp >> 6) & 0x3f))) | fio_putc(f, (int)(0x80 | (cp & 0x3f)));
    }
    return rc == EOF ? EOF : (int)u;
}

/* ---- Opening ---- */

/* Parses an fopen mode. Returns 0, or -1 for an invalid mode. */
static int parse_mode(const char *mode, char *host_mode, int *text, int *enc, int *explicit_enc)
{
    int plus = 0, binary = 0;
    char kind = 0;
    *enc = ENC_ANSI;
    *explicit_enc = 0;
    for (const char *p = mode; *p; p++) {
        if (!strncasecmp(p, "ccs=", 4)) {
            const char *v = p + 4;
            if (!strncasecmp(v, "UTF-8", 5)) *enc = ENC_UTF8;
            else if (!strncasecmp(v, "UTF-16LE", 8) || !strncasecmp(v, "UNICODE", 7)) *enc = ENC_UTF16;
            else return -1;
            *explicit_enc = 1;
            break;
        }
        switch (*p) {
        case 'r': case 'w': case 'a':
            if (kind)
                return -1;
            kind = *p;
            break;
        case '+': plus = 1; break;
        case 'b': binary = 1; break;
        case 't': binary = 0; break;
        case 'c': case 'n': case 'S': case 'R': case 'T': case 'D': case 'N': case ' ': break;
        case ',': case ';': break;
        default:
            return -1;
        }
    }
    if (!kind)
        return -1;
    snprintf(host_mode, 8, "%c%sb", kind, plus ? "+" : "");
    *text = !binary || *explicit_enc;
    return 0;
}

static void write_bom(crt_file *f)
{
    if (f->enc == ENC_UTF16) {
        fputc(0xff, f->host);
        fputc(0xfe, f->host);
    } else if (f->enc == ENC_UTF8) {
        fputc(0xef, f->host);
        fputc(0xbb, f->host);
        fputc(0xbf, f->host);
    }
}

/* Reads a BOM at the start of a file opened for reading; it overrides the
 * encoding requested with ccs= (as MSVC does). */
static void sniff_bom(crt_file *f)
{
    int a = fgetc(f->host);
    if (a == 0xff || a == 0xfe) {
        int b = fgetc(f->host);
        if ((a == 0xff && b == 0xfe) || (a == 0xfe && b == 0xff)) {
            f->enc = ENC_UTF16;
            f->be = a == 0xfe;
            return;
        }
        if (b != EOF)
            ungetc(b, f->host);
    } else if (a == 0xef) {
        int b = fgetc(f->host), c = b == EOF ? EOF : fgetc(f->host);
        if (b == 0xbb && c == 0xbf) {
            f->enc = ENC_UTF8;
            return;
        }
        if (c != EOF)
            ungetc(c, f->host);
        if (b != EOF)
            ungetc(b, f->host);
    }
    if (a != EOF)
        ungetc(a, f->host);
    clearerr(f->host);
}

static crt_file *open_host_path(const char *host_path, const char *mode)
{
    char hmode[8];
    int text, enc, explicit_enc;
    if (parse_mode(mode, hmode, &text, &enc, &explicit_enc)) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    FILE *h = fopen(host_path, hmode);
    if (!h) {
        crt_set_errno_host(errno);
        return NULL;
    }
    crt_file *f = calloc(1, sizeof *f);
    if (!f) {
        fclose(h);
        crt_errno = CRT_ENOMEM;
        return NULL;
    }
    f->magic = CRT_FILE_MAGIC;
    f->host = h;
    f->text = text;
    f->enc = enc;
    f->pending = -1;

    if (explicit_enc) {
        switch (hmode[0]) {
        case 'r':
            sniff_bom(f);
            break;
        case 'w':
            write_bom(f);
            break;
        default:   /* 'a': a BOM only at the start of an empty file */
            fseek(h, 0, SEEK_END);
            if (ftell(h) == 0)
                write_bom(f);
            break;
        }
    }
    return f;
}

static crt_file *open_a(const char *path, const char *mode)
{
    char host[1024];
    if (!path || !mode) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    if (rl_path_to_host_a(path, host, sizeof host)) {
        crt_errno = CRT_ENAMETOOLONG;
        return NULL;
    }
    return open_host_path(host, mode);
}

static crt_file *open_w(const WCHAR *path, const WCHAR *wmode)
{
    char host[1024], mode[32];
    if (!path || !wmode) {
        crt_errno = CRT_EINVAL;
        return NULL;
    }
    size_t i = 0;
    for (; wmode[i] && i < sizeof mode - 1; i++)
        mode[i] = wmode[i] < 128 ? (char)wmode[i] : '?';
    mode[i] = 0;
    if (rl_path_to_host_w(path, host, sizeof host)) {
        crt_errno = CRT_ENAMETOOLONG;
        return NULL;
    }
    return open_host_path(host, mode);
}

static void *CDECL crt_fopen(const char *path, const char *mode) { return open_a(path, mode); }
RL_EXPORT(MSVCR, "fopen", crt_fopen);

static void *CDECL crt_wfopen(const WCHAR *path, const WCHAR *mode) { return open_w(path, mode); }
RL_EXPORT(MSVCR, "_wfopen", crt_wfopen);

static int CDECL crt_fopen_s(void **pf, const char *path, const char *mode)
{
    if (!pf) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    *pf = open_a(path, mode);
    return *pf ? 0 : crt_errno;
}
RL_EXPORT(MSVCR, "fopen_s", crt_fopen_s);

static int CDECL crt_wfopen_s(void **pf, const WCHAR *path, const WCHAR *mode)
{
    if (!pf) {
        crt_errno = CRT_EINVAL;
        return CRT_EINVAL;
    }
    *pf = open_w(path, mode);
    return *pf ? 0 : crt_errno;
}
RL_EXPORT(MSVCR, "_wfopen_s", crt_wfopen_s);

static int CDECL crt_fclose(void *p)
{
    crt_file *f = F(p);
    if (!f)
        return EOF;
    if (f->is_std)
        return fflush(f->host) ? EOF : 0;
    int r = fclose(f->host);
    f->magic = 0;
    free(f);
    return r ? EOF : 0;
}
RL_EXPORT(MSVCR, "fclose", crt_fclose);

void crt_flush_all(void)
{
    fflush(NULL);
}

static int CDECL crt_fflush(void *p)
{
    if (!p) {
        crt_flush_all();
        return 0;
    }
    crt_file *f = F(p);
    return f && fflush(f->host) == 0 ? 0 : EOF;
}
RL_EXPORT(MSVCR, "fflush", crt_fflush);

/* ---- Reading and writing ---- */

static size_t CDECL crt_fread(void *buf, size_t size, size_t count, void *p)
{
    crt_file *f = F(p);
    if (!f || !size || !count)
        return 0;
    if (!f->text) {
        size_t n = fread(buf, size, count, f->host);
        if (n < count)
            f->eof = 1;
        return n;
    }
    size_t total = size * count, got = 0;
    unsigned char *d = buf;
    while (got < total) {
        int c = fio_getc(f);
        if (c == EOF)
            break;
        d[got++] = (unsigned char)c;
    }
    return got / size;
}
RL_EXPORT(MSVCR, "fread", crt_fread);

static size_t CDECL crt_fwrite(const void *buf, size_t size, size_t count, void *p)
{
    crt_file *f = F(p);
    if (!f || !size || !count)
        return 0;
    if (!f->text || f->is_std) {
        size_t n = fwrite(buf, size, count, f->host);
        if (n < count)
            f->err = 1;
        return n;
    }
    size_t total = size * count;
    const unsigned char *s = buf;
    for (size_t i = 0; i < total; i++)
        if (fio_putc(f, s[i]) == EOF)
            return i / size;
    return count;
}
RL_EXPORT(MSVCR, "fwrite", crt_fwrite);

static int CDECL crt_fgetc(void *p)
{
    crt_file *f = F(p);
    return f ? fio_getc(f) : EOF;
}
RL_EXPORT(MSVCR, "fgetc", crt_fgetc);
RL_EXPORT(MSVCR, "getc", crt_fgetc);

static int CDECL crt_fputc(int c, void *p)
{
    crt_file *f = F(p);
    return f && fio_putc(f, c & 0xff) != EOF ? (c & 0xff) : EOF;
}
RL_EXPORT(MSVCR, "fputc", crt_fputc);
RL_EXPORT(MSVCR, "putc", crt_fputc);

static int CDECL crt_ungetc(int c, void *p)
{
    crt_file *f = F(p);
    if (!f || c == EOF)
        return EOF;
    f->eof = 0;
    return ungetc(c, f->host);
}
RL_EXPORT(MSVCR, "ungetc", crt_ungetc);

static char *CDECL crt_fgets(char *buf, int n, void *p)
{
    crt_file *f = F(p);
    if (!f || !buf || n <= 0)
        return NULL;
    int i = 0;
    while (i < n - 1) {
        int c = fio_getc(f);
        if (c == EOF)
            break;
        buf[i++] = (char)c;
        if (c == '\n')
            break;
    }
    if (!i)
        return NULL;
    buf[i] = 0;
    return buf;
}
RL_EXPORT(MSVCR, "fgets", crt_fgets);

static WCHAR *CDECL crt_fgetws(WCHAR *buf, int n, void *p)
{
    crt_file *f = F(p);
    if (!f || !buf || n <= 0)
        return NULL;
    int i = 0;
    while (i < n - 1) {
        int c = fio_getwc(f);
        if (c == EOF)
            break;
        buf[i++] = (WCHAR)c;
        if (c == '\n')
            break;
    }
    if (!i)
        return NULL;
    buf[i] = 0;
    return buf;
}
RL_EXPORT(MSVCR, "fgetws", crt_fgetws);

static unsigned CDECL crt_fgetwc(void *p)
{
    crt_file *f = F(p);
    int c = f ? fio_getwc(f) : EOF;
    return c == EOF ? 0xffffu : (unsigned)c;
}
RL_EXPORT(MSVCR, "fgetwc", crt_fgetwc);

static int CDECL crt_fputs(const char *s, void *p)
{
    crt_file *f = F(p);
    if (!f || !s)
        return EOF;
    for (; *s; s++)
        if (fio_putc(f, (unsigned char)*s) == EOF)
            return EOF;
    return 0;
}
RL_EXPORT(MSVCR, "fputs", crt_fputs);

static int CDECL crt_fputws(const WCHAR *s, void *p)
{
    crt_file *f = F(p);
    if (!f || !s)
        return -1;
    for (; *s; s++)
        if (fio_putwc(f, *s) == EOF)
            return -1;
    return 0;
}
RL_EXPORT(MSVCR, "fputws", crt_fputws);

static unsigned CDECL crt_fputwc(unsigned c, void *p)
{
    crt_file *f = F(p);
    return f && fio_putwc(f, c & 0xffff) != EOF ? (c & 0xffff) : 0xffffu;
}
RL_EXPORT(MSVCR, "fputwc", crt_fputwc);

static int CDECL crt_puts(const char *s)
{
    crt_file *f = std_stream(1);
    return (crt_fputs(s, f) == EOF || fio_putc(f, '\n') == EOF) ? EOF : 0;
}
RL_EXPORT(MSVCR, "puts", crt_puts);

static int CDECL crt_putchar(int c) { return crt_fputc(c, std_stream(1)); }
RL_EXPORT(MSVCR, "putchar", crt_putchar);

static int CDECL crt_feof(void *p)
{
    crt_file *f = F(p);
    return f && (f->eof || feof(f->host)) ? 1 : 0;
}
RL_EXPORT(MSVCR, "feof", crt_feof);

static int CDECL crt_ferror(void *p)
{
    crt_file *f = F(p);
    return f && (f->err || ferror(f->host)) ? 1 : 0;
}
RL_EXPORT(MSVCR, "ferror", crt_ferror);

static void CDECL crt_clearerr(void *p)
{
    crt_file *f = F(p);
    if (f) {
        f->eof = f->err = f->ctrlz = 0;
        clearerr(f->host);
    }
}
RL_EXPORT(MSVCR, "clearerr", crt_clearerr);

static int CDECL crt_fileno(void *p)
{
    crt_file *f = F(p);
    return f ? fileno(f->host) : -1;
}
RL_EXPORT(MSVCR, "_fileno", crt_fileno);

static int CDECL crt_setvbuf(void *p, char *buf, int mode, size_t size)
{
    crt_file *f = F(p);
    if (!f)
        return -1;
    /* _IOFBF 0, _IOLBF 0x40 and _IONBF 4 in MSVC; host values differ. */
    int hmode = mode == 4 ? _IONBF : mode == 0x40 ? _IOLBF : _IOFBF;
    return setvbuf(f->host, buf, hmode, size);
}
RL_EXPORT(MSVCR, "setvbuf", crt_setvbuf);

/* ---- Positioning ---- */

static int seek_common(void *p, int64_t off, int origin)
{
    crt_file *f = F(p);
    if (!f)
        return -1;
    if (origin < 0 || origin > 2) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    f->eof = f->ctrlz = 0;
    f->pending = -1;
    f->hi_surrogate = 0;
    if (fseeko(f->host, (off_t)off, origin == 0 ? SEEK_SET : origin == 1 ? SEEK_CUR : SEEK_END)) {
        crt_set_errno_host(errno);
        return -1;
    }
    return 0;
}

static int CDECL crt_fseek(void *p, long off, int origin) { return seek_common(p, off, origin); }
RL_EXPORT(MSVCR, "fseek", crt_fseek);

static int CDECL crt_fseeki64(void *p, int64_t off, int origin) { return seek_common(p, off, origin); }
RL_EXPORT(MSVCR, "_fseeki64", crt_fseeki64);

static long CDECL crt_ftell(void *p)
{
    crt_file *f = F(p);
    if (!f)
        return -1;
    long r = ftell(f->host);
    if (r < 0)
        crt_set_errno_host(errno);
    return r;
}
RL_EXPORT(MSVCR, "ftell", crt_ftell);

static int64_t CDECL crt_ftelli64(void *p)
{
    crt_file *f = F(p);
    if (!f)
        return -1;
    off_t r = ftello(f->host);
    if (r < 0)
        crt_set_errno_host(errno);
    return r;
}
RL_EXPORT(MSVCR, "_ftelli64", crt_ftelli64);

static void CDECL crt_rewind(void *p)
{
    if (seek_common(p, 0, 0) == 0)
        crt_clearerr(p);
}
RL_EXPORT(MSVCR, "rewind", crt_rewind);

/* ---- Formatted output ---- */

typedef struct {
    crt_sink base;
    crt_file *f;
    int wide;
} stream_sink;

static void stream_put(crt_sink *s, unsigned ch)
{
    stream_sink *ss = (stream_sink *)s;
    if (ss->wide || ss->f->enc != ENC_ANSI) {
        unsigned u = ss->wide ? ch : rl_cp1252_to_wc((unsigned char)ch);
        fio_putwc(ss->f, u);
    } else {
        fio_putc(ss->f, (int)(ch & 0xff));
    }
}

static int vfprintf_common(crt_file *f, const void *fmt, int wide, va_list ap)
{
    if (!f || !fmt) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    stream_sink ss = { { stream_put, 0 }, f, wide };
    int n = crt_format(&ss.base, fmt, wide, ap);
    return f->err ? -1 : n;
}

#define VA_BODY(last, call) \
    va_list ap;             \
    va_start(ap, last);     \
    int r = call;           \
    va_end(ap);             \
    return r

static int CDECL crt_fprintf(void *p, const char *fmt, ...) { VA_BODY(fmt, vfprintf_common(F(p), fmt, 0, ap)); }
RL_EXPORT(MSVCR, "fprintf", crt_fprintf);
static int CDECL crt_vfprintf(void *p, const char *fmt, void *args) { return vfprintf_common(F(p), fmt, 0, crt_va_from_ptr(args)); }
RL_EXPORT(MSVCR, "vfprintf", crt_vfprintf);
static int CDECL crt_printf(const char *fmt, ...) { VA_BODY(fmt, vfprintf_common(std_stream(1), fmt, 0, ap)); }
RL_EXPORT(MSVCR, "printf", crt_printf);
static int CDECL crt_vprintf(const char *fmt, void *args) { return vfprintf_common(std_stream(1), fmt, 0, crt_va_from_ptr(args)); }
RL_EXPORT(MSVCR, "vprintf", crt_vprintf);
static int CDECL crt_fwprintf(void *p, const WCHAR *fmt, ...) { VA_BODY(fmt, vfprintf_common(F(p), fmt, 1, ap)); }
RL_EXPORT(MSVCR, "fwprintf", crt_fwprintf);
static int CDECL crt_vfwprintf(void *p, const WCHAR *fmt, void *args) { return vfprintf_common(F(p), fmt, 1, crt_va_from_ptr(args)); }
RL_EXPORT(MSVCR, "vfwprintf", crt_vfwprintf);
static int CDECL crt_wprintf(const WCHAR *fmt, ...) { VA_BODY(fmt, vfprintf_common(std_stream(1), fmt, 1, ap)); }
RL_EXPORT(MSVCR, "wprintf", crt_wprintf);

/* ---- Console ---- */

static int CDECL crt_getch(void) { return 0; }
RL_EXPORT(MSVCR, "_getch", crt_getch);

static int CDECL crt_kbhit(void) { return 0; }
RL_EXPORT(MSVCR, "_kbhit", crt_kbhit);
