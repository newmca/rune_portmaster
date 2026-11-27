/* kernel32 file handles and I/O: CreateFile, ReadFile/WriteFile, seeking,
 * sizes, times, attributes, standard handles and the console stubs.
 *
 * A file handle is a struct k32_file (RL_H_FILE) around a host fd. The
 * handle table's destroy callback closes the fd, so CloseHandle (rl_handle_close,
 * implemented by the kernel32 object package) is all that is needed. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "k32_file.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GENERIC_READ    0x80000000u
#define GENERIC_WRITE   0x40000000u
#define GENERIC_ALL     0x10000000u
#define FILE_READ_DATA   0x0001u
#define FILE_WRITE_DATA  0x0002u
#define FILE_APPEND_DATA 0x0004u

#define CREATE_NEW        1
#define CREATE_ALWAYS     2
#define OPEN_EXISTING     3
#define OPEN_ALWAYS       4
#define TRUNCATE_EXISTING 5

#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000u
#define FILE_FLAG_DELETE_ON_CLOSE  0x04000000u

#define FILE_BEGIN   0
#define FILE_CURRENT 1
#define FILE_END     2
#define INVALID_SET_FILE_POINTER 0xFFFFFFFFu
#define INVALID_FILE_SIZE        0xFFFFFFFFu

#define FILE_TYPE_UNKNOWN 0
#define FILE_TYPE_DISK    1
#define FILE_TYPE_CHAR    2
#define FILE_TYPE_PIPE    3

/* ---- Shared helpers ---- */

DWORD k32f_errno_to_win(const char *host_path, int err)
{
    if (err == ENOENT) {
        /* Windows tells a missing file from a missing directory. */
        char dir[K32F_HOST_MAX];
        struct stat st;
        snprintf(dir, sizeof dir, "%s", host_path);
        char *slash = strrchr(dir, '/');
        if (slash && slash != dir) {
            *slash = 0;
            if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode))
                return ERROR_PATH_NOT_FOUND;
        }
        return ERROR_FILE_NOT_FOUND;
    }
    switch (err) {
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EISDIR: return ERROR_ACCESS_DENIED;
    case ENOSPC: case EDQUOT: case EFBIG: return ERROR_DISK_FULL;
    case EIO: return ERROR_READ_FAULT;
    case EXDEV: return ERROR_NOT_SAME_DEVICE;
    case ELOOP: return ERROR_ACCESS_DENIED;
    default: return rl_errno_to_win32(err);
    }
}

int k32f_host_path(LPCWSTR name, char *out, size_t size)
{
    if (!name || !name[0]) {
        rl_set_last_error(ERROR_PATH_NOT_FOUND);
        return -1;
    }
    if (rl_wcslen(name) >= K32F_WPATH_MAX || rl_path_to_host_w(name, out, size)) {
        rl_set_last_error(ERROR_FILENAME_EXCED_RANGE);
        return -1;
    }
    return 0;
}

int k32f_a2w(LPCSTR a, WCHAR *out)
{
    if (!a) {
        out[0] = 0;
        return 0;
    }
    if (strlen(a) >= K32F_WPATH_MAX) {
        rl_set_last_error(ERROR_FILENAME_EXCED_RANGE);
        return -1;
    }
    rl_a2w(a, -1, out, K32F_WPATH_MAX);
    return 0;
}

