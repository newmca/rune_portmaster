/* Unit tests for the k32file package: kernel32 files, directories, find,
 * paths, standard handles and console stubs. Everything happens in a scratch
 * directory under /tmp that serves as the game root (C:\Rune). */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "k32_file.h"

#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures, checks;
#define CHECK(cond)                                                              \
    do {                                                                         \
        checks++;                                                                \
        if (!(cond)) {                                                           \
            failures++;                                                          \
            printf("FAIL %s:%d: %s (last error %u)\n", __FILE__, __LINE__, #cond, \
                   (unsigned)rl_get_last_error());                               \
        }                                                                        \
    } while (0)
#define CHECK_ERR(cond, err) do { CHECK(cond); CHECK(rl_get_last_error() == (err)); } while (0)

#define DECL(ret, name, args) static ret(WINAPI *name) args
DECL(HANDLE, CreateFileW, (LPCWSTR, DWORD, DWORD, void *, DWORD, DWORD, HANDLE));
DECL(HANDLE, CreateFileA, (LPCSTR, DWORD, DWORD, void *, DWORD, DWORD, HANDLE));
DECL(BOOL, ReadFile, (HANDLE, LPVOID, DWORD, LPDWORD, LPVOID));
DECL(BOOL, WriteFile, (HANDLE, LPCVOID, DWORD, LPDWORD, LPVOID));
DECL(DWORD, SetFilePointer, (HANDLE, LONG, PLONG, DWORD));
DECL(BOOL, SetFilePointerEx, (HANDLE, DWORD, LONG, PLARGE_INTEGER, DWORD));
DECL(DWORD, GetFileSize, (HANDLE, LPDWORD));
DECL(BOOL, GetFileSizeEx, (HANDLE, PLARGE_INTEGER));
DECL(BOOL, SetEndOfFile, (HANDLE));
DECL(BOOL, FlushFileBuffers, (HANDLE));
DECL(DWORD, GetFileType, (HANDLE));
DECL(BOOL, GetFileTime, (HANDLE, LPFILETIME, LPFILETIME, LPFILETIME));
DECL(BOOL, SetFileTime, (HANDLE, const FILETIME *, const FILETIME *, const FILETIME *));
DECL(BOOL, GetFileInformationByHandle, (HANDLE, LPBY_HANDLE_FILE_INFORMATION));
DECL(DWORD, GetFileAttributesW, (LPCWSTR));
DECL(DWORD, GetFileAttributesA, (LPCSTR));
DECL(BOOL, GetFileAttributesExW, (LPCWSTR, DWORD, LPVOID));
DECL(BOOL, SetFileAttributesW, (LPCWSTR, DWORD));
DECL(HANDLE, FindFirstFileW, (LPCWSTR, LPWIN32_FIND_DATAW));
DECL(BOOL, FindNextFileW, (HANDLE, LPWIN32_FIND_DATAW));
DECL(HANDLE, FindFirstFileA, (LPCSTR, LPWIN32_FIND_DATAA));
DECL(BOOL, FindNextFileA, (HANDLE, LPWIN32_FIND_DATAA));
DECL(BOOL, FindClose, (HANDLE));
DECL(BOOL, DeleteFileW, (LPCWSTR));
DECL(BOOL, DeleteFileA, (LPCSTR));
DECL(BOOL, MoveFileW, (LPCWSTR, LPCWSTR));
DECL(BOOL, CopyFileW, (LPCWSTR, LPCWSTR, BOOL));
DECL(BOOL, CreateDirectoryW, (LPCWSTR, void *));
DECL(BOOL, CreateDirectoryA, (LPCSTR, void *));
DECL(BOOL, RemoveDirectoryW, (LPCWSTR));
DECL(DWORD, GetCurrentDirectoryW, (DWORD, LPWSTR));
DECL(DWORD, GetCurrentDirectoryA, (DWORD, LPSTR));
DECL(BOOL, SetCurrentDirectoryW, (LPCWSTR));
DECL(DWORD, GetSystemDirectoryW, (LPWSTR, UINT));
DECL(DWORD, GetSystemDirectoryA, (LPSTR, UINT));
DECL(DWORD, GetWindowsDirectoryW, (LPWSTR, UINT));
DECL(DWORD, GetWindowsDirectoryA, (LPSTR, UINT));
DECL(DWORD, GetFullPathNameW, (LPCWSTR, DWORD, LPWSTR, LPWSTR *));
DECL(DWORD, GetFullPathNameA, (LPCSTR, DWORD, LPSTR, LPSTR *));
DECL(DWORD, GetTempPathW, (DWORD, LPWSTR));
DECL(UINT, GetTempFileNameW, (LPCWSTR, LPCWSTR, UINT, LPWSTR));
DECL(DWORD, GetLongPathNameW, (LPCWSTR, LPWSTR, DWORD));
DECL(DWORD, SearchPathW, (LPCWSTR, LPCWSTR, LPCWSTR, DWORD, LPWSTR, LPWSTR *));
DECL(HANDLE, GetStdHandle, (DWORD));
DECL(BOOL, SetStdHandle, (DWORD, HANDLE));
DECL(UINT, SetHandleCount, (UINT));
DECL(BOOL, WriteConsoleA, (HANDLE, LPCVOID, DWORD, LPDWORD, LPVOID));
DECL(BOOL, WriteConsoleW, (HANDLE, LPCVOID, DWORD, LPDWORD, LPVOID));
DECL(BOOL, ReadConsoleW, (HANDLE, LPVOID, DWORD, LPDWORD, LPVOID));
DECL(BOOL, GetConsoleMode, (HANDLE, LPDWORD));
DECL(UINT, GetConsoleCP, (void));
DECL(UINT, GetConsoleOutputCP, (void));
DECL(BOOL, SetConsoleCtrlHandler, (LPVOID, BOOL));
DECL(UINT, GetDriveTypeW, (LPCWSTR));
DECL(BOOL, GetDiskFreeSpaceW, (LPCWSTR, LPDWORD, LPDWORD, LPDWORD, LPDWORD));
DECL(DWORD, GetLogicalDrives, (void));

