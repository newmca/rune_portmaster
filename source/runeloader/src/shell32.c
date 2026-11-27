/* shell32: special folders, command line splitting and the shell calls
 * the game makes (ShellExecute for URLs and editors, a tray icon) that
 * have no meaning on the handheld.
 *
 * The user's profile folders map to C:\Rune\System\.home, inside the
 * writable game directory, and are created when asked for. */
#define _GNU_SOURCE
#include "rl.h"
#include "misc_win.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- ShellExecute and friends ---- */

static HINSTANCE WINAPI sh_ShellExecuteA(HWND hwnd, LPCSTR op, LPCSTR file, LPCSTR params, LPCSTR dir, INT show)
{
    WARN("ShellExecuteA(%s, \"%s\", \"%s\") ignored", op ? op : "(default)", file ? file : "",
         params ? params : "");
    return (HINSTANCE)(uintptr_t)42;   /* > 32: success */
}
RL_EXPORT("shell32.dll", "ShellExecuteA", sh_ShellExecuteA);

static HINSTANCE WINAPI sh_ShellExecuteW(HWND hwnd, LPCWSTR op, LPCWSTR file, LPCWSTR params, LPCWSTR dir, INT show)
{
    char o[64] = "(default)", f[1024] = "", p[1024] = "";
    if (op)
        rl_w2utf8(op, o, sizeof o);
    if (file)
        rl_w2utf8(file, f, sizeof f);
    if (params)
        rl_w2utf8(params, p, sizeof p);
    WARN("ShellExecuteW(%s, \"%s\", \"%s\") ignored", o, f, p);
    return (HINSTANCE)(uintptr_t)42;
}
RL_EXPORT("shell32.dll", "ShellExecuteW", sh_ShellExecuteW);

static BOOL WINAPI sh_Shell_NotifyIconA(DWORD msg, void *data)
{
    TRACE("Shell_NotifyIconA(%u)", (unsigned)msg);
    return TRUE;
}
RL_EXPORT("shell32.dll", "Shell_NotifyIconA", sh_Shell_NotifyIconA);

static BOOL WINAPI sh_Shell_NotifyIconW(DWORD msg, void *data)
{
    TRACE("Shell_NotifyIconW(%u)", (unsigned)msg);
    return TRUE;
}
RL_EXPORT("shell32.dll", "Shell_NotifyIconW", sh_Shell_NotifyIconW);

static void WINAPI sh_DragAcceptFiles(HWND hwnd, BOOL accept)
{
}
RL_EXPORT("shell32.dll", "DragAcceptFiles", sh_DragAcceptFiles);

static UINT WINAPI sh_DragQueryFileA(HDROP drop, UINT index, LPSTR file, UINT size)
{
    return 0;   /* no drops ever arrive */
}
RL_EXPORT("shell32.dll", "DragQueryFileA", sh_DragQueryFileA);

static UINT WINAPI sh_DragQueryFileW(HDROP drop, UINT index, LPWSTR file, UINT size)
{
    return 0;
}
RL_EXPORT("shell32.dll", "DragQueryFileW", sh_DragQueryFileW);

static void WINAPI sh_DragFinish(HDROP drop)
{
}
RL_EXPORT("shell32.dll", "DragFinish", sh_DragFinish);

/* ---- Special folders ---- */

struct folder {
    int csidl;
    const char *path;   /* Windows path; relative ones are under the .home folder */
    int home;
};

static const struct folder folders[] = {
    { CSIDL_DESKTOP, "Desktop", 1 },
    { CSIDL_DESKTOPDIRECTORY, "Desktop", 1 },
    { CSIDL_PERSONAL, "Documents", 1 },
    { CSIDL_FAVORITES, "Favorites", 1 },
    { CSIDL_MYMUSIC, "Music", 1 },
    { CSIDL_MYVIDEO, "Videos", 1 },
    { CSIDL_MYPICTURES, "Pictures", 1 },
    { CSIDL_TEMPLATES, "AppData\\Roaming\\Microsoft\\Windows\\Templates", 1 },
    { CSIDL_APPDATA, "AppData\\Roaming", 1 },
    { CSIDL_LOCAL_APPDATA, "AppData\\Local", 1 },
    { CSIDL_INTERNET_CACHE, "AppData\\Local\\Microsoft\\Windows\\INetCache", 1 },
    { CSIDL_COMMON_APPDATA, "ProgramData", 1 },
    { CSIDL_COMMON_DOCUMENTS, "Public\\Documents", 1 },
    { CSIDL_PROFILE, "", 1 },
    /* System folders: reported, never created (they are read-only to the game). */
    { CSIDL_WINDOWS, "C:\\windows", 0 },
    { CSIDL_SYSTEM, "C:\\windows\\system32", 0 },
    { CSIDL_FONTS, "C:\\windows\\Fonts", 0 },
    { CSIDL_PROGRAM_FILES, "C:\\Program Files", 0 },
};