DWORD k32f_attrs(const struct stat *st)
{
    DWORD a = S_ISDIR(st->st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    /* Read-only means nobody can write, so it does not depend on who we run as. */
    if (!(st->st_mode & 0222))
        a |= FILE_ATTRIBUTE_READONLY;
    return a;
}

static void ts_to_ft(const struct timespec *ts, FILETIME *ft)
{
    ULONGLONG v = rl_unix_to_filetime(ts->tv_sec, ts->tv_nsec);
    ft->dwLowDateTime = (DWORD)v;
    ft->dwHighDateTime = (DWORD)(v >> 32);
}

void k32f_stat_times(const struct stat *st, FILETIME *create, FILETIME *access, FILETIME *write)
{
    /* Linux has no creation time in stat(); the older of mtime and ctime is
     * the closest honest value. */
    const struct timespec *c = &st->st_ctim;
    if (st->st_mtim.tv_sec < c->tv_sec ||
        (st->st_mtim.tv_sec == c->tv_sec && st->st_mtim.tv_nsec < c->tv_nsec))
        c = &st->st_mtim;
    if (create)
        ts_to_ft(c, create);
    if (access)
        ts_to_ft(&st->st_atim, access);
    if (write)
        ts_to_ft(&st->st_mtim, write);
}

DWORD k32f_ret_w(const WCHAR *s, size_t len, WCHAR *buf, DWORD n)
{
    if (n > len) {
        memcpy(buf, s, (len + 1) * sizeof(WCHAR));
        return (DWORD)len;
    }
    return (DWORD)len + 1;
}

DWORD k32f_ret_a(const WCHAR *s, size_t len, char *buf, DWORD n)
{
    if (n > len) {
        rl_w2a(s, (int)len, buf, n);
        return (DWORD)len;
    }
    return (DWORD)len + 1;
}

/* ---- File objects ---- */

static void file_destroy(struct rl_object *o)
{
    struct k32_file *f = (struct k32_file *)o;
    if (!f->persistent && f->fd >= 0)
        close(f->fd);
    if (f->delete_on_close && f->path)
        unlink(f->path);
    free(f->path);
    free(f);
}

/* Takes ownership of fd on success; the object holds the single reference
 * that the handle table (or the caller) will own. */
static struct k32_file *file_new(int fd, const char *path)
{
    struct k32_file *f = calloc(1, sizeof *f);
    if (!f) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    f->obj.type = RL_H_FILE;
    f->obj.refcount = 1;
    f->obj.destroy = file_destroy;
    f->fd = fd;
    f->path = strdup(path);
    struct stat st;
    if (fstat(fd, &st) == 0) {
        f->is_dir = S_ISDIR(st.st_mode);
        f->is_reg = S_ISREG(st.st_mode);
    }
    return f;
}

struct k32_file *k32_file_get(HANDLE h)
{
    return (struct k32_file *)rl_handle_get(h, RL_H_FILE);
}

static DWORD file_error(const struct k32_file *f, int err)
{
    return k32f_errno_to_win(f->path ? f->path : "", err);
}

/* ---- CreateFile ---- */

static HANDLE WINAPI k32_CreateFileW(LPCWSTR name, DWORD access, DWORD share,
                                     LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags,
                                     HANDLE tmpl)
{
    char host[K32F_HOST_MAX];
    if (k32f_host_path(name, host, sizeof host))
        return INVALID_HANDLE_VALUE;
    TRACE("CreateFile %s access=%08x disp=%u flags=%08x", host, access, disp, flags);

    if (disp < CREATE_NEW || disp > TRUNCATE_EXISTING) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    int want_read = !!(access & (GENERIC_READ | GENERIC_ALL | FILE_READ_DATA));
    int want_write = !!(access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA));
    if (disp == TRUNCATE_EXISTING && !want_write) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    struct stat st;
    int existed = stat(host, &st) == 0;
    int stat_err = existed ? 0 : errno;
    int create = disp == CREATE_NEW || disp == CREATE_ALWAYS || disp == OPEN_ALWAYS;

    if (!existed && (!create || stat_err != ENOENT)) {
        rl_set_last_error(k32f_errno_to_win(host, stat_err));
        return INVALID_HANDLE_VALUE;
    }
    if (existed) {
        if (disp == CREATE_NEW) {
            rl_set_last_error(ERROR_FILE_EXISTS);
            return INVALID_HANDLE_VALUE;
        }
        if (S_ISDIR(st.st_mode) &&
            (!(flags & FILE_FLAG_BACKUP_SEMANTICS) || want_write ||
             disp == CREATE_ALWAYS || disp == TRUNCATE_EXISTING)) {
            rl_set_last_error(ERROR_ACCESS_DENIED);
            return INVALID_HANDLE_VALUE;
        }
        if ((want_write || disp == CREATE_ALWAYS) && !S_ISDIR(st.st_mode) && !(st.st_mode & 0222)) {
            rl_set_last_error(ERROR_ACCESS_DENIED);   /* FILE_ATTRIBUTE_READONLY */
            return INVALID_HANDLE_VALUE;
        }
    }

    int oflags = O_CLOEXEC;
    if (existed && S_ISDIR(st.st_mode)) {
        oflags |= O_RDONLY | O_DIRECTORY;
    } else {
        /* Truncating needs a writable fd even if the caller asked for less. */
        if (disp == CREATE_ALWAYS)
            want_write = 1;
        oflags |= want_write ? (want_read ? O_RDWR : O_WRONLY) : O_RDONLY;
        switch (disp) {
        case CREATE_NEW: oflags |= O_CREAT | O_EXCL; break;
        case CREATE_ALWAYS: oflags |= O_CREAT | O_TRUNC; break;
        case OPEN_ALWAYS: oflags |= O_CREAT; break;
        case TRUNCATE_EXISTING: oflags |= O_TRUNC; break;
        default: break;
        }
    }

    int fd = open(host, oflags, 0666);
    if (fd < 0) {
        int err = errno;
        rl_set_last_error(err == EEXIST && disp == CREATE_NEW ? ERROR_FILE_EXISTS
                                                              : k32f_errno_to_win(host, err));
        return INVALID_HANDLE_VALUE;
    }
    if (!existed && (flags & FILE_ATTRIBUTE_READONLY))
        fchmod(fd, 0444);

    struct k32_file *f = file_new(fd, host);
    if (!f) {
        close(fd);
        return INVALID_HANDLE_VALUE;
    }
    f->readable = !(oflags & O_WRONLY);
    f->writable = (oflags & (O_WRONLY | O_RDWR)) != 0;
    f->delete_on_close = !!(flags & FILE_FLAG_DELETE_ON_CLOSE);
    HANDLE h = rl_handle_new(&f->obj);
    if (!h) {
        rl_object_release(&f->obj);   /* closes the fd; the table set the error */
        return INVALID_HANDLE_VALUE;
    }
    if (disp == CREATE_ALWAYS || disp == OPEN_ALWAYS)
        rl_set_last_error(existed ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    return h;
}
RL_EXPORT("kernel32.dll", "CreateFileW", k32_CreateFileW);

static HANDLE WINAPI k32_CreateFileA(LPCSTR name, DWORD access, DWORD share,
                                     LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags,
                                     HANDLE tmpl)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return INVALID_HANDLE_VALUE;
    return k32_CreateFileW(name ? w : NULL, access, share, sa, disp, flags, tmpl);
}
RL_EXPORT("kernel32.dll", "CreateFileA", k32_CreateFileA);

