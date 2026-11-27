/* msvcr90: file system functions (remove, rename, directories, _stat, cwd).
 * Paths go through the loader's Windows -> host translation. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64   /* 64-bit st_size and off_t from the host */
#include "crt_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MSVCR "msvcr90.dll"
#define HOST_PATH 1024

static int host_a(const char *path, char *out)
{
    if (!path || rl_path_to_host_a(path, out, HOST_PATH)) {
        crt_errno = path ? CRT_ENAMETOOLONG : CRT_EINVAL;
        return -1;
    }
    return 0;
}

static int host_w(const WCHAR *path, char *out)
{
    if (!path || rl_path_to_host_w(path, out, HOST_PATH)) {
        crt_errno = path ? CRT_ENAMETOOLONG : CRT_EINVAL;
        return -1;
    }
    return 0;
}

static int finish(int r)
{
    if (r) {
        crt_set_errno_host(errno);
        return -1;
    }
    return 0;
}

/* ---- remove / rename / directories ---- */

static int do_remove(const char *host)
{
    if (unlink(host) == 0)
        return 0;
    if (errno == EISDIR)
        errno = EACCES;   /* MSVC: removing a directory is "access denied" */
    return finish(-1);
}

static int CDECL crt_remove(const char *p) { char h[HOST_PATH]; return host_a(p, h) ? -1 : do_remove(h); }
RL_EXPORT(MSVCR, "remove", crt_remove);
RL_EXPORT(MSVCR, "_unlink", crt_remove);
static int CDECL crt_wremove(const WCHAR *p) { char h[HOST_PATH]; return host_w(p, h) ? -1 : do_remove(h); }
RL_EXPORT(MSVCR, "_wremove", crt_wremove);
RL_EXPORT(MSVCR, "_wunlink", crt_wremove);

/* Windows refuses to rename onto an existing file. */
static int do_rename(const char *from, const char *to)
{
    struct stat st;
    if (lstat(to, &st) == 0) {
        crt_errno = CRT_EEXIST;
        return -1;
    }
    return finish(rename(from, to));
}

static int CDECL crt_rename(const char *a, const char *b)
{
    char ha[HOST_PATH], hb[HOST_PATH];
    return host_a(a, ha) || host_a(b, hb) ? -1 : do_rename(ha, hb);
}
RL_EXPORT(MSVCR, "rename", crt_rename);

static int CDECL crt_wrename(const WCHAR *a, const WCHAR *b)
{
    char ha[HOST_PATH], hb[HOST_PATH];
    return host_w(a, ha) || host_w(b, hb) ? -1 : do_rename(ha, hb);
}
RL_EXPORT(MSVCR, "_wrename", crt_wrename);

static int CDECL crt_mkdir(const char *p) { char h[HOST_PATH]; return host_a(p, h) ? -1 : finish(mkdir(h, 0777)); }
RL_EXPORT(MSVCR, "_mkdir", crt_mkdir);
static int CDECL crt_wmkdir(const WCHAR *p) { char h[HOST_PATH]; return host_w(p, h) ? -1 : finish(mkdir(h, 0777)); }
RL_EXPORT(MSVCR, "_wmkdir", crt_wmkdir);
static int CDECL crt_rmdir(const char *p) { char h[HOST_PATH]; return host_a(p, h) ? -1 : finish(rmdir(h)); }
RL_EXPORT(MSVCR, "_rmdir", crt_rmdir);
static int CDECL crt_wrmdir(const WCHAR *p) { char h[HOST_PATH]; return host_w(p, h) ? -1 : finish(rmdir(h)); }
RL_EXPORT(MSVCR, "_wrmdir", crt_wrmdir);
static int CDECL crt_chdir(const char *p) { char h[HOST_PATH]; return host_a(p, h) ? -1 : finish(chdir(h)); }
RL_EXPORT(MSVCR, "_chdir", crt_chdir);
static int CDECL crt_wchdir(const WCHAR *p) { char h[HOST_PATH]; return host_w(p, h) ? -1 : finish(chdir(h)); }
RL_EXPORT(MSVCR, "_wchdir", crt_wchdir);

/* mode: 0 exists, 2 write, 4 read, 6 both (as _access). */
static int do_access(const char *host, int mode)
{
    if (mode & ~6) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    return finish(access(host, F_OK | ((mode & 4) ? R_OK : 0) | ((mode & 2) ? W_OK : 0)));
}
static int CDECL crt_access(const char *p, int mode) { char h[HOST_PATH]; return host_a(p, h) ? -1 : do_access(h, mode); }
RL_EXPORT(MSVCR, "_access", crt_access);
static int CDECL crt_waccess(const WCHAR *p, int mode) { char h[HOST_PATH]; return host_w(p, h) ? -1 : do_access(h, mode); }
RL_EXPORT(MSVCR, "_waccess", crt_waccess);

/* ---- current directory ---- */

static int cwd_windows(char *out, size_t size)
{
    char host[HOST_PATH];
    if (!getcwd(host, sizeof host)) {
        crt_set_errno_host(errno);
        return -1;
    }
    rl_path_to_win_a(host, out, size);
    return 0;
}

