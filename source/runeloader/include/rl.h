/* runeloader internal API: logging, export registry, modules, threads,
 * handles, paths and string helpers shared by every API implementation. */
#pragma once

#include "win32.h"
#include <stdarg.h>

#define RL_NORETURN __attribute__((noreturn))
#define RL_PRINTF(a, b) __attribute__((format(printf, a, b)))

/* ---- Logging ----
 * RL_LOG=error|warn|info|debug|trace (default info). Output goes to stderr. */
enum { RL_LOG_ERROR, RL_LOG_WARN, RL_LOG_INFO, RL_LOG_DEBUG, RL_LOG_TRACE };
extern int rl_log_level;
void rl_log(int level, const char *fmt, ...) RL_PRINTF(2, 3);
RL_NORETURN void rl_fatal(const char *fmt, ...) RL_PRINTF(1, 2);

#define ERR(...)   rl_log(RL_LOG_ERROR, __VA_ARGS__)
#define WARN(...)  rl_log(RL_LOG_WARN, __VA_ARGS__)
#define INFO(...)  rl_log(RL_LOG_INFO, __VA_ARGS__)
#define DEBUG(...) do { if (rl_log_level >= RL_LOG_DEBUG) rl_log(RL_LOG_DEBUG, __VA_ARGS__); } while (0)
#define TRACE(...) do { if (rl_log_level >= RL_LOG_TRACE) rl_log(RL_LOG_TRACE, __VA_ARGS__); } while (0)
/* A partial implementation: logged once per call site. */
#define FIXME(...) do { static int once_; if (!once_) { once_ = 1; rl_log(RL_LOG_WARN, "FIXME " __VA_ARGS__); } } while (0)

/* ---- Export registry ----
 * Every Win32 function runeloader implements registers itself with one of
 * these macros next to its definition. The loader resolves the game's
 * imports against them. dll is the lower-case file name ("kernel32.dll").
 * Functions keep their Windows calling convention: WINAPI (stdcall) for the
 * Win32 API and COM, CDECL for the C runtime, THISCALL for C++ members. */
struct rl_export {
    const char *dll;
    const char *name;   /* NULL for ordinal-only exports */
    void *addr;
    int ordinal;        /* 0 if exported by name only */
    int flags;          /* RL_EXPORT_F_* */
};
#define RL_EXPORT_F_DATA 1   /* addr is a variable, not a function */

#define RL_CAT2_(a, b) a##b
#define RL_CAT_(a, b) RL_CAT2_(a, b)
#define RL_EXPORT_ENTRY_(dll_, name_, addr_, ord_, flags_)                      \
    static const struct rl_export RL_CAT_(rl_export_, __COUNTER__)              \
    __attribute__((used, section("rl_exports"), aligned(4))) =                  \
        { dll_, name_, (void *)(addr_), ord_, flags_ }

#define RL_EXPORT(dll, name, fn)          RL_EXPORT_ENTRY_(dll, name, fn, 0, 0)
#define RL_EXPORT_ORD(dll, ord, name, fn) RL_EXPORT_ENTRY_(dll, name, fn, ord, 0)
#define RL_EXPORT_DATA(dll, name, var)    RL_EXPORT_ENTRY_(dll, name, &(var), 0, RL_EXPORT_F_DATA)

/* Looks up a runeloader export; NULL if not implemented. name may be NULL
 * to look up by ordinal. */
const struct rl_export *rl_builtin_lookup(const char *dll, const char *name, int ordinal);
int rl_builtin_dll_exists(const char *dll);

/* ---- Modules (PE images and built-in DLLs) ---- */
typedef struct rl_module {
    struct rl_module *next;
    char name[64];          /* lower-case base name, e.g. "core.dll" */
    WCHAR wpath[MAX_PATH];  /* Windows path, e.g. C:\Rune\System\Core.dll */
    char upath[1024];       /* host path ("" for built-ins) */
    uint8_t *base;          /* HMODULE */
    uint32_t size;
    int builtin;
    void *entry;            /* DllMain or exe entry point, NULL if none */
    int refcount;
    int attached;           /* DLL_PROCESS_ATTACH delivered */
    int no_thread_calls;    /* DisableThreadLibraryCalls */
    int is_exe;
} rl_module;

#define DLL_PROCESS_DETACH 0
#define DLL_PROCESS_ATTACH 1
#define DLL_THREAD_ATTACH  2
#define DLL_THREAD_DETACH  3

extern rl_module *rl_exe_module;
/* LoadLibrary semantics: name may be a bare DLL name or a Windows/host path.
 * Returns NULL and sets the last error on failure. */
rl_module *rl_module_load(const char *name);
rl_module *rl_module_load_w(LPCWSTR name);
rl_module *rl_module_by_handle(HMODULE h);   /* NULL handle = the exe */
rl_module *rl_module_by_name(const char *name);
rl_module *rl_module_by_addr(const void *addr);
/* GetProcAddress semantics; name may be an ordinal (IS_INTRESOURCE). */
void *rl_module_proc(rl_module *m, const char *name);
int rl_module_free(rl_module *m);
void rl_modules_thread_notify(DWORD reason);  /* DLL_THREAD_ATTACH/DETACH */
/* Loads the game executable and its DLLs (main.c). */
rl_module *rl_load_exe(const char *host_path);
void rl_set_exe_path(const char *host_path);
/* RL_TRACE=1: every call into runeloader goes through a logging thunk. */
extern int rl_trace_calls;
void rl_dump_recent_calls(void);
/* "core.dll+0x1234" for an address, into buf. */
const char *rl_addr_desc(const void *addr, char *buf, size_t size);

