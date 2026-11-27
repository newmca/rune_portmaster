/* kernel32 file, directory and console package (src/k32_file*.c): structures
 * and helpers shared between its files, and the file object other packages
 * (file mappings, ...) can reach through a HANDLE.
 *
 * Every file of the package defines _GNU_SOURCE and _FILE_OFFSET_BITS 64
 * before its first include: the loader is a 32-bit process and Windows file
 * sizes and offsets are 64-bit. */
#pragma once

#include "rl.h"
#include <sys/stat.h>

#if !defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS != 64
#error "define _FILE_OFFSET_BITS 64 before the first include"
#endif

#define K32F_WPATH_MAX 1024   /* WCHARs: longest path the A/W layers handle */
#define K32F_HOST_MAX  4096   /* bytes: longest host path */

/* Win32 constants not in win32.h. */
#define ERROR_NOT_SAME_DEVICE      17
#define ERROR_WRITE_FAULT          29
#define ERROR_READ_FAULT           30
#define ERROR_DISK_FULL            112
#define ERROR_NEGATIVE_SEEK        131
#define ERROR_FILENAME_EXCED_RANGE 206
#define ERROR_DIRECTORY            267

typedef struct {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD dwVolumeSerialNumber, nFileSizeHigh, nFileSizeLow;
    DWORD nNumberOfLinks, nFileIndexHigh, nFileIndexLow;
} BY_HANDLE_FILE_INFORMATION, *LPBY_HANDLE_FILE_INFORMATION;

typedef struct {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
} WIN32_FILE_ATTRIBUTE_DATA, *LPWIN32_FILE_ATTRIBUTE_DATA;

_Static_assert(sizeof(BY_HANDLE_FILE_INFORMATION) == 52, "BY_HANDLE_FILE_INFORMATION size");
_Static_assert(sizeof(WIN32_FILE_ATTRIBUTE_DATA) == 36, "WIN32_FILE_ATTRIBUTE_DATA size");

/* A file handle's object (RL_H_FILE). */
struct k32_file {
    struct rl_object obj;
    int fd;
    char *path;                  /* host path, for delete-on-close */
    unsigned readable : 1, writable : 1, is_dir : 1, is_reg : 1;
    unsigned delete_on_close : 1;
    unsigned persistent : 1;     /* standard handle: the fd outlives the object */
};

/* The file object behind h with an extra reference (release it with
 * rl_object_release), or NULL with ERROR_INVALID_HANDLE. */
struct k32_file *k32_file_get(HANDLE h);

/* ---- helpers shared by the package's files ---- */

/* Last error for a failed host call on host_path: errno plus the Windows
 * distinction between a missing file and a missing directory. */
DWORD k32f_errno_to_win(const char *host_path, int err);
/* Windows path to host path; false (-1) with the last error set when the
 * name is empty, too long or unusable. */
int k32f_host_path(LPCWSTR name, char *out, size_t size);
/* ANSI (code page 1252) path to UTF-16, K32F_WPATH_MAX capacity. -1 with the
 * last error set when it does not fit. */
int k32f_a2w(LPCSTR a, WCHAR *out);

DWORD k32f_attrs(const struct stat *st);
void k32f_stat_times(const struct stat *st, FILETIME *create, FILETIME *access, FILETIME *write);

/* GetXxxDirectory-style result: length without the terminator when the
 * buffer (n units) holds it, else the length needed including it. */
DWORD k32f_ret_w(const WCHAR *s, size_t len, WCHAR *buf, DWORD n);
DWORD k32f_ret_a(const WCHAR *s, size_t len, char *buf, DWORD n);

/* GetFullPathName on UTF-16 into out, which must hold at least
 * 2 * K32F_WPATH_MAX WCHARs. Returns the length without the terminator, or
 * 0 with the last error set. file_part, when not NULL, receives the index
 * of the file name component, or (size_t)-1 when there is none. */
size_t k32f_full_path(LPCWSTR in, WCHAR *out, size_t count, size_t *file_part);