static int mkdir_p(const char *host)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", host);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0755) && errno != EEXIST)
                return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) && errno != EEXIST)
        return -1;
    return 0;
}

/* The Windows path (MAX_PATH chars) of a folder; 0, or -1 for an unknown
 * CSIDL. Profile folders are created on demand. */
static int folder_path(int csidl, char *out)
{
    csidl &= ~CSIDL_FLAG_MASK;
    for (size_t i = 0; i < sizeof folders / sizeof folders[0]; i++) {
        const struct folder *f = &folders[i];
        if (f->csidl != csidl)
            continue;
        if (!f->home) {
            snprintf(out, MAX_PATH, "%s", f->path);
            return 0;
        }
        snprintf(out, MAX_PATH, "%s%s%s", MISC_HOME_WIN_A, *f->path ? "\\" : "", f->path);
        char host[1024];
        if (rl_path_to_host_a(out, host, sizeof host) == 0 && mkdir_p(host))
            WARN("cannot create %s: %s", host, strerror(errno));
        return 0;
    }
    return -1;
}

static HRESULT WINAPI sh_SHGetFolderPathA(HWND hwnd, int csidl, HANDLE token, DWORD flags, LPSTR path)
{
    char p[MAX_PATH];
    if (!path)
        return E_INVALIDARG;
    path[0] = 0;
    if (folder_path(csidl, p)) {
        FIXME("SHGetFolderPath: CSIDL 0x%x not supported", csidl);
        return E_INVALIDARG;
    }
    snprintf(path, MAX_PATH, "%s", p);
    return S_OK;
}
RL_EXPORT("shell32.dll", "SHGetFolderPathA", sh_SHGetFolderPathA);

static HRESULT WINAPI sh_SHGetFolderPathW(HWND hwnd, int csidl, HANDLE token, DWORD flags, LPWSTR path)
{
    char p[MAX_PATH];
    if (!path)
        return E_INVALIDARG;
    path[0] = 0;
    if (folder_path(csidl, p)) {
        FIXME("SHGetFolderPath: CSIDL 0x%x not supported", csidl);
        return E_INVALIDARG;
    }
    rl_a2w(p, -1, path, MAX_PATH);
    return S_OK;
}
RL_EXPORT("shell32.dll", "SHGetFolderPathW", sh_SHGetFolderPathW);

static BOOL WINAPI sh_SHGetSpecialFolderPathA(HWND hwnd, LPSTR path, int csidl, BOOL create)
{
    return sh_SHGetFolderPathA(hwnd, csidl, NULL, 0, path) == S_OK;
}
RL_EXPORT("shell32.dll", "SHGetSpecialFolderPathA", sh_SHGetSpecialFolderPathA);

static BOOL WINAPI sh_SHGetSpecialFolderPathW(HWND hwnd, LPWSTR path, int csidl, BOOL create)
{
    return sh_SHGetFolderPathW(hwnd, csidl, NULL, 0, path) == S_OK;
}
RL_EXPORT("shell32.dll", "SHGetSpecialFolderPathW", sh_SHGetSpecialFolderPathW);

/* ---- CommandLineToArgvW ----
 * The array and the strings live in one LocalAlloc block that the caller
 * frees with LocalFree, so allocate through kernel32's LocalAlloc.
 * Splitting rules ported from Wine's shell32 (LGPL): argv[0] ends at the
 * closing quote or the first blank with no escapes; then 2n backslashes
 * before a quote give n and toggle quoting, 2n+1 give n and a literal
 * quote, and runs of quotes inside a quoted argument count modulo 3. */

#define LMEM_FIXED 0
typedef HLOCAL (WINAPI *LocalAlloc_fn)(UINT, SIZE_T);