/* ---- Reading, writing, seeking ---- */

/* Reads like ReadFile: regular files are read until n bytes or EOF, pipes
 * and terminals return what one read gives. Returns 0 or an errno. */
static int io_read(struct k32_file *f, void *buf, DWORD n, DWORD *done)
{
    DWORD total = 0;
    int err = 0;
    while (total < n) {
        ssize_t r = read(f->fd, (char *)buf + total, n - total);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            err = errno;
            break;
        }
        if (r == 0)
            break;
        total += (DWORD)r;
        if (!f->is_reg)
            break;
    }
    *done = total;
    return total ? 0 : err;   /* a short read before an error is a success */
}

static int io_write(struct k32_file *f, const void *buf, DWORD n, DWORD *done)
{
    DWORD total = 0;
    int err = 0;
    while (total < n) {
        ssize_t r = write(f->fd, (const char *)buf + total, n - total);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            err = errno;
            break;
        }
        total += (DWORD)r;
    }
    *done = total;
    return err;
}

static BOOL WINAPI k32_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD nread, LPVOID overlapped)
{
    if (nread)
        *nread = 0;
    if (overlapped) {
        FIXME("ReadFile: overlapped I/O is not supported");
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    DWORD done = 0;
    int err = io_read(f, buf, n, &done);
    if (err) {
        rl_set_last_error(err == EBADF ? ERROR_ACCESS_DENIED
                          : err == EISDIR ? ERROR_INVALID_FUNCTION : file_error(f, err));
        rl_object_release(&f->obj);
        return FALSE;
    }
    rl_object_release(&f->obj);
    if (nread)
        *nread = done;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "ReadFile", k32_ReadFile);

static BOOL WINAPI k32_WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD nwritten, LPVOID overlapped)
{
    if (nwritten)
        *nwritten = 0;
    if (overlapped) {
        FIXME("WriteFile: overlapped I/O is not supported");
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    DWORD done = 0;
    int err = io_write(f, buf, n, &done);
    if (nwritten)
        *nwritten = done;
    if (err)
        rl_set_last_error(err == EBADF ? ERROR_ACCESS_DENIED
                          : err == EISDIR ? ERROR_INVALID_FUNCTION : file_error(f, err));
    rl_object_release(&f->obj);
    return err == 0;
}
RL_EXPORT("kernel32.dll", "WriteFile", k32_WriteFile);

/* Moves the file pointer; returns the new position or -1 with the last error set. */
static int64_t do_seek(struct k32_file *f, int64_t dist, DWORD method)
{
    int whence;
    switch (method) {
    case FILE_BEGIN: whence = SEEK_SET; break;
    case FILE_CURRENT: whence = SEEK_CUR; break;
    case FILE_END: whence = SEEK_END; break;
    default:
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return -1;
    }
    off_t pos = lseek(f->fd, (off_t)dist, whence);
    if (pos < 0) {
        rl_set_last_error(errno == EINVAL ? ERROR_NEGATIVE_SEEK
                          : errno == ESPIPE ? ERROR_INVALID_FUNCTION : file_error(f, errno));
        return -1;
    }
    return pos;
}

static DWORD WINAPI k32_SetFilePointer(HANDLE h, LONG lo, PLONG hi, DWORD method)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return INVALID_SET_FILE_POINTER;
    /* Without a high part the distance is a signed 32-bit value. */
    int64_t dist = hi ? (int64_t)(((uint64_t)(uint32_t)*hi << 32) | (uint32_t)lo) : (int64_t)lo;
    int64_t pos = do_seek(f, dist, method);
    rl_object_release(&f->obj);
    if (pos < 0)
        return INVALID_SET_FILE_POINTER;
    if (hi)
        *hi = (LONG)(pos >> 32);
    rl_set_last_error(ERROR_SUCCESS);   /* 0xFFFFFFFF can be a valid low part */
    return (DWORD)pos;
}
RL_EXPORT("kernel32.dll", "SetFilePointer", k32_SetFilePointer);