#define BIND(n)                                                                  \
    do {                                                                         \
        const struct rl_export *e_ = rl_builtin_lookup("kernel32.dll", #n, 0);   \
        if (!e_) {                                                               \
            printf("FAIL: kernel32!%s is not exported\n", #n);                   \
            exit(1);                                                             \
        }                                                                        \
        n = e_->addr;                                                            \
    } while (0)

#define GENERIC_READ  0x80000000u
#define GENERIC_WRITE 0x40000000u
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define BACKUP 0x02000000u
#define DELETE_ON_CLOSE 0x04000000u

/* Rotating buffers, so several conversions fit in one expression. */
static const WCHAR *W(const char *s)
{
    static WCHAR buf[8][1024];
    static int i;
    WCHAR *b = buf[i++ & 7];
    rl_utf82w(s, b, 1024);
    return b;
}

static const char *U(const WCHAR *w)
{
    static char buf[8][2048];
    static int i;
    char *b = buf[i++ & 7];
    rl_w2utf8(w, b, 2048);
    return b;
}

static HANDLE create(const char *name, DWORD access, DWORD disp)
{
    return CreateFileW(W(name), access, 0, NULL, disp, 0, NULL);
}

/* Creates a file with the given contents (host side, no API involved). */
static void host_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fputs(data, f);
    fclose(f);
}

static char *slurp(const char *path, size_t *len)
{
    static char buf[65536];
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f)
        fclose(f);
    buf[n] = 0;
    if (len)
        *len = n;
    return buf;
}

/* Recursive delete without nftw, which box64's 32-bit mode does not wrap. */
static void remove_tree(const char *p)
{
    DIR *d = opendir(p);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
                continue;
            char sub[1024];
            snprintf(sub, sizeof sub, "%s/%s", p, de->d_name);
            struct stat st;
            if (!lstat(sub, &st) && S_ISDIR(st.st_mode))
                remove_tree(sub);
            else
                unlink(sub);
        }
        closedir(d);
    }
    chmod(p, 0755);
    rmdir(p);
}

static char root[256], game[300];

/* Host path of a file below the game root (C:\\Rune). */
static const char *H(const char *rel)
{
    static char buf[8][600];
    static int i;
    char *b = buf[i++ & 7];
    snprintf(b, 600, "%s/%s", game, rel);
    return b;
}

static void test_file_io(void)
{
    char buf[64];
    DWORD n;

    HANDLE h = create("C:\\Rune\\a.bin", GENERIC_READ | GENERIC_WRITE, CREATE_NEW);
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(GetFileType(h) == 1);
    CHECK(WriteFile(h, "hello world", 11, &n, NULL) && n == 11);
    CHECK(GetFileSize(h, NULL) == 11);
    LARGE_INTEGER sz;
    CHECK(GetFileSizeEx(h, &sz) && sz.QuadPart == 11);
    CHECK(SetFilePointer(h, 0, NULL, 0) == 0);
    CHECK(ReadFile(h, buf, 5, &n, NULL) && n == 5 && !memcmp(buf, "hello", 5));
    CHECK(ReadFile(h, buf, 100, &n, NULL) && n == 6 && !memcmp(buf, " world", 6));
    n = 99;
    CHECK(ReadFile(h, buf, 10, &n, NULL) && n == 0);   /* EOF is a success with 0 bytes */
    CHECK(SetFilePointer(h, -5, NULL, 2) == 6);
    CHECK(ReadFile(h, buf, 5, &n, NULL) && n == 5 && !memcmp(buf, "world", 5));
    CHECK(SetFilePointer(h, 2, NULL, 1) == 13);   /* past EOF is allowed */
    CHECK(SetFilePointer(h, 3, NULL, 0) == 3);

    /* Negative position. */
    CHECK_ERR(SetFilePointer(h, -1, NULL, 0) == 0xFFFFFFFFu, ERROR_NEGATIVE_SEEK);
    CHECK_ERR(SetFilePointer(h, 0, NULL, 7) == 0xFFFFFFFFu, ERROR_INVALID_PARAMETER);

    /* 64-bit distances. */
    LONG high = 1;
    rl_set_last_error(77);
    DWORD low = SetFilePointer(h, 0x10, &high, 0);
    CHECK(low == 0x10 && high == 1 && rl_get_last_error() == 0);
    DWORD size_high = 99;
    CHECK(GetFileSize(h, &size_high) == 11 && size_high == 0);
    LARGE_INTEGER np;
    CHECK(SetFilePointerEx(h, 0, 1, &np, 0) && np.QuadPart == 0x100000000LL);
    CHECK(SetFilePointerEx(h, (DWORD)-4, -1, &np, 1) && np.QuadPart == 0xFFFFFFFCLL);
    CHECK(SetFilePointerEx(h, 0, 0, NULL, 0));

    /* SetEndOfFile truncates at the pointer, and grows. */
    CHECK(SetFilePointer(h, 5, NULL, 0) == 5);
    CHECK(SetEndOfFile(h) && GetFileSize(h, NULL) == 5);
    CHECK(SetFilePointer(h, 20, NULL, 0) == 20);
    CHECK(SetEndOfFile(h) && GetFileSize(h, NULL) == 20);
    CHECK(FlushFileBuffers(h));
    CHECK(rl_handle_close(h));

    /* Closed handles fail. */
    CHECK_ERR(!ReadFile(h, buf, 1, &n, NULL), ERROR_INVALID_HANDLE);
    CHECK_ERR(GetFileType(h) == 0, ERROR_INVALID_HANDLE);
    CHECK_ERR(GetFileSize(h, NULL) == 0xFFFFFFFFu, ERROR_INVALID_HANDLE);
    CHECK_ERR(!ReadFile(INVALID_HANDLE_VALUE, buf, 1, &n, NULL), ERROR_INVALID_HANDLE);

    /* Overlapped is not supported. */
    h = create("C:\\Rune\\a.bin", GENERIC_READ, OPEN_EXISTING);
    CHECK_ERR(!ReadFile(h, buf, 1, &n, buf), ERROR_INVALID_PARAMETER);
    /* No write access on a read-only handle. */
    CHECK_ERR(!WriteFile(h, "x", 1, &n, NULL), ERROR_ACCESS_DENIED);
    CHECK_ERR(!SetEndOfFile(h), ERROR_ACCESS_DENIED);
    CHECK_ERR(!FlushFileBuffers(h), ERROR_ACCESS_DENIED);
    rl_handle_close(h);

    /* Write-only handle cannot read. */
    h = create("C:\\Rune\\a.bin", GENERIC_WRITE, OPEN_EXISTING);
    CHECK_ERR(!ReadFile(h, buf, 1, &n, NULL), ERROR_ACCESS_DENIED);
    rl_handle_close(h);

    /* The file data really is on the host. */
    size_t len;
    char *data = slurp(H("a.bin"), &len);
    (void)data;
    CHECK(len == 20);
}