static void *local_alloc(SIZE_T size)
{
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", "LocalAlloc", 0);
    if (e)
        return ((LocalAlloc_fn)e->addr)(LMEM_FIXED, size);
    return malloc(size);
}

static LPWSTR *WINAPI sh_CommandLineToArgvW(LPCWSTR cmdline, int *numargs)
{
    if (!numargs) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!cmdline || !*cmdline) {
        /* The path of the executable. */
        WCHAR exe[MAX_PATH];
        if (rl_exe_module && rl_exe_module->wpath[0])
            rl_wcsncpy_z(exe, rl_exe_module->wpath, MAX_PATH);
        else
            rl_utf82w(RL_GAME_WROOT_A "\\System\\Rune.exe", exe, MAX_PATH);
        size_t len = rl_wcslen(exe);
        LPWSTR *argv = local_alloc(2 * sizeof(LPWSTR) + (len + 1) * sizeof(WCHAR));
        if (!argv)
            return NULL;
        argv[0] = (LPWSTR)(argv + 2);
        memcpy(argv[0], exe, (len + 1) * sizeof(WCHAR));
        argv[1] = NULL;
        *numargs = 1;
        return argv;
    }

    /* Count the arguments. */
    int argc = 1;
    LPCWSTR s = cmdline;
    if (*s == '"') {
        s++;
        while (*s)
            if (*s++ == '"')
                break;
    } else {
        while (*s && *s != ' ' && *s != '\t')
            s++;
    }
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s)
        argc++;
    int qcount = 0, bcount = 0;
    while (*s) {
        if ((*s == ' ' || *s == '\t') && qcount == 0) {
            while (*s == ' ' || *s == '\t')
                s++;
            if (*s)
                argc++;
            bcount = 0;
        } else if (*s == '\\') {
            bcount++;
            s++;
        } else if (*s == '"') {
            if ((bcount & 1) == 0)
                qcount++;
            s++;
            bcount = 0;
            while (*s == '"') {
                qcount++;
                s++;
            }
            qcount = qcount % 3;
            if (qcount == 2)
                qcount = 0;
        } else {
            bcount = 0;
            s++;
        }
    }

    size_t len = rl_wcslen(cmdline);
    LPWSTR *argv = local_alloc((argc + 1) * sizeof(LPWSTR) + (len + 1) * sizeof(WCHAR));
    if (!argv)
        return NULL;
    LPWSTR d = (LPWSTR)(argv + argc + 1);
    memcpy(d, cmdline, (len + 1) * sizeof(WCHAR));

    /* Split and copy, in place. */
    argv[0] = d;
    argc = 1;
    if (*d == '"') {
        s = d + 1;
        while (*s) {
            if (*s == '"') {
                s++;
                break;
            }
            *d++ = *s++;
        }
    } else {
        while (*d && *d != ' ' && *d != '\t')
            d++;
        s = d;
        if (*s)
            s++;
    }
    *d++ = 0;
    while (*s == ' ' || *s == '\t')
        s++;
    if (!*s) {
        argv[argc] = NULL;
        *numargs = argc;
        return argv;
    }
    argv[argc++] = d;
    qcount = bcount = 0;
    while (*s) {
        if ((*s == ' ' || *s == '\t') && qcount == 0) {
            *d++ = 0;
            bcount = 0;
            do {
                s++;
            } while (*s == ' ' || *s == '\t');
            if (*s)
                argv[argc++] = d;
        } else if (*s == '\\') {
            *d++ = *s++;
            bcount++;
        } else if (*s == '"') {
            if ((bcount & 1) == 0) {
                d -= bcount / 2;
                qcount++;
            } else {
                d = d - bcount / 2 - 1;
                *d++ = '"';
            }
            s++;
            bcount = 0;
            while (*s == '"') {
                if (++qcount == 3) {
                    *d++ = '"';
                    qcount = 0;
                }
                s++;
            }
            if (qcount == 2)
                qcount = 0;
        } else {
            *d++ = *s++;
            bcount = 0;
        }
    }
    *d = 0;
    argv[argc] = NULL;
    *numargs = argc;
    return argv;
}
RL_EXPORT("shell32.dll", "CommandLineToArgvW", sh_CommandLineToArgvW);