/* LARGE_INTEGER is 8-aligned in win32.h but the stack passes it as two
 * DWORDs, so the distance is declared as such. */
static BOOL WINAPI k32_SetFilePointerEx(HANDLE h, DWORD lo, LONG hi, PLARGE_INTEGER newpos, DWORD method)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    int64_t pos = do_seek(f, (int64_t)(((uint64_t)(uint32_t)hi << 32) | lo), method);
    rl_object_release(&f->obj);
    if (pos < 0)
        return FALSE;
    if (newpos)
        newpos->QuadPart = pos;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetFilePointerEx", k32_SetFilePointerEx);

static BOOL WINAPI k32_SetEndOfFile(HANDLE h)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    off_t pos = lseek(f->fd, 0, SEEK_CUR);
    int ok = pos >= 0 && ftruncate(f->fd, pos) == 0;
    if (!ok)
        rl_set_last_error(errno == EINVAL || errno == EBADF ? ERROR_ACCESS_DENIED : file_error(f, errno));
    rl_object_release(&f->obj);
    return ok;
}
RL_EXPORT("kernel32.dll", "SetEndOfFile", k32_SetEndOfFile);

/* The game's saves go through fclose, and fsync on the handheld's SD card
 * stalls for tens of milliseconds, so this only validates the handle. */
static BOOL WINAPI k32_FlushFileBuffers(HANDLE h)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    int ok = f->writable || !f->is_reg;
    if (!ok)
        rl_set_last_error(ERROR_ACCESS_DENIED);
    rl_object_release(&f->obj);
    return ok;
}
RL_EXPORT("kernel32.dll", "FlushFileBuffers", k32_FlushFileBuffers);

/* ---- Size, type, times, information ---- */

static DWORD WINAPI k32_GetFileSize(HANDLE h, LPDWORD high)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return INVALID_FILE_SIZE;
    struct stat st;
    int ok = fstat(f->fd, &st) == 0;
    if (!ok)
        rl_set_last_error(file_error(f, errno));
    rl_object_release(&f->obj);
    if (!ok)
        return INVALID_FILE_SIZE;
    if (high)
        *high = (DWORD)((uint64_t)st.st_size >> 32);
    rl_set_last_error(ERROR_SUCCESS);   /* 0xFFFFFFFF can be a valid low part */
    return (DWORD)st.st_size;
}
RL_EXPORT("kernel32.dll", "GetFileSize", k32_GetFileSize);

static BOOL WINAPI k32_GetFileSizeEx(HANDLE h, PLARGE_INTEGER size)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    struct stat st;
    int ok = fstat(f->fd, &st) == 0;
    if (!ok)
        rl_set_last_error(file_error(f, errno));
    else if (size)
        size->QuadPart = st.st_size;
    rl_object_release(&f->obj);
    return ok;
}
RL_EXPORT("kernel32.dll", "GetFileSizeEx", k32_GetFileSizeEx);

