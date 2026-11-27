/* kernel32 module functions on top of the loader core's rl_module_* API. */
#define _GNU_SOURCE
#include "k32_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define GET_MODULE_HANDLE_EX_FLAG_PIN                0x1
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x2
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS       0x4

static HMODULE handle_of(rl_module *m)
{
    return m ? (HMODULE)m->base : NULL;
}

/* ---- Loading ----
 * LOAD_LIBRARY_AS_DATAFILE and LOAD_WITH_ALTERED_SEARCH_PATH (the only flags
 * the game passes) are satisfied by a plain load. */

static HMODULE load_library(const char *name)
{
    if (!name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    return handle_of(rl_module_load(name));
}

static HMODULE WINAPI k32_LoadLibraryA(LPCSTR name)
{
    return load_library(name);
}
RL_EXPORT("kernel32.dll", "LoadLibraryA", k32_LoadLibraryA);

static HMODULE WINAPI k32_LoadLibraryW(LPCWSTR name)
{
    if (!name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    return handle_of(rl_module_load_w(name));
}
RL_EXPORT("kernel32.dll", "LoadLibraryW", k32_LoadLibraryW);

static HMODULE WINAPI k32_LoadLibraryExA(LPCSTR name, HANDLE file, DWORD flags)
{
    return load_library(name);
}
RL_EXPORT("kernel32.dll", "LoadLibraryExA", k32_LoadLibraryExA);

static HMODULE WINAPI k32_LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags)
{
    return k32_LoadLibraryW(name);
}
RL_EXPORT("kernel32.dll", "LoadLibraryExW", k32_LoadLibraryExW);

static BOOL WINAPI k32_FreeLibrary(HMODULE h)
{
    rl_module *m = h ? rl_module_by_handle(h) : NULL;   /* the core maps NULL to the exe */
    if (!m) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    return rl_module_free(m) ? TRUE : FALSE;
}
RL_EXPORT("kernel32.dll", "FreeLibrary", k32_FreeLibrary);

static LPVOID WINAPI k32_GetProcAddress(HMODULE h, LPCSTR name)
{
    rl_module *m = h ? rl_module_by_handle(h) : NULL;
    if (!m) {
        rl_set_last_error(ERROR_MOD_NOT_FOUND);
        return NULL;
    }
    void *p = NULL;
    if (name)   /* NULL and ordinal 0 are not exports */
        p = rl_module_proc(m, name);
    if (!p)
        rl_set_last_error(ERROR_PROC_NOT_FOUND);
    return p;
}
RL_EXPORT("kernel32.dll", "GetProcAddress", k32_GetProcAddress);

static BOOL WINAPI k32_DisableThreadLibraryCalls(HMODULE h)
{
    rl_module *m = h ? rl_module_by_handle(h) : NULL;
    if (!m) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    m->no_thread_calls = 1;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "DisableThreadLibraryCalls", k32_DisableThreadLibraryCalls);

/* ---- Handles of loaded modules ---- */

/* Every Windows process has kernel32 and ntdll mapped before the first
 * instruction; here built-in DLLs load on first import, so these two are
 * made resident on demand. Other names must not load (GetModuleHandle never
 * does on Windows). */
static int always_resident(const char *name)
{
    const char *base = name;
    for (const char *p = name; *p; p++)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%s", base);
    size_t n = strlen(tmp);
    if (n > 4 && !strcasecmp(tmp + n - 4, ".dll"))
        tmp[n - 4] = 0;
    return !strcasecmp(tmp, "kernel32") || !strcasecmp(tmp, "ntdll");
}

static rl_module *find_module(const char *name)
{
    if (!name)
        return rl_exe_module;
    rl_module *m = rl_module_by_name(name);
    if (!m && always_resident(name))
        m = rl_module_load(name);
    return m;
}

static HMODULE WINAPI k32_GetModuleHandleA(LPCSTR name)
{
    rl_module *m = find_module(name);
    if (!m)
        rl_set_last_error(ERROR_MOD_NOT_FOUND);
    return handle_of(m);
}
RL_EXPORT("kernel32.dll", "GetModuleHandleA", k32_GetModuleHandleA);

static HMODULE WINAPI k32_GetModuleHandleW(LPCWSTR name)
{
    char tmp[1024];
    if (name)
        rl_w2utf8(name, tmp, sizeof tmp);
    return k32_GetModuleHandleA(name ? tmp : NULL);
}
RL_EXPORT("kernel32.dll", "GetModuleHandleW", k32_GetModuleHandleW);

/* Modules never unload (see rl_module_free), so pinning needs nothing; the
 * reference count is still raised for callers that will FreeLibrary. */
static BOOL get_module_handle_ex(DWORD flags, const char *name, const void *addr, HMODULE *out)
{
    if (!out || ((flags & GET_MODULE_HANDLE_EX_FLAG_PIN) && (flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT))) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *out = NULL;
    rl_module *m = (flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) ? rl_module_by_addr(addr) : find_module(name);
    if (!m) {
        rl_set_last_error(ERROR_MOD_NOT_FOUND);
        return FALSE;
    }
    if (!(flags & (GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)) && m->name[0])
        rl_module_load(m->name);
    *out = handle_of(m);
    return TRUE;
}

static BOOL WINAPI k32_GetModuleHandleExA(DWORD flags, LPCSTR name, HMODULE *out)
{
    return get_module_handle_ex(flags, name, name, out);
}
RL_EXPORT("kernel32.dll", "GetModuleHandleExA", k32_GetModuleHandleExA);

static BOOL WINAPI k32_GetModuleHandleExW(DWORD flags, LPCWSTR name, HMODULE *out)
{
    char tmp[1024] = "";
    if (name && !(flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS))
        rl_w2utf8(name, tmp, sizeof tmp);
    return get_module_handle_ex(flags, name && !(flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) ? tmp : NULL, name, out);
}
RL_EXPORT("kernel32.dll", "GetModuleHandleExW", k32_GetModuleHandleExW);

/* ---- GetModuleFileName ---- */

/* The module's Windows path; computed from the host path when the core has
 * not filled it (the exe stub before it loads). */
static int module_path(HMODULE h, WCHAR *out)
{
    rl_module *m = h ? rl_module_by_handle(h) : rl_exe_module;
    if (!m) {
        rl_set_last_error(ERROR_MOD_NOT_FOUND);
        return -1;
    }
    if (m->wpath[0])
        rl_wcsncpy_z(out, m->wpath, MAX_PATH);
    else if (m->upath[0])
        rl_path_to_win_w(m->upath, out, MAX_PATH);
    else
        rl_utf82w(m->name, out, MAX_PATH);
    return 0;
}

/* Windows semantics: nSize is a capacity in characters. A path that does not
 * fit is cut to nSize-1 characters plus the terminator, nSize is returned and
 * ERROR_INSUFFICIENT_BUFFER set; otherwise the length is returned. */
static DWORD WINAPI k32_GetModuleFileNameW(HMODULE h, LPWSTR buf, DWORD size)
{
    WCHAR path[MAX_PATH];
    if (module_path(h, path))
        return 0;
    DWORD len = (DWORD)rl_wcslen(path);
    if (size == 0) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    if (len < size) {
        memcpy(buf, path, (len + 1) * sizeof(WCHAR));
        rl_set_last_error(ERROR_SUCCESS);
        return len;
    }
    memcpy(buf, path, (size - 1) * sizeof(WCHAR));
    buf[size - 1] = 0;
    rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    return size;
}
RL_EXPORT("kernel32.dll", "GetModuleFileNameW", k32_GetModuleFileNameW);

static DWORD WINAPI k32_GetModuleFileNameA(HMODULE h, LPSTR buf, DWORD size)
{
    WCHAR path[MAX_PATH];
    char apath[MAX_PATH + 1];
    if (module_path(h, path))
        return 0;
    rl_w2a(path, -1, apath, sizeof apath);
    DWORD len = (DWORD)strlen(apath);
    if (size == 0) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    if (len < size) {
        memcpy(buf, apath, len + 1);
        rl_set_last_error(ERROR_SUCCESS);
        return len;
    }
    memcpy(buf, apath, size - 1);
    buf[size - 1] = 0;
    rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    return size;
}
RL_EXPORT("kernel32.dll", "GetModuleFileNameA", k32_GetModuleFileNameA);
