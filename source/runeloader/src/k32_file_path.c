/* kernel32 paths and file-system operations: current directory, full path
 * names, system/temp directories, delete/move/copy, directories, drives.
 *
 * The A functions convert from code page 1252 and call the W ones, which do
 * the work on UTF-16 names translated by rl_path_to_host_w. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "k32_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define FULL_MAX (2 * K32F_WPATH_MAX)   /* working buffer of the path code */
#define ERROR_BUFFER_OVERFLOW 111

#define DRIVE_NO_ROOT_DIR 1
#define DRIVE_FIXED       3

static int is_sep(WCHAR c)
{
    return c == '\\' || c == '/';
}

static int is_letter(WCHAR c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static size_t cwd_win(WCHAR *out, size_t count)
{
    char host[K32F_HOST_MAX];
    if (!getcwd(host, sizeof host))
        strcpy(host, "/");
    rl_path_to_win_w(host, out, count);
    return rl_wcslen(out);
}

/* ---- Full path names ---- */

size_t k32f_full_path(LPCWSTR in, WCHAR *out, size_t count, size_t *file_part)
{
    WCHAR tmp[FULL_MAX], cwd[K32F_WPATH_MAX], norm[FULL_MAX];
    size_t ilen = rl_wcslen(in), tlen = 0, prefix, min_depth = 0;
    size_t starts[128];
    int depth = 0;

    if (file_part)
        *file_part = (size_t)-1;
    if (!ilen) {
        rl_set_last_error(ERROR_PATH_NOT_FOUND);
        return 0;
    }
    if (ilen >= K32F_WPATH_MAX || count < FULL_MAX) {
        rl_set_last_error(ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }

    /* \\?\ and \\.\ names are already complete. */
    if (ilen >= 4 && is_sep(in[0]) && is_sep(in[1]) && (in[2] == '?' || in[2] == '.') && is_sep(in[3])) {
        memcpy(out, in, (ilen + 1) * sizeof(WCHAR));
        return ilen;
    }

    int unc = ilen >= 2 && is_sep(in[0]) && is_sep(in[1]);
    if (unc) {
        memcpy(tmp, in, ilen * sizeof(WCHAR));
        tlen = ilen;
        prefix = 2;
        min_depth = 2;   /* \\server\share cannot be climbed out of */
    } else {
        size_t clen = cwd_win(cwd, K32F_WPATH_MAX);
        const WCHAR *rest;
        if (ilen >= 2 && is_letter(in[0]) && in[1] == ':') {
            if (ilen >= 3 && is_sep(in[2])) {
                tmp[tlen++] = in[0];
                tmp[tlen++] = ':';
                rest = in + 2;
            } else if (clen >= 2 && cwd[1] == ':' && rl_towlower(cwd[0]) == rl_towlower(in[0])) {
                /* "C:foo": relative to the current directory of that drive. */
                memcpy(tmp, cwd, clen * sizeof(WCHAR));
                tlen = clen;
                tmp[tlen++] = '\\';
                rest = in + 2;
            } else {
                tmp[tlen++] = in[0];
                tmp[tlen++] = ':';
                tmp[tlen++] = '\\';
                rest = in + 2;
            }
        } else if (is_sep(in[0])) {
            /* Rooted on the current drive. */
            tmp[tlen++] = clen >= 2 ? cwd[0] : 'C';
            tmp[tlen++] = ':';
            rest = in;
        } else {
            memcpy(tmp, cwd, clen * sizeof(WCHAR));
            tlen = clen;
            tmp[tlen++] = '\\';
            rest = in;
        }
        size_t rlen = rl_wcslen(rest);
        if (tlen + rlen >= FULL_MAX) {
            rl_set_last_error(ERROR_FILENAME_EXCED_RANGE);
            return 0;
        }
        memcpy(tmp + tlen, rest, rlen * sizeof(WCHAR));
        tlen += rlen;
        prefix = 2;   /* after "X:" */
    }

    /* tmp is "X:..." or "\\...": normalise the components after the prefix. */
    size_t nl = 0;
    if (unc) {
        norm[nl++] = '\\';
        norm[nl++] = '\\';
    } else {
        norm[nl++] = tmp[0];
        norm[nl++] = ':';
        norm[nl++] = '\\';
    }
    size_t root = nl;
    for (size_t pos = prefix; pos < tlen;) {
        while (pos < tlen && is_sep(tmp[pos]))
            pos++;
        size_t s = pos;
        while (pos < tlen && !is_sep(tmp[pos]))
            pos++;
        size_t clen = pos - s;
        if (!clen || (clen == 1 && tmp[s] == '.'))
            continue;
        if (clen == 2 && tmp[s] == '.' && tmp[s + 1] == '.') {
            if ((size_t)depth > min_depth) {
                depth--;
                nl = starts[depth];
            }
            continue;
        }
        if (depth >= 128 || nl + clen + 2 >= FULL_MAX) {
            rl_set_last_error(ERROR_FILENAME_EXCED_RANGE);
            return 0;
        }
        starts[depth++] = nl;
        if (nl > root)
            norm[nl++] = '\\';
        memcpy(norm + nl, tmp + s, clen * sizeof(WCHAR));
        nl += clen;
    }
    if (tlen && is_sep(tmp[tlen - 1]) && norm[nl - 1] != '\\')
        norm[nl++] = '\\';   /* a trailing separator survives */
    norm[nl] = 0;

    memcpy(out, norm, (nl + 1) * sizeof(WCHAR));
    if (file_part && norm[nl - 1] != '\\' && (size_t)depth > min_depth) {
        size_t at = starts[depth - 1];
        *file_part = at > root ? at + 1 : at;
    }
    return nl;
}

static DWORD WINAPI k32_GetFullPathNameW(LPCWSTR name, DWORD n, LPWSTR buf, LPWSTR *file_part)
{
    WCHAR full[FULL_MAX];
    size_t fp;
    if (!name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    size_t len = k32f_full_path(name, full, FULL_MAX, &fp);
    if (!len)
        return 0;
    DWORD r = k32f_ret_w(full, len, buf, n);
    if (r == len && file_part)   /* only a copied result has a file part */
        *file_part = fp == (size_t)-1 ? NULL : buf + fp;
    return r;
}
RL_EXPORT("kernel32.dll", "GetFullPathNameW", k32_GetFullPathNameW);

static DWORD WINAPI k32_GetFullPathNameA(LPCSTR name, DWORD n, LPSTR buf, LPSTR *file_part)
{
    WCHAR w[K32F_WPATH_MAX], full[FULL_MAX];
    size_t fp;
    if (!name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (k32f_a2w(name, w))
        return 0;
    size_t len = k32f_full_path(w, full, FULL_MAX, &fp);
    if (!len)
        return 0;
    DWORD r = k32f_ret_a(full, len, buf, n);
    if (r == len && file_part)   /* cp1252 is one byte per WCHAR */
        *file_part = fp == (size_t)-1 ? NULL : buf + fp;
    return r;
}
RL_EXPORT("kernel32.dll", "GetFullPathNameA", k32_GetFullPathNameA);

/* ---- Current, system and temp directories ---- */

static DWORD WINAPI k32_GetCurrentDirectoryW(DWORD n, LPWSTR buf)
{
    WCHAR cwd[K32F_WPATH_MAX];
    return k32f_ret_w(cwd, cwd_win(cwd, K32F_WPATH_MAX), buf, n);
}
RL_EXPORT("kernel32.dll", "GetCurrentDirectoryW", k32_GetCurrentDirectoryW);

static DWORD WINAPI k32_GetCurrentDirectoryA(DWORD n, LPSTR buf)
{
    WCHAR cwd[K32F_WPATH_MAX];
    return k32f_ret_a(cwd, cwd_win(cwd, K32F_WPATH_MAX), buf, n);
}
RL_EXPORT("kernel32.dll", "GetCurrentDirectoryA", k32_GetCurrentDirectoryA);

static BOOL WINAPI k32_SetCurrentDirectoryW(LPCWSTR name)
{
    char host[K32F_HOST_MAX];
    struct stat st;
    if (k32f_host_path(name, host, sizeof host))
        return FALSE;
    if (stat(host, &st) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    if (!S_ISDIR(st.st_mode)) {
        rl_set_last_error(ERROR_DIRECTORY);
        return FALSE;
    }
    if (chdir(host) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetCurrentDirectoryW", k32_SetCurrentDirectoryW);

static BOOL WINAPI k32_SetCurrentDirectoryA(LPCSTR name)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return FALSE;
    return k32_SetCurrentDirectoryW(name ? w : NULL);
}
RL_EXPORT("kernel32.dll", "SetCurrentDirectoryA", k32_SetCurrentDirectoryA);

static const WCHAR system_dir[] = u"C:\\Windows\\System32";
static const WCHAR windows_dir[] = u"C:\\Windows";

static DWORD WINAPI k32_GetSystemDirectoryW(LPWSTR buf, UINT n)
{
    return k32f_ret_w(system_dir, sizeof system_dir / sizeof(WCHAR) - 1, buf, n);
}
RL_EXPORT("kernel32.dll", "GetSystemDirectoryW", k32_GetSystemDirectoryW);

static DWORD WINAPI k32_GetSystemDirectoryA(LPSTR buf, UINT n)
{
    return k32f_ret_a(system_dir, sizeof system_dir / sizeof(WCHAR) - 1, buf, n);
}
RL_EXPORT("kernel32.dll", "GetSystemDirectoryA", k32_GetSystemDirectoryA);

static DWORD WINAPI k32_GetWindowsDirectoryW(LPWSTR buf, UINT n)
{
    return k32f_ret_w(windows_dir, sizeof windows_dir / sizeof(WCHAR) - 1, buf, n);
}
RL_EXPORT("kernel32.dll", "GetWindowsDirectoryW", k32_GetWindowsDirectoryW);

static DWORD WINAPI k32_GetWindowsDirectoryA(LPSTR buf, UINT n)
{
    return k32f_ret_a(windows_dir, sizeof windows_dir / sizeof(WCHAR) - 1, buf, n);
}
RL_EXPORT("kernel32.dll", "GetWindowsDirectoryA", k32_GetWindowsDirectoryA);

/* The host's temp directory in Windows form, with the trailing backslash. */
static size_t temp_dir_win(WCHAR *out, size_t count)
{
    const char *t = getenv("TMPDIR");
    if (!t || t[0] != '/')
        t = "/tmp";
    rl_path_to_win_w(t, out, count - 1);
    size_t len = rl_wcslen(out);
    if (len && out[len - 1] != '\\') {
        out[len++] = '\\';
        out[len] = 0;
    }
    return len;
}

static DWORD WINAPI k32_GetTempPathW(DWORD n, LPWSTR buf)
{
    WCHAR tmp[K32F_WPATH_MAX];
    return k32f_ret_w(tmp, temp_dir_win(tmp, K32F_WPATH_MAX), buf, n);
}
RL_EXPORT("kernel32.dll", "GetTempPathW", k32_GetTempPathW);

static DWORD WINAPI k32_GetTempPathA(DWORD n, LPSTR buf)
{
    WCHAR tmp[K32F_WPATH_MAX];
    return k32f_ret_a(tmp, temp_dir_win(tmp, K32F_WPATH_MAX), buf, n);
}
RL_EXPORT("kernel32.dll", "GetTempPathA", k32_GetTempPathA);

/* "<path>\<up to 3 prefix chars><hex>.tmp". A unique number of 0 picks a free
 * one and creates the (empty) file; otherwise the name is only formatted. */
static UINT WINAPI k32_GetTempFileNameW(LPCWSTR path, LPCWSTR prefix, UINT unique, LPWSTR out)
{
    static unsigned counter;
    if (!path || !prefix || !out) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    size_t plen = rl_wcslen(path);
    if (plen + 3 + 4 + 4 + 2 > MAX_PATH) {   /* MAX_PATH is the size of out */
        rl_set_last_error(ERROR_BUFFER_OVERFLOW);
        return 0;
    }
    WCHAR name[MAX_PATH];
    memcpy(name, path, plen * sizeof(WCHAR));
    if (plen && !is_sep(name[plen - 1]))
        name[plen++] = '\\';
    for (int i = 0; i < 3 && prefix[i]; i++)
        name[plen++] = prefix[i];
    size_t stem = plen;

    UINT n = unique;
    for (unsigned tries = 0; tries < 0x10000; tries++) {
        if (!unique) {
            if (!counter)
                counter = ((unsigned)getpid() * 2654435761u) ^ (unsigned)time(NULL);
            n = (counter++ & 0xffff);
            if (!n)
                continue;
        }
        plen = stem;
        static const char hex[] = "0123456789abcdef";
        for (int sh = 12; sh >= 0; sh -= 4)
            name[plen++] = (WCHAR)hex[(n >> sh) & 15];
        for (const char *e = ".tmp"; *e; e++)
            name[plen++] = (WCHAR)*e;
        name[plen] = 0;
        if (unique)
            break;
        char host[K32F_HOST_MAX];
        if (k32f_host_path(name, host, sizeof host))
            return 0;
        int fd = open(host, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd >= 0) {
            close(fd);
            break;
        }
        if (errno != EEXIST) {
            rl_set_last_error(k32f_errno_to_win(host, errno));
            return 0;
        }
        n = 0;
    }
    if (!unique && !n) {
        rl_set_last_error(ERROR_ALREADY_EXISTS);
        return 0;
    }
    memcpy(out, name, (plen + 1) * sizeof(WCHAR));
    return n;
}
RL_EXPORT("kernel32.dll", "GetTempFileNameW", k32_GetTempFileNameW);

static UINT WINAPI k32_GetTempFileNameA(LPCSTR path, LPCSTR prefix, UINT unique, LPSTR out)
{
    WCHAR wpath[K32F_WPATH_MAX], wprefix[16], wout[MAX_PATH];
    if (!path || !prefix || !out) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (k32f_a2w(path, wpath))
        return 0;
    rl_a2w(prefix, 3 < (int)strlen(prefix) ? 3 : -1, wprefix, 16);
    UINT r = k32_GetTempFileNameW(wpath, wprefix, unique, wout);
    if (r)
        rl_w2a(wout, -1, out, MAX_PATH);
    return r;
}
RL_EXPORT("kernel32.dll", "GetTempFileNameA", k32_GetTempFileNameA);

/* ---- Delete, move, copy ---- */

static BOOL WINAPI k32_DeleteFileW(LPCWSTR name)
{
    char host[K32F_HOST_MAX];
    struct stat st;
    if (k32f_host_path(name, host, sizeof host))
        return FALSE;
    if (lstat(host, &st) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    /* Windows refuses read-only files and directories. */
    if (S_ISDIR(st.st_mode) || (S_ISREG(st.st_mode) && !(st.st_mode & 0222))) {
        rl_set_last_error(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (unlink(host) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "DeleteFileW", k32_DeleteFileW);

static BOOL WINAPI k32_DeleteFileA(LPCSTR name)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return FALSE;
    return k32_DeleteFileW(name ? w : NULL);
}
RL_EXPORT("kernel32.dll", "DeleteFileA", k32_DeleteFileA);

/* Copies the data and the mode and mtime of src to dst. 0 or an errno. */
static int copy_data(int in, int out, const struct stat *st)
{
    enum { BUF = 64 * 1024 };
    char *buf = malloc(BUF);
    if (!buf)
        return ENOMEM;
    int err = 0;
    for (;;) {
        ssize_t r = read(in, buf, BUF);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            err = errno;
            break;
        }
        if (r == 0)
            break;
        for (ssize_t done = 0; done < r;) {
            ssize_t w = write(out, buf + done, (size_t)(r - done));
            if (w < 0 && errno == EINTR)
                continue;
            if (w < 0) {
                err = errno;
                goto finish;
            }
            done += w;
        }
    }
finish:
    free(buf);
    if (!err) {
        struct timespec ts[2] = { st->st_atim, st->st_mtim };
        futimens(out, ts);
        fchmod(out, st->st_mode & 07777);
    }
    return err;
}

static BOOL WINAPI k32_CopyFileW(LPCWSTR from, LPCWSTR to, BOOL fail_if_exists)
{
    char src[K32F_HOST_MAX], dst[K32F_HOST_MAX];
    struct stat sst, dst_st;
    if (k32f_host_path(from, src, sizeof src) || k32f_host_path(to, dst, sizeof dst))
        return FALSE;
    if (stat(src, &sst) != 0) {
        rl_set_last_error(k32f_errno_to_win(src, errno));
        return FALSE;
    }
    if (S_ISDIR(sst.st_mode)) {
        rl_set_last_error(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (stat(dst, &dst_st) == 0) {
        if (fail_if_exists) {
            rl_set_last_error(ERROR_FILE_EXISTS);
            return FALSE;
        }
        if (sst.st_dev == dst_st.st_dev && sst.st_ino == dst_st.st_ino) {
            rl_set_last_error(ERROR_SHARING_VIOLATION);   /* would truncate the source */
            return FALSE;
        }
        if (S_ISDIR(dst_st.st_mode) || !(dst_st.st_mode & 0222)) {
            rl_set_last_error(ERROR_ACCESS_DENIED);
            return FALSE;
        }
    }
    int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0) {
        rl_set_last_error(k32f_errno_to_win(src, errno));
        return FALSE;
    }
    int out = open(dst, O_WRONLY | O_CREAT | O_CLOEXEC | (fail_if_exists ? O_EXCL : O_TRUNC), 0666);
    if (out < 0) {
        int err = errno;
        close(in);
        rl_set_last_error(err == EEXIST ? ERROR_FILE_EXISTS : k32f_errno_to_win(dst, err));
        return FALSE;
    }
    int err = copy_data(in, out, &sst);
    close(in);
    if (close(out) != 0 && !err)
        err = errno;
    if (err) {
        rl_set_last_error(k32f_errno_to_win(dst, err));
        return FALSE;
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "CopyFileW", k32_CopyFileW);

static BOOL WINAPI k32_CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists)
{
    WCHAR wf[K32F_WPATH_MAX], wt[K32F_WPATH_MAX];
    if (k32f_a2w(from, wf) || k32f_a2w(to, wt))
        return FALSE;
    return k32_CopyFileW(from ? wf : NULL, to ? wt : NULL, fail_if_exists);
}
RL_EXPORT("kernel32.dll", "CopyFileA", k32_CopyFileA);

/* MoveFile without flags: it never replaces the target. */
static BOOL WINAPI k32_MoveFileW(LPCWSTR from, LPCWSTR to)
{
    char src[K32F_HOST_MAX], dst[K32F_HOST_MAX];
    struct stat sst, dst_st;
    if (k32f_host_path(from, src, sizeof src) || k32f_host_path(to, dst, sizeof dst))
        return FALSE;
    if (lstat(src, &sst) != 0) {
        rl_set_last_error(k32f_errno_to_win(src, errno));
        return FALSE;
    }
    if (lstat(dst, &dst_st) == 0) {
        rl_set_last_error(ERROR_ALREADY_EXISTS);
        return FALSE;
    }
    if (rename(src, dst) == 0)
        return TRUE;
    if (errno == EXDEV && S_ISREG(sst.st_mode)) {
        /* Another file system: copy, then remove the original. */
        if (k32_CopyFileW(from, to, TRUE) && unlink(src) == 0)
            return TRUE;
        if (rl_get_last_error() == ERROR_FILE_EXISTS)
            rl_set_last_error(ERROR_ALREADY_EXISTS);
        return FALSE;
    }
    rl_set_last_error(k32f_errno_to_win(dst, errno));
    return FALSE;
}
RL_EXPORT("kernel32.dll", "MoveFileW", k32_MoveFileW);

static BOOL WINAPI k32_MoveFileA(LPCSTR from, LPCSTR to)
{
    WCHAR wf[K32F_WPATH_MAX], wt[K32F_WPATH_MAX];
    if (k32f_a2w(from, wf) || k32f_a2w(to, wt))
        return FALSE;
    return k32_MoveFileW(from ? wf : NULL, to ? wt : NULL);
}
RL_EXPORT("kernel32.dll", "MoveFileA", k32_MoveFileA);

/* ---- Directories ---- */

static BOOL WINAPI k32_CreateDirectoryW(LPCWSTR name, LPSECURITY_ATTRIBUTES sa)
{
    char host[K32F_HOST_MAX];
    if (k32f_host_path(name, host, sizeof host))
        return FALSE;
    if (mkdir(host, 0777) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "CreateDirectoryW", k32_CreateDirectoryW);

static BOOL WINAPI k32_CreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES sa)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return FALSE;
    return k32_CreateDirectoryW(name ? w : NULL, sa);
}
RL_EXPORT("kernel32.dll", "CreateDirectoryA", k32_CreateDirectoryA);

static BOOL WINAPI k32_RemoveDirectoryW(LPCWSTR name)
{
    char host[K32F_HOST_MAX];
    if (k32f_host_path(name, host, sizeof host))
        return FALSE;
    if (rmdir(host) != 0) {
        int err = errno;
        rl_set_last_error(err == ENOTDIR ? ERROR_DIRECTORY
                          : err == EEXIST ? ERROR_DIR_NOT_EMPTY : k32f_errno_to_win(host, err));
        return FALSE;
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "RemoveDirectoryW", k32_RemoveDirectoryW);

static BOOL WINAPI k32_RemoveDirectoryA(LPCSTR name)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return FALSE;
    return k32_RemoveDirectoryW(name ? w : NULL);
}
RL_EXPORT("kernel32.dll", "RemoveDirectoryA", k32_RemoveDirectoryA);

/* ---- Drives: C: is the game's drive, Z: the host root ---- */

static int drive_letter_ok(WCHAR c)
{
    c = rl_towlower(c);
    return c == 'c' || c == 'z';
}

static UINT WINAPI k32_GetDriveTypeW(LPCWSTR root)
{
    if (!root)
        return DRIVE_FIXED;
    return is_letter(root[0]) && root[1] == ':' && drive_letter_ok(root[0]) ? DRIVE_FIXED
                                                                            : DRIVE_NO_ROOT_DIR;
}
RL_EXPORT("kernel32.dll", "GetDriveTypeW", k32_GetDriveTypeW);

static UINT WINAPI k32_GetDriveTypeA(LPCSTR root)
{
    WCHAR w[8];
    if (!root)
        return DRIVE_FIXED;
    rl_a2w(root, -1, w, 8);   /* only the first characters matter */
    return k32_GetDriveTypeW(w);
}
RL_EXPORT("kernel32.dll", "GetDriveTypeA", k32_GetDriveTypeA);

static DWORD WINAPI k32_GetLogicalDrives(void)
{
    return (1u << 2) | (1u << 25);   /* C: and Z: */
}
RL_EXPORT("kernel32.dll", "GetLogicalDrives", k32_GetLogicalDrives);

/* Reports 512-byte sectors in 4 KB clusters whatever the host file system
 * uses, so a game multiplying the values never overflows on a big card. */
static BOOL WINAPI k32_GetDiskFreeSpaceW(LPCWSTR root, LPDWORD spc, LPDWORD bps, LPDWORD nfree,
                                         LPDWORD ntotal)
{
    char host[K32F_HOST_MAX];
    struct statvfs vfs;
    if (!root) {
        snprintf(host, sizeof host, ".");
    } else if (is_letter(root[0]) && root[1] == ':' && drive_letter_ok(root[0])) {
        WCHAR drive[4] = { root[0], ':', '\\', 0 };
        if (k32f_host_path(drive, host, sizeof host))
            return FALSE;
    } else {
        rl_set_last_error(ERROR_PATH_NOT_FOUND);
        return FALSE;
    }
    if (statvfs(host, &vfs) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    const uint64_t cluster = 4096;
    uint64_t unit = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
    uint64_t total = (uint64_t)vfs.f_blocks * unit / cluster;
    uint64_t avail = (uint64_t)vfs.f_bavail * unit / cluster;
    if (spc)
        *spc = (DWORD)(cluster / 512);
    if (bps)
        *bps = 512;
    if (nfree)
        *nfree = avail > 0xffffffffu ? 0xffffffffu : (DWORD)avail;
    if (ntotal)
        *ntotal = total > 0xffffffffu ? 0xffffffffu : (DWORD)total;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetDiskFreeSpaceW", k32_GetDiskFreeSpaceW);

static BOOL WINAPI k32_GetDiskFreeSpaceA(LPCSTR root, LPDWORD spc, LPDWORD bps, LPDWORD nfree,
                                         LPDWORD ntotal)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(root, w))
        return FALSE;
    return k32_GetDiskFreeSpaceW(root ? w : NULL, spc, bps, nfree, ntotal);
}
RL_EXPORT("kernel32.dll", "GetDiskFreeSpaceA", k32_GetDiskFreeSpaceA);

/* ---- Long/short names and SearchPath ---- */

/* Host names are already "long" and there are no 8.3 aliases, so both
 * conversions return the name, provided the file exists as they require. */
static DWORD identity_path_w(LPCWSTR in, LPWSTR out, DWORD n)
{
    char host[K32F_HOST_MAX];
    struct stat st;
    if (!in) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (k32f_host_path(in, host, sizeof host))
        return 0;
    if (lstat(host, &st) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return 0;
    }
    return k32f_ret_w(in, rl_wcslen(in), out, n);
}

static DWORD WINAPI k32_GetLongPathNameW(LPCWSTR in, LPWSTR out, DWORD n)
{
    return identity_path_w(in, out, n);
}
RL_EXPORT("kernel32.dll", "GetLongPathNameW", k32_GetLongPathNameW);

static DWORD WINAPI k32_GetShortPathNameW(LPCWSTR in, LPWSTR out, DWORD n)
{
    return identity_path_w(in, out, n);
}
RL_EXPORT("kernel32.dll", "GetShortPathNameW", k32_GetShortPathNameW);

static int regular_file_exists(const WCHAR *win)
{
    char host[K32F_HOST_MAX];
    struct stat st;
    if (rl_path_to_host_w(win, host, sizeof host))
        return 0;
    return stat(host, &st) == 0 && !S_ISDIR(st.st_mode);
}

/* Without a path: the executable's directory, then the current directory.
 * The system directories do not exist on the host, so they are skipped. */
static DWORD WINAPI k32_SearchPathW(LPCWSTR path, LPCWSTR name, LPCWSTR ext, DWORD n, LPWSTR buf,
                                    LPWSTR *file_part)
{
    WCHAR file[K32F_WPATH_MAX], dirs[2][K32F_WPATH_MAX], cand[FULL_MAX], full[FULL_MAX];
    int ndirs = 0;
    if (!name || !name[0] || rl_wcslen(name) + (ext ? rl_wcslen(ext) : 0) >= K32F_WPATH_MAX - 1) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    rl_wcscpy(file, name);
    size_t flen = rl_wcslen(file), base = flen;
    while (base > 0 && !is_sep(file[base - 1]) && file[base - 1] != ':')
        base--;
    int has_ext = 0;
    for (size_t i = base; i < flen; i++)
        has_ext |= file[i] == '.';
    if (ext && !has_ext)
        rl_wcscpy(file + flen, ext);

    int absolute = is_sep(file[0]) || (is_letter(file[0]) && file[1] == ':');
    if (path) {
        rl_wcsncpy_z(dirs[ndirs++], path, K32F_WPATH_MAX);
    } else if (!absolute) {
        if (rl_exe_module && rl_exe_module->wpath[0]) {
            rl_wcsncpy_z(dirs[0], rl_exe_module->wpath, K32F_WPATH_MAX);
            size_t l = rl_wcslen(dirs[0]);
            while (l > 0 && !is_sep(dirs[0][l - 1]))
                l--;
            dirs[0][l] = 0;
            ndirs++;
        }
        cwd_win(dirs[ndirs++], K32F_WPATH_MAX);
    }
    for (int i = 0; i < (absolute ? 1 : ndirs); i++) {
        if (absolute) {
            rl_wcscpy(cand, file);
        } else {
            size_t dl = rl_wcslen(dirs[i]);
            if (dl + 1 + rl_wcslen(file) >= FULL_MAX)
                continue;
            rl_wcscpy(cand, dirs[i]);
            if (dl && !is_sep(cand[dl - 1]))
                cand[dl++] = '\\';
            rl_wcscpy(cand + dl, file);
        }
        size_t fp;
        size_t len = k32f_full_path(cand, full, FULL_MAX, &fp);
        if (!len || !regular_file_exists(full))
            continue;
        DWORD r = k32f_ret_w(full, len, buf, n);
        if (r == len && file_part)
            *file_part = fp == (size_t)-1 ? NULL : buf + fp;
        return r;
    }
    rl_set_last_error(ERROR_FILE_NOT_FOUND);
    return 0;
}
RL_EXPORT("kernel32.dll", "SearchPathW", k32_SearchPathW);