static DWORD WINAPI k32_GetFileType(HANDLE h)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FILE_TYPE_UNKNOWN;
    struct stat st;
    DWORD type = FILE_TYPE_UNKNOWN;
    if (fstat(f->fd, &st) == 0) {
        if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) || S_ISBLK(st.st_mode))
            type = FILE_TYPE_DISK;
        else if (S_ISCHR(st.st_mode))
            type = FILE_TYPE_CHAR;
        else
            type = FILE_TYPE_PIPE;
    }
    rl_object_release(&f->obj);
    /* The CRT tells "unknown type" from "error" by the last error. */
    rl_set_last_error(ERROR_SUCCESS);
    return type;
}
RL_EXPORT("kernel32.dll", "GetFileType", k32_GetFileType);

static BOOL WINAPI k32_GetFileTime(HANDLE h, LPFILETIME create, LPFILETIME access, LPFILETIME write)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    struct stat st;
    int ok = fstat(f->fd, &st) == 0;
    if (ok)
        k32f_stat_times(&st, create, access, write);
    else
        rl_set_last_error(file_error(f, errno));
    rl_object_release(&f->obj);
    return ok;
}
RL_EXPORT("kernel32.dll", "GetFileTime", k32_GetFileTime);

static struct timespec ft_to_ts(const FILETIME *ft)
{
    struct timespec ts;
    if (!ft || (!ft->dwLowDateTime && !ft->dwHighDateTime)) {   /* 0 leaves it unchanged */
        ts.tv_sec = 0;
        ts.tv_nsec = UTIME_OMIT;
        return ts;
    }
    int64_t sec;
    long nsec;
    rl_filetime_to_unix(((ULONGLONG)ft->dwHighDateTime << 32) | ft->dwLowDateTime, &sec, &nsec);
    ts.tv_sec = (time_t)sec;
    ts.tv_nsec = nsec;
    return ts;
}

/* The creation time cannot be stored on Linux and is ignored. */
static BOOL WINAPI k32_SetFileTime(HANDLE h, const FILETIME *create, const FILETIME *access,
                                   const FILETIME *write)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    struct timespec ts[2] = { ft_to_ts(access), ft_to_ts(write) };
    int ok = futimens(f->fd, ts) == 0;
    if (!ok)
        rl_set_last_error(file_error(f, errno));
    rl_object_release(&f->obj);
    return ok;
}
RL_EXPORT("kernel32.dll", "SetFileTime", k32_SetFileTime);

static BOOL WINAPI k32_GetFileInformationByHandle(HANDLE h, LPBY_HANDLE_FILE_INFORMATION info)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    struct stat st;
    int ok = fstat(f->fd, &st) == 0;
    if (!ok) {
        rl_set_last_error(file_error(f, errno));
    } else {
        info->dwFileAttributes = k32f_attrs(&st);
        k32f_stat_times(&st, &info->ftCreationTime, &info->ftLastAccessTime, &info->ftLastWriteTime);
        info->dwVolumeSerialNumber = (DWORD)st.st_dev;
        info->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
        info->nFileSizeLow = (DWORD)st.st_size;
        info->nNumberOfLinks = (DWORD)st.st_nlink;
        info->nFileIndexHigh = (DWORD)((uint64_t)st.st_ino >> 32);
        info->nFileIndexLow = (DWORD)st.st_ino;
    }
    rl_object_release(&f->obj);
    return ok;
}
RL_EXPORT("kernel32.dll", "GetFileInformationByHandle", k32_GetFileInformationByHandle);

/* ---- Attributes by name ---- */

static DWORD WINAPI k32_GetFileAttributesW(LPCWSTR name)
{
    char host[K32F_HOST_MAX];
    struct stat st;
    if (k32f_host_path(name, host, sizeof host))
        return INVALID_FILE_ATTRIBUTES;
    if (stat(host, &st) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return INVALID_FILE_ATTRIBUTES;
    }
    return k32f_attrs(&st);
}
RL_EXPORT("kernel32.dll", "GetFileAttributesW", k32_GetFileAttributesW);

static DWORD WINAPI k32_GetFileAttributesA(LPCSTR name)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return INVALID_FILE_ATTRIBUTES;
    return k32_GetFileAttributesW(name ? w : NULL);
}
RL_EXPORT("kernel32.dll", "GetFileAttributesA", k32_GetFileAttributesA);