static void test_dispositions(void)
{
    HANDLE h;

    h = create("C:\\Rune\\d1.txt", GENERIC_WRITE, CREATE_NEW);
    CHECK(h != INVALID_HANDLE_VALUE);
    DWORD n;
    WriteFile(h, "abc", 3, &n, NULL);
    rl_handle_close(h);
    CHECK_ERR(create("C:\\Rune\\D1.TXT", GENERIC_WRITE, CREATE_NEW) == INVALID_HANDLE_VALUE, ERROR_FILE_EXISTS);

    /* CREATE_ALWAYS: 0 when new, ERROR_ALREADY_EXISTS when it truncated. */
    rl_set_last_error(1234);
    h = create("C:\\Rune\\new.txt", GENERIC_WRITE, CREATE_ALWAYS);
    CHECK(h != INVALID_HANDLE_VALUE && rl_get_last_error() == 0);
    rl_handle_close(h);
    rl_set_last_error(0);
    h = create("C:\\Rune\\d1.txt", GENERIC_WRITE, CREATE_ALWAYS);
    CHECK(h != INVALID_HANDLE_VALUE && rl_get_last_error() == ERROR_ALREADY_EXISTS);
    CHECK(GetFileSize(h, NULL) == 0);
    rl_handle_close(h);

    /* OPEN_EXISTING */
    CHECK_ERR(create("C:\\Rune\\missing.txt", GENERIC_READ, OPEN_EXISTING) == INVALID_HANDLE_VALUE, ERROR_FILE_NOT_FOUND);
    CHECK_ERR(create("C:\\Rune\\nodir\\x.txt", GENERIC_READ, OPEN_EXISTING) == INVALID_HANDLE_VALUE, ERROR_PATH_NOT_FOUND);
    CHECK_ERR(create("C:\\Rune\\nodir\\x.txt", GENERIC_WRITE, CREATE_ALWAYS) == INVALID_HANDLE_VALUE, ERROR_PATH_NOT_FOUND);
    CHECK_ERR(create("", GENERIC_READ, OPEN_EXISTING) == INVALID_HANDLE_VALUE, ERROR_PATH_NOT_FOUND);
    CHECK_ERR(create("C:\\Rune\\d1.txt", GENERIC_READ, 9) == INVALID_HANDLE_VALUE, ERROR_INVALID_PARAMETER);

    /* OPEN_ALWAYS */
    rl_set_last_error(55);
    h = create("C:\\Rune\\oa.txt", GENERIC_WRITE, OPEN_ALWAYS);
    CHECK(h != INVALID_HANDLE_VALUE && rl_get_last_error() == 0);
    WriteFile(h, "12345", 5, &n, NULL);
    rl_handle_close(h);
    h = create("C:\\Rune\\oa.txt", GENERIC_READ | GENERIC_WRITE, OPEN_ALWAYS);
    CHECK(h != INVALID_HANDLE_VALUE && rl_get_last_error() == ERROR_ALREADY_EXISTS && GetFileSize(h, NULL) == 5);
    rl_handle_close(h);

    /* TRUNCATE_EXISTING needs write access and an existing file. */
    CHECK_ERR(create("C:\\Rune\\oa.txt", GENERIC_READ, TRUNCATE_EXISTING) == INVALID_HANDLE_VALUE, ERROR_INVALID_PARAMETER);
    CHECK_ERR(create("C:\\Rune\\none.txt", GENERIC_WRITE, TRUNCATE_EXISTING) == INVALID_HANDLE_VALUE, ERROR_FILE_NOT_FOUND);
    h = create("C:\\Rune\\oa.txt", GENERIC_WRITE, TRUNCATE_EXISTING);
    CHECK(h != INVALID_HANDLE_VALUE && GetFileSize(h, NULL) == 0);
    rl_handle_close(h);

    /* Case-insensitive lookup keeps the on-disk name. */
    h = create("c:\\RUNE\\OA.TXT", GENERIC_READ, OPEN_EXISTING);
    CHECK(h != INVALID_HANDLE_VALUE);
    rl_handle_close(h);

    /* ANSI variant. */
    h = CreateFileA("C:\\Rune\\oa.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE);
    rl_handle_close(h);
    CHECK_ERR(CreateFileA(NULL, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL) == INVALID_HANDLE_VALUE, ERROR_PATH_NOT_FOUND);

    /* Directories need FILE_FLAG_BACKUP_SEMANTICS. */
    mkdir(H("dir"), 0755);
    CHECK_ERR(create("C:\\Rune\\dir", GENERIC_READ, OPEN_EXISTING) == INVALID_HANDLE_VALUE, ERROR_ACCESS_DENIED);
    h = CreateFileW(W("C:\\Rune\\dir"), GENERIC_READ, 0, NULL, OPEN_EXISTING, BACKUP, NULL);
    CHECK(h != INVALID_HANDLE_VALUE && GetFileType(h) == 1);
    DWORD got;
    char b;
    CHECK_ERR(!ReadFile(h, &b, 1, &got, NULL), ERROR_INVALID_FUNCTION);
    rl_handle_close(h);
    CHECK_ERR(create("C:\\Rune\\dir", GENERIC_READ, CREATE_NEW) == INVALID_HANDLE_VALUE, ERROR_FILE_EXISTS);

    /* DELETE_ON_CLOSE removes the file with the last handle. */
    h = CreateFileW(W("C:\\Rune\\tmp.del"), GENERIC_WRITE, 0, NULL, CREATE_NEW, DELETE_ON_CLOSE, NULL);
    CHECK(h != INVALID_HANDLE_VALUE && access(H("tmp.del"), F_OK) == 0);
    rl_handle_close(h);
    CHECK(access(H("tmp.del"), F_OK) != 0);

    /* FILE_ATTRIBUTE_READONLY on creation: a writable handle, then read-only. */
    h = CreateFileW(W("C:\\Rune\\ro_new.txt"), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_READONLY, NULL);
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, "x", 1, &n, NULL));
    rl_handle_close(h);
    CHECK(GetFileAttributesW(W("C:\\Rune\\ro_new.txt")) & FILE_ATTRIBUTE_READONLY);
}