static char *CDECL crt_getcwd(char *buf, int size)
{
    char win[HOST_PATH];
    if (cwd_windows(win, sizeof win))
        return NULL;
    size_t need = strlen(win) + 1;
    if (!buf) {
        buf = malloc(size > 0 && (size_t)size > need ? (size_t)size : need);
        if (!buf) {
            crt_errno = CRT_ENOMEM;
            return NULL;
        }
    } else if (size <= 0 || (size_t)size < need) {
        crt_errno = size <= 0 ? CRT_EINVAL : CRT_ERANGE;
        return NULL;
    }
    memcpy(buf, win, need);
    return buf;
}
RL_EXPORT(MSVCR, "_getcwd", crt_getcwd);

static WCHAR *CDECL crt_wgetcwd(WCHAR *buf, int size)
{
    char win[HOST_PATH];
    if (cwd_windows(win, sizeof win))
        return NULL;
    size_t need = strlen(win) + 1;   /* paths are ASCII or UTF-8: an upper bound */
    if (!buf) {
        buf = malloc((size > 0 && (size_t)size > need ? (size_t)size : need) * sizeof(WCHAR));
        if (!buf) {
            crt_errno = CRT_ENOMEM;
            return NULL;
        }
        rl_utf82w(win, buf, need);
        return buf;
    }
    WCHAR *tmp = rl_utf82w_dup(win);
    size_t wneed = rl_wcslen(tmp) + 1;
    if (size <= 0 || (size_t)size < wneed) {
        free(tmp);
        crt_errno = size <= 0 ? CRT_EINVAL : CRT_ERANGE;
        return NULL;
    }
    memcpy(buf, tmp, wneed * sizeof(WCHAR));
    free(tmp);
    return buf;
}
RL_EXPORT(MSVCR, "_wgetcwd", crt_wgetcwd);

/* ---- _stat64i32 ---- */

/* struct _stat64i32 of the 32-bit Windows CRT. */
struct crt_stat64i32 {
    unsigned st_dev;
    unsigned short st_ino;
    unsigned short st_mode;
    short st_nlink;
    short st_uid;
    short st_gid;
    unsigned st_rdev;
    int32_t st_size;
    LONGLONG st_atime_;
    LONGLONG st_mtime_;
    LONGLONG st_ctime_;
};
_Static_assert(offsetof(struct crt_stat64i32, st_ino) == 4, "st_ino");
_Static_assert(offsetof(struct crt_stat64i32, st_mode) == 6, "st_mode");
_Static_assert(offsetof(struct crt_stat64i32, st_nlink) == 8, "st_nlink");
_Static_assert(offsetof(struct crt_stat64i32, st_rdev) == 16, "st_rdev");
_Static_assert(offsetof(struct crt_stat64i32, st_size) == 20, "st_size");
_Static_assert(offsetof(struct crt_stat64i32, st_atime_) == 24, "st_atime");
_Static_assert(offsetof(struct crt_stat64i32, st_mtime_) == 32, "st_mtime");
_Static_assert(offsetof(struct crt_stat64i32, st_ctime_) == 40, "st_ctime");
_Static_assert(sizeof(struct crt_stat64i32) == 48, "struct _stat64i32");

#define CRT_S_IFDIR 0x4000
#define CRT_S_IFREG 0x8000
#define CRT_EOVERFLOW 132

static int do_stat(const char *host, struct crt_stat64i32 *out)
{
    struct stat st;
    if (stat(host, &st)) {
        crt_set_errno_host(errno);
        return -1;
    }
    if (S_ISREG(st.st_mode) && st.st_size > 0x7fffffffLL) {
        crt_errno = CRT_EOVERFLOW;
        return -1;
    }
    memset(out, 0, sizeof *out);
    out->st_dev = out->st_rdev = 2;   /* drive C: */
    out->st_nlink = 1;
    if (S_ISDIR(st.st_mode)) {
        out->st_mode = CRT_S_IFDIR | 0x1ff;
    } else {
        /* Windows reports user bits replicated to group and other. */
        unsigned m = 0x100;
        if (st.st_mode & S_IWUSR)
            m |= 0x80;
        const char *dot = strrchr(host, '.');
        if (dot && (!strcasecmp(dot, ".exe") || !strcasecmp(dot, ".com") ||
                    !strcasecmp(dot, ".bat") || !strcasecmp(dot, ".cmd")))
            m |= 0x40;
        out->st_mode = (unsigned short)(CRT_S_IFREG | m | ((m & 0x1c0) >> 3) | ((m & 0x1c0) >> 6));
        out->st_size = (int32_t)st.st_size;
    }
    out->st_atime_ = st.st_atim.tv_sec;
    out->st_mtime_ = st.st_mtim.tv_sec;
    out->st_ctime_ = st.st_ctim.tv_sec;
    return 0;
}

static int CDECL crt_stat64i32(const char *p, struct crt_stat64i32 *buf)
{
    char h[HOST_PATH];
    if (!buf) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    return host_a(p, h) ? -1 : do_stat(h, buf);
}
RL_EXPORT(MSVCR, "_stat64i32", crt_stat64i32);

static int CDECL crt_wstat64i32(const WCHAR *p, struct crt_stat64i32 *buf)
{
    char h[HOST_PATH];
    if (!buf) {
        crt_errno = CRT_EINVAL;
        return -1;
    }
    return host_w(p, h) ? -1 : do_stat(h, buf);
}
RL_EXPORT(MSVCR, "_wstat64i32", crt_wstat64i32);