/* ---- Threads ---- */
struct rl_thread {
    TEB *teb;
    DWORD tid;
    void *stack_lo, *stack_hi;
    void *user;             /* owned by kernel32's thread code */
};
/* Creates and installs (fs:) a TEB for the calling host thread. */
TEB *rl_thread_attach(void);
void rl_thread_detach(void);
static inline TEB *rl_teb(void)
{
    TEB *t;
    __asm__ volatile("movl %%fs:0x18, %0" : "=r"(t));
    return t;
}
/* True if the calling thread has its own TEB (fs points to it). */
int rl_thread_has_teb(void);
extern PEB *rl_peb;
extern void *rl_main_stack_top;   /* see core_thread.c */
static inline void rl_set_last_error(DWORD e) { rl_teb()->LastErrorValue = e; }
static inline DWORD rl_get_last_error(void) { return rl_teb()->LastErrorValue; }
DWORD rl_errno_to_win32(int err);
/* x87 control word Windows starts threads with (53-bit precision). */
void rl_fpu_init(void);

/* ---- Handles ----
 * Kernel objects (files, threads, events, ...) live in one handle table.
 * Window, GDI and other user32/gdi32 objects use their own tables. */
enum {
    RL_H_ANY = 0, RL_H_FILE, RL_H_FIND, RL_H_THREAD, RL_H_PROCESS, RL_H_EVENT,
    RL_H_MUTEX, RL_H_SEMAPHORE, RL_H_HEAP, RL_H_MAPPING, RL_H_TIMER, RL_H_OTHER,
    RL_H_REGKEY,
};
struct rl_object {
    int type;
    int refcount;
    void (*destroy)(struct rl_object *obj);   /* called at refcount 0 */
};
HANDLE rl_handle_new(struct rl_object *obj);   /* takes one reference */
/* Returns the object with an extra reference, or NULL (sets
 * ERROR_INVALID_HANDLE). Release with rl_object_release. */
struct rl_object *rl_handle_get(HANDLE h, int type);
int rl_handle_close(HANDLE h);
HANDLE rl_handle_dup(HANDLE h);
void rl_object_addref(struct rl_object *obj);
void rl_object_release(struct rl_object *obj);

/* ---- Paths ----
 * The game sees its installation as C:\Rune (the directory holding System,
 * Maps, ...). Other host paths appear on drive Z:, as in Wine. */
extern char rl_game_root[1024];          /* host path of C:\Rune */
#define RL_GAME_WROOT_A "C:\\Rune"
/* Converts a Windows path (absolute, drive-relative or relative to the
 * current directory) to a host path, matching each existing component
 * case-insensitively. Returns 0 on success, -1 if out is too small. */
int rl_path_to_host_w(LPCWSTR win, char *out, size_t size);
int rl_path_to_host_a(LPCSTR win, char *out, size_t size);
/* Host path to Windows path. */
void rl_path_to_win_w(const char *host, WCHAR *out, size_t count);
void rl_path_to_win_a(const char *host, char *out, size_t size);

/* ---- Strings ----
 * WCHAR is UTF-16. The ANSI code page is Windows-1252. */
size_t rl_wcslen(LPCWSTR s);
WCHAR *rl_wcscpy(WCHAR *d, LPCWSTR s);
WCHAR *rl_wcsncpy_z(WCHAR *d, LPCWSTR s, size_t count);   /* always terminates */
int rl_wcscmp(LPCWSTR a, LPCWSTR b);
int rl_wcsicmp(LPCWSTR a, LPCWSTR b);
WCHAR *rl_wcsdup(LPCWSTR s);
/* UTF-16 <-> UTF-8, always terminated; return the output length. */
size_t rl_w2utf8(LPCWSTR w, char *out, size_t size);
size_t rl_utf82w(const char *s, WCHAR *out, size_t count);
char *rl_w2utf8_dup(LPCWSTR w);           /* malloc'd; NULL in, NULL out */
WCHAR *rl_utf82w_dup(const char *s);
/* Windows-1252 <-> UTF-16 */
size_t rl_a2w(LPCSTR a, int alen, WCHAR *out, size_t count);
size_t rl_w2a(LPCWSTR w, int wlen, char *out, size_t size);
WCHAR rl_cp1252_to_wc(unsigned char c);
int rl_wc_to_cp1252(WCHAR w);             /* -1 if unmappable */
WCHAR rl_towupper(WCHAR c);
WCHAR rl_towlower(WCHAR c);

/* ---- Time ---- */
/* 100 ns intervals since 1601-01-01 (FILETIME) from a host timespec. */
ULONGLONG rl_unix_to_filetime(int64_t sec, long nsec);
void rl_filetime_to_unix(ULONGLONG ft, int64_t *sec, long *nsec);

/* ---- Environment (core_env.c) ----
 * The game's environment: case-insensitive names, values UTF-8. Values
 * returned stay valid for the life of the process. */
const char *rl_env_get(const char *name);
int rl_env_set(const char *name, const char *value);   /* NULL removes */
char **rl_env_snapshot(void);          /* "NAME=value" list, NULL-terminated */
void rl_env_snapshot_free(char **list);

/* ---- Process ---- */
extern LPWSTR rl_cmdline_w;   /* full command line, exe path first */
extern LPSTR rl_cmdline_a;
extern int rl_argc;
extern char **rl_argv_host;   /* host argv of the game (after the exe) */
RL_NORETURN void rl_exit_process(UINT code);
/* Called by ExitProcess before the host exit(): flushes logs and lets
 * subsystems (audio, video) shut down. Subsystems register with this. */
void rl_atexit(void (*fn)(void));

/* ---- Exceptions (seh.c) ---- */
/* Raises a Windows exception on the calling thread (RaiseException). */
void rl_raise_exception(EXCEPTION_RECORD *rec, CONTEXT *ctx);