static void test_attributes_and_times(void)
{
    DWORD a = GetFileAttributesW(W("C:\\Rune\\a.bin"));
    CHECK(a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_READONLY));
    CHECK(GetFileAttributesW(W("C:\\Rune\\dir")) & FILE_ATTRIBUTE_DIRECTORY);
    CHECK_ERR(GetFileAttributesW(W("C:\\Rune\\nope")) == INVALID_FILE_ATTRIBUTES, ERROR_FILE_NOT_FOUND);
    CHECK_ERR(GetFileAttributesW(W("C:\\Rune\\nope\\x")) == INVALID_FILE_ATTRIBUTES, ERROR_PATH_NOT_FOUND);
    CHECK(GetFileAttributesA("C:\\RUNE\\A.BIN") == a);

    WIN32_FILE_ATTRIBUTE_DATA ex;
    CHECK(GetFileAttributesExW(W("C:\\Rune\\a.bin"), 0, &ex) && ex.nFileSizeLow == 20 && ex.dwFileAttributes == a);
    CHECK_ERR(!GetFileAttributesExW(W("C:\\Rune\\a.bin"), 1, &ex), ERROR_INVALID_PARAMETER);

    /* Read-only toggles the write permission, delete refuses read-only files. */
    host_file(H("ro.txt"), "ro");
    CHECK(SetFileAttributesW(W("C:\\Rune\\ro.txt"), FILE_ATTRIBUTE_READONLY));
    CHECK(GetFileAttributesW(W("C:\\Rune\\ro.txt")) & FILE_ATTRIBUTE_READONLY);
    CHECK_ERR(create("C:\\Rune\\ro.txt", GENERIC_WRITE, OPEN_EXISTING) == INVALID_HANDLE_VALUE, ERROR_ACCESS_DENIED);
    CHECK_ERR(create("C:\\Rune\\ro.txt", GENERIC_WRITE, CREATE_ALWAYS) == INVALID_HANDLE_VALUE, ERROR_ACCESS_DENIED);
    CHECK_ERR(!DeleteFileW(W("C:\\Rune\\ro.txt")), ERROR_ACCESS_DENIED);
    HANDLE h = create("C:\\Rune\\ro.txt", GENERIC_READ, OPEN_EXISTING);
    CHECK(h != INVALID_HANDLE_VALUE);
    rl_handle_close(h);
    CHECK(SetFileAttributesW(W("C:\\Rune\\ro.txt"), FILE_ATTRIBUTE_NORMAL));
    CHECK(!(GetFileAttributesW(W("C:\\Rune\\ro.txt")) & FILE_ATTRIBUTE_READONLY));
    CHECK(DeleteFileW(W("C:\\Rune\\ro.txt")));
    CHECK_ERR(!SetFileAttributesW(W("C:\\Rune\\ro.txt"), 0), ERROR_FILE_NOT_FOUND);

    /* Times and file information. */
    h = create("C:\\Rune\\a.bin", GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING);
    FILETIME want, c, ac, w;
    ULONGLONG t = rl_unix_to_filetime(1500000000, 250000000);
    want.dwLowDateTime = (DWORD)t;
    want.dwHighDateTime = (DWORD)(t >> 32);
    CHECK(SetFileTime(h, NULL, &want, &want));
    CHECK(GetFileTime(h, &c, &ac, &w));
    CHECK(w.dwLowDateTime == want.dwLowDateTime && w.dwHighDateTime == want.dwHighDateTime);
    CHECK(ac.dwLowDateTime == want.dwLowDateTime && ac.dwHighDateTime == want.dwHighDateTime);
    BY_HANDLE_FILE_INFORMATION info;
    CHECK(GetFileInformationByHandle(h, &info) && info.nFileSizeLow == 20 && info.nFileSizeHigh == 0 &&
          info.nNumberOfLinks == 1 && !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
          info.ftLastWriteTime.dwLowDateTime == want.dwLowDateTime);
    rl_handle_close(h);
}

static int count_find(const char *pattern, char names[][64], int max)
{
    WIN32_FIND_DATAW d;
    int n = 0;
    rl_set_last_error(0);
    HANDLE h = FindFirstFileW(W(pattern), &d);
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    do {
        if (n < max)
            snprintf(names[n], 64, "%s", U(d.cFileName));
        n++;
    } while (FindNextFileW(h, &d));
    CHECK(rl_get_last_error() == ERROR_NO_MORE_FILES);
    CHECK(FindClose(h));
    return n;
}

static int has(char names[][64], int n, const char *name)
{
    for (int i = 0; i < n && i < 64; i++)
        if (!strcmp(names[i], name))
            return 1;
    return 0;
}