static BOOL WINAPI k32_GetFileAttributesExW(LPCWSTR name, DWORD level, LPVOID out)
{
    char host[K32F_HOST_MAX];
    struct stat st;
    if (level != 0) {   /* GetFileExInfoStandard is the only level */
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (k32f_host_path(name, host, sizeof host))
        return FALSE;
    if (stat(host, &st) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    WIN32_FILE_ATTRIBUTE_DATA *d = out;
    d->dwFileAttributes = k32f_attrs(&st);
    k32f_stat_times(&st, &d->ftCreationTime, &d->ftLastAccessTime, &d->ftLastWriteTime);
    d->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
    d->nFileSizeLow = (DWORD)st.st_size;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "GetFileAttributesExW", k32_GetFileAttributesExW);

static BOOL WINAPI k32_GetFileAttributesExA(LPCSTR name, DWORD level, LPVOID out)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return FALSE;
    return k32_GetFileAttributesExW(name ? w : NULL, level, out);
}
RL_EXPORT("kernel32.dll", "GetFileAttributesExA", k32_GetFileAttributesExA);

/* Only FILE_ATTRIBUTE_READONLY has a host equivalent: it removes or restores
 * the write permission. Every other attribute is accepted and dropped. */
static BOOL WINAPI k32_SetFileAttributesW(LPCWSTR name, DWORD attrs)
{
    char host[K32F_HOST_MAX];
    struct stat st;
    if (k32f_host_path(name, host, sizeof host))
        return FALSE;
    if (stat(host, &st) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    mode_t mode = st.st_mode & 07777;
    mode = (attrs & FILE_ATTRIBUTE_READONLY) ? (mode & ~0222) : (mode | 0200);
    if (mode != (st.st_mode & 07777) && chmod(host, mode) != 0) {
        rl_set_last_error(k32f_errno_to_win(host, errno));
        return FALSE;
    }
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetFileAttributesW", k32_SetFileAttributesW);

static BOOL WINAPI k32_SetFileAttributesA(LPCSTR name, DWORD attrs)
{
    WCHAR w[K32F_WPATH_MAX];
    if (k32f_a2w(name, w))
        return FALSE;
    return k32_SetFileAttributesW(name ? w : NULL, attrs);
}
RL_EXPORT("kernel32.dll", "SetFileAttributesA", k32_SetFileAttributesA);

/* ---- Standard handles ----
 * One persistent object per fd 0/1/2. CloseHandle on the handle only drops
 * the table's reference; the next GetStdHandle hands out a fresh handle to
 * the same object, so the fd is never closed. */

#define STD_INPUT_HANDLE  ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE  ((DWORD)-12)

static pthread_mutex_t std_lock = PTHREAD_MUTEX_INITIALIZER;
static struct k32_file *std_obj[3];
static HANDLE std_handle[3];
static int std_replaced[3];   /* SetStdHandle stored a handle of its own */

static int std_index(DWORD id)
{
    switch (id) {
    case STD_INPUT_HANDLE: return 0;
    case STD_OUTPUT_HANDLE: return 1;
    case STD_ERROR_HANDLE: return 2;
    default: return -1;
    }
}

static HANDLE WINAPI k32_GetStdHandle(DWORD id)
{
    int i = std_index(id);
    if (i < 0) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h;
    DWORD saved = rl_get_last_error();
    pthread_mutex_lock(&std_lock);
    if (std_replaced[i]) {
        h = std_handle[i];
    } else if (!std_obj[i] && fcntl(i, F_GETFD) < 0) {
        h = NULL;   /* no such descriptor: like a GUI process without a console */
    } else {
        if (!std_obj[i]) {
            std_obj[i] = file_new(i, "<std>");
            if (std_obj[i]) {
                std_obj[i]->persistent = 1;
                std_obj[i]->readable = std_obj[i]->writable = 1;
            }
        }
        h = NULL;
        if (std_obj[i]) {
            struct rl_object *cur = std_handle[i] ? rl_handle_get(std_handle[i], RL_H_FILE) : NULL;
            if (cur)
                rl_object_release(cur);
            if (cur == &std_obj[i]->obj) {
                h = std_handle[i];
            } else {
                rl_object_addref(&std_obj[i]->obj);   /* the table's reference */
                h = rl_handle_new(&std_obj[i]->obj);
                if (!h)
                    rl_object_release(&std_obj[i]->obj);
                std_handle[i] = h;
            }
        }
    }
    pthread_mutex_unlock(&std_lock);
    rl_set_last_error(saved);
    return h;
}
RL_EXPORT("kernel32.dll", "GetStdHandle", k32_GetStdHandle);

static BOOL WINAPI k32_SetStdHandle(DWORD id, HANDLE h)
{
    int i = std_index(id);
    if (i < 0) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    pthread_mutex_lock(&std_lock);
    std_handle[i] = h;
    std_replaced[i] = 1;
    pthread_mutex_unlock(&std_lock);
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetStdHandle", k32_SetStdHandle);

static UINT WINAPI k32_SetHandleCount(UINT n)
{
    return n;
}
RL_EXPORT("kernel32.dll", "SetHandleCount", k32_SetHandleCount);

/* ---- Console ----
 * There is no console: output goes to the handle's fd (stdout, normally)
 * and the mode queries fail like they do for a redirected handle. */

static BOOL console_write(HANDLE h, const void *buf, DWORD n, LPDWORD written)
{
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    DWORD done;
    int err = io_write(f, buf, n, &done);
    if (err)
        rl_set_last_error(file_error(f, err));
    else if (written)
        *written = n;
    rl_object_release(&f->obj);
    return err == 0;
}

static BOOL WINAPI k32_WriteConsoleA(HANDLE h, LPCVOID buf, DWORD n, LPDWORD written, LPVOID reserved)
{
    if (written)
        *written = 0;
    return console_write(h, buf, n, written);
}
RL_EXPORT("kernel32.dll", "WriteConsoleA", k32_WriteConsoleA);

static BOOL WINAPI k32_WriteConsoleW(HANDLE h, LPCVOID buf, DWORD n, LPDWORD written, LPVOID reserved)
{
    enum { CHUNK = 256 };
    const WCHAR *w = buf;
    WCHAR tmp[CHUNK + 1];
    char out[CHUNK * 4 + 1];
    if (written)
        *written = 0;
    struct k32_file *f = k32_file_get(h);
    if (!f)
        return FALSE;
    int err = 0;
    for (DWORD pos = 0; pos < n && !err;) {
        DWORD take = n - pos < CHUNK ? n - pos : CHUNK;
        /* Never split a surrogate pair across two conversions. */
        if (take > 1 && take == CHUNK && w[pos + take - 1] >= 0xd800 && w[pos + take - 1] < 0xdc00)
            take--;
        DWORD m = 0;
        for (DWORD i = 0; i < take; i++)   /* rl_w2utf8 stops at a NUL */
            if (w[pos + i])
                tmp[m++] = w[pos + i];
        tmp[m] = 0;
        DWORD done;
        size_t len = rl_w2utf8(tmp, out, sizeof out);
        err = io_write(f, out, (DWORD)len, &done);
        pos += take;
    }
    if (err)
        rl_set_last_error(file_error(f, err));
    else if (written)
        *written = n;
    rl_object_release(&f->obj);
    return err == 0;
}
RL_EXPORT("kernel32.dll", "WriteConsoleW", k32_WriteConsoleW);

static BOOL WINAPI k32_ReadConsoleA(HANDLE h, LPVOID buf, DWORD n, LPDWORD nread, LPVOID input_control)
{
    if (nread)
        *nread = 0;
    rl_set_last_error(ERROR_INVALID_HANDLE);
    return FALSE;
}
RL_EXPORT("kernel32.dll", "ReadConsoleA", k32_ReadConsoleA);
RL_EXPORT("kernel32.dll", "ReadConsoleW", k32_ReadConsoleA);   /* same signature, same answer */

static BOOL WINAPI k32_GetConsoleMode(HANDLE h, LPDWORD mode)
{
    rl_set_last_error(ERROR_INVALID_HANDLE);
    return FALSE;
}
RL_EXPORT("kernel32.dll", "GetConsoleMode", k32_GetConsoleMode);

static UINT WINAPI k32_GetConsoleCP(void)
{
    return 437;
}
RL_EXPORT("kernel32.dll", "GetConsoleCP", k32_GetConsoleCP);
RL_EXPORT("kernel32.dll", "GetConsoleOutputCP", k32_GetConsoleCP);

static BOOL WINAPI k32_SetConsoleCtrlHandler(LPVOID handler, BOOL add)
{
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetConsoleCtrlHandler", k32_SetConsoleCtrlHandler);