static void test_find(void)
{
    mkdir(H("find"), 0755);
    mkdir(H("find/Maps"), 0755);
    host_file(H("find/Core.u"), "0123456789");
    host_file(H("find/Core.uax"), "x");
    host_file(H("find/Engine.u"), "yy");
    host_file(H("find/noext"), "z");
    host_file(H("find/two.dots.u"), "z");
    chmod(H("find/noext"), 0444);

    char names[64][64];
    int n = count_find("C:\\Rune\\find\\*.u", names, 64);
    CHECK(n == 3 && has(names, n, "Core.u") && has(names, n, "Engine.u") && has(names, n, "two.dots.u"));
    CHECK(!has(names, n, "Core.uax"));

    n = count_find("C:\\Rune\\find\\*.U", names, 64);   /* case-insensitive */
    CHECK(n == 3);
    n = count_find("C:\\Rune\\find\\*.*", names, 64);
    CHECK(n == 8 && has(names, n, "noext") && has(names, n, "Maps") && has(names, n, ".") && has(names, n, ".."));
    CHECK(!strcmp(names[0], ".") && !strcmp(names[1], ".."));   /* NTFS-like order */
    CHECK(!strcmp(names[2], "Core.u") && !strcmp(names[3], "Core.uax"));
    n = count_find("C:\\Rune\\find\\*", names, 64);
    CHECK(n == 8 && has(names, n, "noext"));
    n = count_find("C:\\Rune\\find\\C?re.u", names, 64);
    CHECK(n == 1 && !strcmp(names[0], "Core.u"));
    n = count_find("C:\\Rune\\find\\co*", names, 64);
    CHECK(n == 2);
    n = count_find("C:\\Rune\\find\\*.", names, 64);   /* names without an extension */
    CHECK(n == 4 && has(names, n, "noext") && has(names, n, "Maps") && !has(names, n, "Core.u"));
    n = count_find("C:\\Rune\\find\\noext.*", names, 64);
    CHECK(n == 1);
    n = count_find("C:\\Rune\\find\\*.zzz", names, 64);
    CHECK_ERR(n == -1, ERROR_FILE_NOT_FOUND);
    n = count_find("C:\\Rune\\missingdir\\*.u", names, 64);
    CHECK_ERR(n == -1, ERROR_PATH_NOT_FOUND);

    /* Exact names. */
    n = count_find("C:\\Rune\\find\\core.U", names, 64);
    CHECK(n == 1 && !strcmp(names[0], "Core.u"));   /* on-disk spelling */
    n = count_find("C:\\Rune\\find\\maps", names, 64);
    CHECK(n == 1 && !strcmp(names[0], "Maps"));
    n = count_find("C:\\Rune\\find\\absent.u", names, 64);
    CHECK_ERR(n == -1, ERROR_FILE_NOT_FOUND);
    n = count_find("C:\\Rune\\find\\", names, 64);
    CHECK_ERR(n == -1, ERROR_FILE_NOT_FOUND);
    CHECK_ERR(FindFirstFileW(W(""), &(WIN32_FIND_DATAW){0}) == INVALID_HANDLE_VALUE, ERROR_PATH_NOT_FOUND);

    /* Entry contents. */
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(W("C:\\Rune\\find\\core.u"), &d);
    CHECK(h != INVALID_HANDLE_VALUE && d.nFileSizeLow == 10 && d.nFileSizeHigh == 0 &&
          !(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && d.cAlternateFileName[0] == 0);
    CHECK(d.ftLastWriteTime.dwHighDateTime > 0x01d00000u);   /* after 2014 */
    CHECK(!FindNextFileW(h, &d) && rl_get_last_error() == ERROR_NO_MORE_FILES);
    CHECK(FindClose(h));
    CHECK_ERR(!FindClose(h), ERROR_INVALID_HANDLE);
    h = FindFirstFileW(W("C:\\Rune\\find\\Maps"), &d);
    CHECK(h != INVALID_HANDLE_VALUE && (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && d.nFileSizeLow == 0);
    FindClose(h);
    h = FindFirstFileW(W("C:\\Rune\\find\\noext"), &d);
    CHECK(h != INVALID_HANDLE_VALUE && (d.dwFileAttributes & FILE_ATTRIBUTE_READONLY));
    FindClose(h);
    CHECK_ERR(!FindNextFileW(INVALID_HANDLE_VALUE, &d), ERROR_INVALID_HANDLE);

    /* A closed handle, a non-find handle and an enumeration continued after
     * a file vanished. */
    HANDLE file = create("C:\\Rune\\a.bin", GENERIC_READ, OPEN_EXISTING);
    CHECK_ERR(!FindNextFileW(file, &d), ERROR_INVALID_HANDLE);
    CHECK_ERR(!FindClose(file), ERROR_INVALID_HANDLE);
    rl_handle_close(file);
    h = FindFirstFileW(W("C:\\Rune\\find\\*.u"), &d);
    unlink(H("find/two.dots.u"));
    int left = 1;
    while (FindNextFileW(h, &d))
        left++;
    CHECK(left == 2);   /* the deleted name is skipped */
    FindClose(h);

    /* ANSI variant. */
    WIN32_FIND_DATAA da;
    h = FindFirstFileA("C:\\Rune\\find\\*.u", &da);
    CHECK(h != INVALID_HANDLE_VALUE && !strcmp(da.cFileName, "Core.u") && da.nFileSizeLow == 10);
    CHECK(FindNextFileA(h, &da) && !strcmp(da.cFileName, "Engine.u"));
    CHECK(!FindNextFileA(h, &da) && rl_get_last_error() == ERROR_NO_MORE_FILES);
    FindClose(h);

    /* A relative pattern follows the current directory. */
    CHECK(SetCurrentDirectoryW(W("C:\\Rune\\find")));
    n = count_find("*.uax", names, 64);
    CHECK(n == 1 && !strcmp(names[0], "Core.uax"));
    n = count_find("Maps\\*", names, 64);
    CHECK(n == 2);   /* "." and ".." of an empty directory */
    CHECK(SetCurrentDirectoryW(W("C:\\Rune")));
}

static void test_directories_and_files(void)
{
    CHECK(CreateDirectoryW(W("C:\\Rune\\newdir"), NULL));
    CHECK_ERR(!CreateDirectoryW(W("C:\\Rune\\newdir"), NULL), ERROR_ALREADY_EXISTS);
    CHECK_ERR(!CreateDirectoryW(W("C:\\Rune\\a.bin"), NULL), ERROR_ALREADY_EXISTS);
    CHECK_ERR(!CreateDirectoryW(W("C:\\Rune\\no\\such\\dir"), NULL), ERROR_PATH_NOT_FOUND);
    CHECK(CreateDirectoryA("C:\\Rune\\newdir\\sub", NULL));
    CHECK_ERR(!RemoveDirectoryW(W("C:\\Rune\\newdir")), ERROR_DIR_NOT_EMPTY);
    CHECK(RemoveDirectoryW(W("C:\\Rune\\newdir\\sub")));
    CHECK_ERR(!RemoveDirectoryW(W("C:\\Rune\\newdir\\sub")), ERROR_FILE_NOT_FOUND);
    CHECK_ERR(!RemoveDirectoryW(W("C:\\Rune\\a.bin")), ERROR_DIRECTORY);

    /* Move, copy, delete. */
    host_file(H("newdir/src.txt"), "payload");
    CHECK(CopyFileW(W("C:\\Rune\\newdir\\src.txt"), W("C:\\Rune\\newdir\\copy.txt"), TRUE));
    CHECK(!strcmp(slurp(H("newdir/copy.txt"), NULL), "payload"));
    CHECK_ERR(!CopyFileW(W("C:\\Rune\\newdir\\src.txt"), W("C:\\Rune\\newdir\\copy.txt"), TRUE), ERROR_FILE_EXISTS);
    host_file(H("newdir/src.txt"), "changed!");
    CHECK(CopyFileW(W("C:\\Rune\\newdir\\src.txt"), W("C:\\Rune\\newdir\\copy.txt"), FALSE));
    CHECK(!strcmp(slurp(H("newdir/copy.txt"), NULL), "changed!"));
    CHECK_ERR(!CopyFileW(W("C:\\Rune\\newdir\\gone.txt"), W("C:\\Rune\\newdir\\x.txt"), FALSE), ERROR_FILE_NOT_FOUND);
    CHECK_ERR(!CopyFileW(W("C:\\Rune\\newdir"), W("C:\\Rune\\x.txt"), FALSE), ERROR_ACCESS_DENIED);
    CHECK_ERR(!CopyFileW(W("C:\\Rune\\newdir\\src.txt"), W("C:\\Rune\\newdir\\SRC.TXT"), FALSE), ERROR_SHARING_VIOLATION);
    CHECK(!strcmp(slurp(H("newdir/src.txt"), NULL), "changed!"));   /* source survived */

    CHECK(MoveFileW(W("C:\\Rune\\newdir\\copy.txt"), W("C:\\Rune\\newdir\\moved.txt")));
    CHECK(access(H("newdir/copy.txt"), F_OK) != 0 && access(H("newdir/moved.txt"), F_OK) == 0);
    CHECK_ERR(!MoveFileW(W("C:\\Rune\\newdir\\moved.txt"), W("C:\\Rune\\newdir\\src.txt")), ERROR_ALREADY_EXISTS);
    CHECK_ERR(!MoveFileW(W("C:\\Rune\\newdir\\nothing"), W("C:\\Rune\\newdir\\x")), ERROR_FILE_NOT_FOUND);
    CHECK_ERR(!MoveFileW(W("C:\\Rune\\newdir\\moved.txt"), W("C:\\Rune\\nodir\\x")), ERROR_PATH_NOT_FOUND);
    CHECK(MoveFileW(W("C:\\Rune\\newdir"), W("C:\\Rune\\renamed")));   /* directories move too */

    CHECK(DeleteFileW(W("C:\\Rune\\renamed\\moved.txt")));
    CHECK_ERR(!DeleteFileW(W("C:\\Rune\\renamed\\moved.txt")), ERROR_FILE_NOT_FOUND);
    CHECK_ERR(!DeleteFileW(W("C:\\Rune\\renamed")), ERROR_ACCESS_DENIED);
    CHECK(DeleteFileA("C:\\Rune\\renamed\\src.txt"));
    CHECK(RemoveDirectoryW(W("C:\\Rune\\renamed")));
}

static void test_cwd_and_paths(void)
{
    WCHAR buf[300];
    char abuf[300];

    CHECK(SetCurrentDirectoryW(W("C:\\Rune")));
    DWORD len = GetCurrentDirectoryW(300, buf);
    CHECK(len == 7 && !strcmp(U(buf), "C:\\Rune"));
    CHECK(GetCurrentDirectoryA(300, abuf) == 7 && !strcmp(abuf, "C:\\Rune"));
    /* Too small: the size needed including the terminator, buffer untouched. */
    buf[0] = 0x55;
    CHECK(GetCurrentDirectoryW(7, buf) == 8 && buf[0] == 0x55);
    CHECK(GetCurrentDirectoryW(8, buf) == 7);
    CHECK(GetCurrentDirectoryW(0, NULL) == 8);

    mkdir(H("cwd"), 0755);
    CHECK(SetCurrentDirectoryW(W("cwd")));
    CHECK(GetCurrentDirectoryW(300, buf) == 11 && !strcmp(U(buf), "C:\\Rune\\cwd"));
    HANDLE h = create("rel.txt", GENERIC_WRITE, CREATE_NEW);   /* relative to the new directory */
    CHECK(h != INVALID_HANDLE_VALUE && access(H("cwd/rel.txt"), F_OK) == 0);
    rl_handle_close(h);
    CHECK(SetCurrentDirectoryW(W("..")));
    CHECK(GetCurrentDirectoryW(300, buf) == 7);
    CHECK_ERR(!SetCurrentDirectoryW(W("C:\\Rune\\none")), ERROR_FILE_NOT_FOUND);
    CHECK_ERR(!SetCurrentDirectoryW(W("C:\\Rune\\a.bin")), ERROR_DIRECTORY);
    CHECK(SetCurrentDirectoryW(W("Z:\\tmp")));
    CHECK(GetCurrentDirectoryW(300, buf) == 6 && !strcmp(U(buf), "Z:\\tmp"));
    CHECK(SetCurrentDirectoryW(W("C:\\Rune")));

    /* System and Windows directories. */
    CHECK(GetSystemDirectoryW(buf, 300) == 19 && !strcmp(U(buf), "C:\\Windows\\System32"));
    CHECK(GetSystemDirectoryA(abuf, 300) == 19 && !strcmp(abuf, "C:\\Windows\\System32"));
    CHECK(GetSystemDirectoryW(buf, 19) == 20);
    CHECK(GetSystemDirectoryW(buf, 20) == 19);
    CHECK(GetWindowsDirectoryW(buf, 300) == 10 && !strcmp(U(buf), "C:\\Windows"));
    CHECK(GetWindowsDirectoryA(abuf, 300) == 10 && !strcmp(abuf, "C:\\Windows"));
    CHECK(GetWindowsDirectoryA(abuf, 10) == 11);
    CHECK(GetWindowsDirectoryA(NULL, 0) == 11);

    /* GetFullPathName */
    LPWSTR part = NULL;
    len = GetFullPathNameW(W("foo\\..\\bar\\.\\baz.txt"), 300, buf, &part);
    CHECK(len == 19 && !strcmp(U(buf), "C:\\Rune\\bar\\baz.txt") && part == buf + 12 && !strcmp(U(part), "baz.txt"));
    CHECK(GetFullPathNameW(W("C:\\a\\b\\..\\..\\..\\x"), 300, buf, &part) == 4 && !strcmp(U(buf), "C:\\x") && part == buf + 3);
    CHECK(GetFullPathNameW(W("c:/a//b/"), 300, buf, &part) == 7 && !strcmp(U(buf), "c:\\a\\b\\") && part == NULL);
    CHECK(GetFullPathNameW(W("C:\\"), 300, buf, &part) == 3 && part == NULL);
    CHECK(GetFullPathNameW(W("\\x\\y"), 300, buf, &part) == 6 && !strcmp(U(buf), "C:\\x\\y"));
    CHECK(GetFullPathNameW(W("C:rel"), 300, buf, &part) == 11 && !strcmp(U(buf), "C:\\Rune\\rel"));
    CHECK(GetFullPathNameW(W("D:rel"), 300, buf, &part) == 6 && !strcmp(U(buf), "D:\\rel"));
    CHECK(GetFullPathNameW(W("\\\\srv\\share\\a\\..\\..\\.."), 300, buf, &part) == 11 && !strcmp(U(buf), "\\\\srv\\share"));
    CHECK(GetFullPathNameW(W("C:\\Rune\\x.u"), 5, buf, &part) == 12);   /* needed incl. terminator */
    CHECK_ERR(GetFullPathNameW(W(""), 300, buf, &part) == 0, ERROR_PATH_NOT_FOUND);
    CHECK(GetFullPathNameA("x\\y.u", 300, abuf, (LPSTR *)&part) == 13 && !strcmp(abuf, "C:\\Rune\\x\\y.u") &&
          (char *)part == abuf + 10);

    /* Long names are the identity for existing files. */
    CHECK(GetLongPathNameW(W("C:\\Rune\\a.bin"), buf, 300) == 13 && !strcmp(U(buf), "C:\\Rune\\a.bin"));
    CHECK_ERR(GetLongPathNameW(W("C:\\Rune\\nothere"), buf, 300) == 0, ERROR_FILE_NOT_FOUND);

    /* SearchPath: explicit directory, current directory, extension. */
    part = NULL;
    len = SearchPathW(W("C:\\Rune\\find"), W("core"), W(".u"), 300, buf, &part);
    CHECK(len == 19 && !strcmp(U(buf), "C:\\Rune\\find\\core.u"));
    CHECK(part && !strcmp(U(part), "core.u"));
    CHECK(SearchPathW(NULL, W("a.bin"), NULL, 300, buf, NULL) == 13 && !strcmp(U(buf), "C:\\Rune\\a.bin"));
    CHECK_ERR(SearchPathW(NULL, W("nothere.bin"), NULL, 300, buf, NULL) == 0, ERROR_FILE_NOT_FOUND);
    CHECK(SearchPathW(NULL, W("C:\\Rune\\a.bin"), NULL, 300, buf, NULL) == 13);
}

static void test_temp(void)
{
    WCHAR buf[300], name[300], name2[300];
    CHECK(GetTempPathW(300, buf) == 7 && !strcmp(U(buf), "Z:\\tmp\\"));
    CHECK(GetTempPathW(7, buf) == 8);
    UINT u = GetTempFileNameW(W("Z:\\tmp\\"), W("rl_long"), 0, name);
    CHECK(u != 0);
    const char *s = U(name);
    CHECK(!strncmp(s, "Z:\\tmp\\rl_", 10) && strlen(s) == 10 + 4 + 4);
    CHECK(strlen(s) > 4 && !strcmp(s + strlen(s) - 4, ".tmp"));
    CHECK(GetFileAttributesW(name) != INVALID_FILE_ATTRIBUTES);   /* created */
    UINT u2 = GetTempFileNameW(W("Z:\\tmp"), W("rl_"), 0, name2);
    CHECK(u2 != 0 && u2 != u && rl_wcscmp(name, name2) != 0);
    CHECK(GetFileAttributesW(name2) != INVALID_FILE_ATTRIBUTES);
    DeleteFileW(name);
    DeleteFileW(name2);

    /* An explicit number only formats the name. */
    CHECK(GetTempFileNameW(W("Z:\\tmp\\"), W("ab"), 0x1a2b, name) == 0x1a2b);
    CHECK(!strcmp(U(name), "Z:\\tmp\\ab1a2b.tmp"));
    CHECK(GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES);
    CHECK_ERR(GetTempFileNameW(W("Z:\\no\\such\\dir"), W("x"), 0, name) == 0, ERROR_PATH_NOT_FOUND);
}

static void test_std_and_console(void)
{
    DWORD n;
    fflush(stdout);
    HANDLE in = GetStdHandle((DWORD)-10), out = GetStdHandle((DWORD)-11), err = GetStdHandle((DWORD)-12);
    CHECK(in && in != INVALID_HANDLE_VALUE && out && out != INVALID_HANDLE_VALUE && err && err != INVALID_HANDLE_VALUE);
    CHECK(in != out && out != err);
    CHECK(GetStdHandle((DWORD)-11) == out);
    CHECK_ERR(GetStdHandle(5) == INVALID_HANDLE_VALUE, ERROR_INVALID_HANDLE);
    DWORD t = GetFileType(out);
    CHECK(t >= 1 && t <= 3);

    CHECK(WriteFile(out, "std: WriteFile ok\n", 18, &n, NULL) && n == 18);
    CHECK(WriteConsoleA(out, "std: WriteConsoleA ok\n", 22, &n, NULL) && n == 22);
    WCHAR *w = rl_utf82w_dup("std: WriteConsoleW caf\xc3\xa9 \xe2\x9c\x93 ok\n");
    CHECK(WriteConsoleW(out, w, (DWORD)rl_wcslen(w), &n, NULL) && n == rl_wcslen(w));
    free(w);
    fflush(stdout);

    /* CloseHandle never closes the descriptor: the std handle comes back. */
    CHECK(rl_handle_close(out));
    HANDLE out2 = GetStdHandle((DWORD)-11);
    CHECK(out2 && out2 != INVALID_HANDLE_VALUE);
    CHECK(WriteFile(out2, "std: after close ok\n", 20, &n, NULL) && n == 20);
    CHECK(fcntl(1, F_GETFD) >= 0);

    /* Console functions. */
    DWORD mode;
    CHECK_ERR(!GetConsoleMode(out2, &mode), ERROR_INVALID_HANDLE);
    CHECK(GetConsoleCP() == 437 && GetConsoleOutputCP() == 437);
    CHECK(SetConsoleCtrlHandler(NULL, TRUE));
    CHECK(SetHandleCount(20) == 20);
    WCHAR cb[4];
    CHECK(!ReadConsoleW(in, cb, 4, &n, NULL) && n == 0);

    /* Redirect the console to a file, as SetStdHandle does. */
    HANDLE f = create("C:\\Rune\\console.out", GENERIC_WRITE, CREATE_ALWAYS);
    CHECK(SetStdHandle((DWORD)-11, f));
    CHECK(GetStdHandle((DWORD)-11) == f);
    HANDLE cur = GetStdHandle((DWORD)-11);
    CHECK(WriteConsoleA(cur, "ansi\n", 5, &n, NULL) && n == 5);
    static const WCHAR wide[] = { 'c', 'a', 'f', 0xe9, ' ', 0x2713, ' ', 0xd83d, 0xde00, '\n' };
    CHECK(WriteConsoleW(cur, wide, 10, &n, NULL) && n == 10);
    /* A long string crossing the conversion chunks, with a pair on the edge. */
    WCHAR big[700];
    for (int i = 0; i < 700; i++)
        big[i] = 'a' + i % 26;
    big[255] = 0xd83d;
    big[256] = 0xde00;
    CHECK(WriteConsoleW(cur, big, 700, &n, NULL) && n == 700);
    CHECK_ERR(!SetStdHandle(7, f), ERROR_INVALID_HANDLE);
    rl_handle_close(f);
    SetStdHandle((DWORD)-11, out2);

    size_t len;
    char *data = slurp(H("console.out"), &len);
    CHECK(!strncmp(data, "ansi\ncaf\xc3\xa9 \xe2\x9c\x93 \xf0\x9f\x98\x80\n", 20));
    CHECK(len == 20 + 698 + 4);
    CHECK(!memcmp(data + 20 + 255, "\xf0\x9f\x98\x80", 4));   /* the pair survived the chunk edge */
}

static void test_drives(void)
{
    CHECK(GetDriveTypeW(W("C:\\")) == 3 && GetDriveTypeW(W("z:")) == 3 && GetDriveTypeW(NULL) == 3);
    CHECK(GetDriveTypeW(W("D:\\")) == 1);
    CHECK((GetLogicalDrives() & 4) && (GetLogicalDrives() & (1u << 25)) && !(GetLogicalDrives() & 8));
    DWORD spc, bps, nfree, ntotal;
    CHECK(GetDiskFreeSpaceW(W("C:\\"), &spc, &bps, &nfree, &ntotal));
    CHECK(spc * bps > 0 && ntotal >= nfree && ntotal > 0);
    CHECK(GetDiskFreeSpaceW(NULL, &spc, &bps, NULL, NULL));
    CHECK_ERR(!GetDiskFreeSpaceW(W("D:\\"), &spc, &bps, &nfree, &ntotal), ERROR_PATH_NOT_FOUND);
}

int main(void)
{
    char cwd[512];
    getcwd(cwd, sizeof cwd);
    snprintf(root, sizeof root, "/tmp/k32ftest.XXXXXX");
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        return 1;
    }
    snprintf(game, sizeof game, "%s/Rune", root);
    mkdir(game, 0755);
    snprintf(rl_game_root, sizeof rl_game_root, "%s", game);
    setenv("TMPDIR", "/tmp", 1);
    rl_thread_attach();
    if (chdir(root))
        return 1;

    BIND(CreateFileW); BIND(CreateFileA); BIND(ReadFile); BIND(WriteFile);
    BIND(SetFilePointer); BIND(SetFilePointerEx); BIND(GetFileSize); BIND(GetFileSizeEx);
    BIND(SetEndOfFile); BIND(FlushFileBuffers); BIND(GetFileType); BIND(GetFileTime);
    BIND(SetFileTime); BIND(GetFileInformationByHandle); BIND(GetFileAttributesW);
    BIND(GetFileAttributesA); BIND(GetFileAttributesExW); BIND(SetFileAttributesW);
    BIND(FindFirstFileW); BIND(FindNextFileW); BIND(FindFirstFileA); BIND(FindNextFileA);
    BIND(FindClose); BIND(DeleteFileW); BIND(DeleteFileA); BIND(MoveFileW); BIND(CopyFileW);
    BIND(CreateDirectoryW); BIND(CreateDirectoryA); BIND(RemoveDirectoryW);
    BIND(GetCurrentDirectoryW); BIND(GetCurrentDirectoryA); BIND(SetCurrentDirectoryW);
    BIND(GetSystemDirectoryW); BIND(GetSystemDirectoryA); BIND(GetWindowsDirectoryW);
    BIND(GetWindowsDirectoryA); BIND(GetFullPathNameW); BIND(GetFullPathNameA);
    BIND(GetTempPathW); BIND(GetTempFileNameW); BIND(GetLongPathNameW); BIND(SearchPathW);
    BIND(GetStdHandle); BIND(SetStdHandle); BIND(SetHandleCount); BIND(WriteConsoleA);
    BIND(WriteConsoleW); BIND(ReadConsoleW); BIND(GetConsoleMode); BIND(GetConsoleCP);
    BIND(GetConsoleOutputCP); BIND(SetConsoleCtrlHandler); BIND(GetDriveTypeW);
    BIND(GetDiskFreeSpaceW); BIND(GetLogicalDrives);

    /* Every row of docs/imports.tsv for this package plus the extras. */
    static const char *const required[] = {
        "CopyFileA", "CopyFileW", "CreateDirectoryA", "CreateDirectoryW", "CreateFileA",
        "CreateFileW", "DeleteFileA", "DeleteFileW", "FindClose", "FindFirstFileA",
        "FindFirstFileW", "FindNextFileA", "FindNextFileW", "FlushFileBuffers", "GetConsoleCP",
        "GetConsoleMode", "GetConsoleOutputCP", "GetCurrentDirectoryA", "GetCurrentDirectoryW",
        "GetFileSize", "GetFileType", "GetStdHandle", "GetSystemDirectoryA",
        "GetSystemDirectoryW", "GetWindowsDirectoryA", "GetWindowsDirectoryW", "MoveFileA",
        "MoveFileW", "ReadFile", "RemoveDirectoryA", "RemoveDirectoryW", "SetConsoleCtrlHandler",
        "SetCurrentDirectoryA", "SetCurrentDirectoryW", "SetEndOfFile", "SetFileAttributesA",
        "SetFileAttributesW", "SetFilePointer", "SetHandleCount", "SetStdHandle",
        "WriteConsoleA", "WriteConsoleW", "WriteFile",
        "GetFileAttributesA", "GetFileAttributesW", "GetFileAttributesExA", "GetFileAttributesExW",
        "GetFullPathNameA", "GetFullPathNameW", "GetTempPathA", "GetTempPathW",
        "GetTempFileNameA", "GetTempFileNameW", "GetFileTime", "SetFileTime", "GetFileSizeEx",
        "SetFilePointerEx", "GetFileInformationByHandle", "GetDriveTypeA", "GetDriveTypeW",
        "GetDiskFreeSpaceA", "GetDiskFreeSpaceW", "GetLongPathNameW", "GetShortPathNameW",
        "SearchPathW", "ReadConsoleA", "ReadConsoleW", "GetLogicalDrives",
    };
    for (size_t i = 0; i < sizeof required / sizeof *required; i++) {
        checks++;
        if (!rl_builtin_lookup("kernel32.dll", required[i], 0)) {
            failures++;
            printf("FAIL: kernel32!%s is not exported\n", required[i]);
        }
    }

    test_file_io();
    test_dispositions();
    test_attributes_and_times();
    test_find();
    test_directories_and_files();
    test_cwd_and_paths();
    test_temp();
    test_std_and_console();
    test_drives();

    if (chdir("/"))
        return 1;
    remove_tree(root);
    printf("k32file: %d checks, %d failures\n", checks, failures);
    printf("%s\n", failures ? "k32file FAILED" : "k32file ok");
    return failures != 0;
}
