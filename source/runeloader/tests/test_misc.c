/* Unit tests for the misc package: advapi32 (registry, user name),
 * shell32, ole32, winmm, wsock32/ws2_32, openal32 and steam_api.
 *
 * Functions are reached through the export registry, as the game reaches
 * them. raw_call() calls the way MSVC code does (arguments pushed right to
 * left, ECX = this, stack only 4-byte aligned) and reports how many
 * argument bytes the callee popped, which checks each calling convention
 * against what the game's call sites expect.
 *
 * Exports another package owns (kernel32 SetEvent/PulseEvent/LocalAlloc,
 * ddraw DirectDrawCreateEx) are faked here, so the test links only the
 * core and the misc files. */
#define _GNU_SOURCE
#include "rl.h"
#include "misc_win.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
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

static void *need(const char *dll, const char *name)
{
    const struct rl_export *e = rl_builtin_lookup(dll, name, 0);
    if (!e) {
        printf("FAIL missing export %s!%s\n", dll, name);
        exit(1);
    }
    return e->addr;
}
#define GET(var, dll, name) (var = (__typeof__(var))need(dll, name))

/* ---- raw_call ---- */

uint32_t raw_call(void *fn, void *self, int nargs, const uint32_t *args, int *popped);
__asm__(".text\n"
        ".globl raw_call\n"
        ".type raw_call, @function\n"
        "raw_call:\n"
        "    pushl %ebp\n"
        "    movl %esp, %ebp\n"
        "    pushl %ebx\n"
        "    pushl %esi\n"
        "    pushl %edi\n"
        "    movl 16(%ebp), %ecx\n"
        "    movl 20(%ebp), %esi\n"
        "    andl $-16, %esp\n"
        "    subl $4, %esp\n"
        "    movl %esp, %ebx\n"
        "1:  testl %ecx, %ecx\n"
        "    jz 2f\n"
        "    decl %ecx\n"
        "    pushl (%esi,%ecx,4)\n"
        "    jmp 1b\n"
        "2:  movl 12(%ebp), %ecx\n"
        "    call *8(%ebp)\n"
        "    movl %esp, %ecx\n"
        "    subl %ebx, %ecx\n"
        "    movl 16(%ebp), %edx\n"
        "    leal (%ecx,%edx,4), %ecx\n"
        "    movl 24(%ebp), %edx\n"
        "    movl %ecx, (%edx)\n"
        "    leal -12(%ebp), %esp\n"
        "    popl %edi\n"
        "    popl %esi\n"
        "    popl %ebx\n"
        "    popl %ebp\n"
        "    ret\n");

static uint32_t f2u(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

/* ---- Fakes for other packages' exports ---- */

static int fake_setevent_calls, fake_pulseevent_calls;
static HANDLE fake_event_last;
static BOOL WINAPI fake_SetEvent(HANDLE h)
{
    __atomic_add_fetch(&fake_setevent_calls, 1, __ATOMIC_SEQ_CST);
    fake_event_last = h;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "SetEvent", fake_SetEvent);
static BOOL WINAPI fake_PulseEvent(HANDLE h)
{
    __atomic_add_fetch(&fake_pulseevent_calls, 1, __ATOMIC_SEQ_CST);
    fake_event_last = h;
    return TRUE;
}
RL_EXPORT("kernel32.dll", "PulseEvent", fake_PulseEvent);

static int fake_localalloc_calls;
static HLOCAL WINAPI fake_LocalAlloc(UINT flags, SIZE_T size)
{
    fake_localalloc_calls++;
    return malloc(size);
}
RL_EXPORT("kernel32.dll", "LocalAlloc", fake_LocalAlloc);

static const IID IID_IDirectDraw7_ = { 0x15e65ec0, 0x3b9c, 0x11d2, { 0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b } };
static const IID IID_IDirectDraw2_ = { 0xb3a6f3e0, 0x2b43, 0x11cf, { 0xa2, 0xde, 0x00, 0xaa, 0x00, 0xb9, 0x33, 0x56 } };
static int fdd_qi, fdd_release, fdd_create_iid_ok;
static IID fdd_last_iid;
static HRESULT WINAPI fdd_QueryInterface(IUnknown *self, REFIID iid, void **out)
{
    fdd_qi++;
    fdd_last_iid = *iid;
    *out = self;
    return S_OK;
}
static ULONG WINAPI fdd_AddRef(IUnknown *self) { return 2; }
static ULONG WINAPI fdd_Release(IUnknown *self)
{
    fdd_release++;
    return 1;
}
static const IUnknownVtbl fdd_vtbl = { fdd_QueryInterface, fdd_AddRef, fdd_Release };
static IUnknown fake_dd = { &fdd_vtbl };
static HRESULT WINAPI fake_DirectDrawCreateEx(GUID *g, void **out, REFIID iid, IUnknown *outer)
{
    fdd_create_iid_ok = !memcmp(iid, &IID_IDirectDraw7_, sizeof *iid) && !g && !outer;
    *out = &fake_dd;
    return S_OK;
}
RL_EXPORT("ddraw.dll", "DirectDrawCreateEx", fake_DirectDrawCreateEx);

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) && errno == EINTR)
        ;
}

/* ---- advapi32 ---- */

typedef LSTATUS (WINAPI *RegOpenKeyExA_t)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
typedef LSTATUS (WINAPI *RegOpenKeyExW_t)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
typedef LSTATUS (WINAPI *RegQueryValueExA_t)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LSTATUS (WINAPI *RegQueryValueExW_t)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LSTATUS (WINAPI *RegCloseKey_t)(HKEY);
typedef LSTATUS (WINAPI *RegCreateKeyExA_t)(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM, void *, PHKEY, LPDWORD);
typedef LSTATUS (WINAPI *RegSetValueExA_t)(HKEY, LPCSTR, DWORD, DWORD, const BYTE *, DWORD);
typedef LSTATUS (WINAPI *RegSetValueExW_t)(HKEY, LPCWSTR, DWORD, DWORD, const BYTE *, DWORD);
typedef LSTATUS (WINAPI *RegEnumKeyExA_t)(HKEY, DWORD, LPSTR, LPDWORD, LPDWORD, LPSTR, LPDWORD, FILETIME *);
typedef LSTATUS (WINAPI *RegEnumKeyExW_t)(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPWSTR, LPDWORD, FILETIME *);
typedef LSTATUS (WINAPI *RegEnumValueA_t)(HKEY, DWORD, LPSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LSTATUS (WINAPI *RegEnumValueW_t)(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LSTATUS (WINAPI *RegDeleteKeyA_t)(HKEY, LPCSTR);
typedef LSTATUS (WINAPI *RegDeleteValueA_t)(HKEY, LPCSTR);
typedef LSTATUS (WINAPI *RegQueryInfoKeyA_t)(HKEY, LPSTR, LPDWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD,
                                            LPDWORD, LPDWORD, LPDWORD, LPDWORD, FILETIME *);
typedef LSTATUS (WINAPI *RegOpenKeyA_t)(HKEY, LPCSTR, PHKEY);
typedef LSTATUS (WINAPI *RegQueryValueA_t)(HKEY, LPCSTR, LPSTR, LONG *);
typedef LSTATUS (WINAPI *RegQueryValueW_t)(HKEY, LPCWSTR, LPWSTR, LONG *);
typedef BOOL (WINAPI *GetUserNameA_t)(LPSTR, LPDWORD);
typedef BOOL (WINAPI *GetUserNameW_t)(LPWSTR, LPDWORD);

static void test_registry(void)
{
    RegOpenKeyExA_t RegOpenKeyExA; RegOpenKeyExW_t RegOpenKeyExW;
    RegQueryValueExA_t RegQueryValueExA; RegQueryValueExW_t RegQueryValueExW;
    RegCloseKey_t RegCloseKey; RegCreateKeyExA_t RegCreateKeyExA;
    RegSetValueExA_t RegSetValueExA; RegSetValueExW_t RegSetValueExW;
    RegEnumKeyExA_t RegEnumKeyExA; RegEnumKeyExW_t RegEnumKeyExW;
    RegEnumValueA_t RegEnumValueA; RegEnumValueW_t RegEnumValueW;
    RegDeleteKeyA_t RegDeleteKeyA; RegDeleteValueA_t RegDeleteValueA;
    RegQueryInfoKeyA_t RegQueryInfoKeyA; RegOpenKeyA_t RegOpenKeyA;
    RegQueryValueA_t RegQueryValueA; RegQueryValueW_t RegQueryValueW;
    GET(RegOpenKeyExA, "advapi32.dll", "RegOpenKeyExA");
    GET(RegOpenKeyExW, "advapi32.dll", "RegOpenKeyExW");
    GET(RegQueryValueExA, "advapi32.dll", "RegQueryValueExA");
    GET(RegQueryValueExW, "advapi32.dll", "RegQueryValueExW");
    GET(RegCloseKey, "advapi32.dll", "RegCloseKey");
    GET(RegCreateKeyExA, "advapi32.dll", "RegCreateKeyExA");
    GET(RegSetValueExA, "advapi32.dll", "RegSetValueExA");
    GET(RegSetValueExW, "advapi32.dll", "RegSetValueExW");
    GET(RegEnumKeyExA, "advapi32.dll", "RegEnumKeyExA");
    GET(RegEnumKeyExW, "advapi32.dll", "RegEnumKeyExW");
    GET(RegEnumValueA, "advapi32.dll", "RegEnumValueA");
    GET(RegEnumValueW, "advapi32.dll", "RegEnumValueW");
    GET(RegDeleteKeyA, "advapi32.dll", "RegDeleteKeyA");
    GET(RegDeleteValueA, "advapi32.dll", "RegDeleteValueA");
    GET(RegQueryInfoKeyA, "advapi32.dll", "RegQueryInfoKeyA");
    GET(RegOpenKeyA, "advapi32.dll", "RegOpenKeyA");
    GET(RegQueryValueA, "advapi32.dll", "RegQueryValueA");
    GET(RegQueryValueW, "advapi32.dll", "RegQueryValueW");
    need("advapi32.dll", "RegCreateKeyExW");
    need("advapi32.dll", "RegDeleteKeyW");
    need("advapi32.dll", "RegDeleteValueW");
    need("advapi32.dll", "RegQueryInfoKeyW");
    need("advapi32.dll", "RegOpenKeyW");

    /* The seeded install keys, case-insensitively. */
    HKEY k = (HKEY)1;
    rl_set_last_error(1234);
    CHECK(RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Human Head Studios\\Installed Apps\\Rune", 0,
                        KEY_READ, &k) == ERROR_SUCCESS);
    CHECK(k && ((uintptr_t)k & 3) == 0);
    DWORD type = 0, size = 0;
    CHECK(RegQueryValueExA(k, "Folder", NULL, &type, NULL, &size) == ERROR_SUCCESS);
    CHECK(type == REG_SZ && size == 8);   /* "C:\Rune" and its terminator */
    char buf[64];
    size = 4;
    memset(buf, 'x', sizeof buf);
    type = 0;
    CHECK(RegQueryValueExA(k, "Folder", NULL, &type, (BYTE *)buf, &size) == ERROR_MORE_DATA);
    CHECK(size == 8 && type == REG_SZ);
    size = 8;
    CHECK(RegQueryValueExA(k, "folder", NULL, NULL, (BYTE *)buf, &size) == ERROR_SUCCESS);
    CHECK(size == 8 && !strcmp(buf, "C:\\Rune"));
    size = sizeof buf;
    CHECK(RegQueryValueExA(k, "VERSION", NULL, NULL, (BYTE *)buf, &size) == ERROR_SUCCESS);
    CHECK(size == 4 && !strcmp(buf, "110"));
    CHECK(RegQueryValueExA(k, "Nope", NULL, NULL, (BYTE *)buf, &size) == ERROR_FILE_NOT_FOUND);
    DWORD dummy = 0;
    CHECK(RegQueryValueExA(k, "Folder", &dummy, NULL, NULL, &size) == ERROR_INVALID_PARAMETER);
    CHECK(RegQueryValueExA(k, "Folder", NULL, NULL, (BYTE *)buf, NULL) == ERROR_INVALID_PARAMETER);
    CHECK(RegCloseKey(k) == ERROR_SUCCESS);
    CHECK(RegCloseKey(k) == ERROR_INVALID_HANDLE);

    k = NULL;
    CHECK(RegOpenKeyExW(HKEY_LOCAL_MACHINE, u"software\\human head studios\\installed apps\\RUNE - HALLS OF VALHALLA",
                        0, KEY_READ, &k) == ERROR_SUCCESS);
    WCHAR wbuf[64];
    size = 0;
    CHECK(RegQueryValueExW(k, u"Version", NULL, &type, NULL, &size) == ERROR_SUCCESS);
    CHECK(type == REG_SZ && size == 16);  /* L"110 HOV" in bytes, with terminator */
    size = 15;
    CHECK(RegQueryValueExW(k, u"Version", NULL, NULL, (BYTE *)wbuf, &size) == ERROR_MORE_DATA && size == 16);
    size = sizeof wbuf;
    CHECK(RegQueryValueExW(k, u"Version", NULL, NULL, (BYTE *)wbuf, &size) == ERROR_SUCCESS);
    CHECK(size == 16 && !rl_wcscmp(wbuf, u"110 HOV"));
    size = sizeof wbuf;
    CHECK(RegQueryValueExW(k, u"Folder", NULL, NULL, (BYTE *)wbuf, &size) == ERROR_SUCCESS);
    CHECK(size == 16 && !rl_wcscmp(wbuf, u"C:\\Rune"));
    RegCloseKey(k);

    /* What Engine.dll looks for, and error cases. */
    k = (HKEY)1;
    CHECK(RegOpenKeyExA(HKEY_LOCAL_MACHINE, "software\\mpath\\mplayer\\main", 0, KEY_READ, &k) == ERROR_FILE_NOT_FOUND);
    CHECK(k == NULL);
    CHECK(RegOpenKeyExA(HKEY_LOCAL_MACHINE, "\\SOFTWARE", 0, KEY_READ, &k) == ERROR_BAD_PATHNAME);
    CHECK(RegOpenKeyExA((HKEY)(uintptr_t)0x1234, "x", 0, KEY_READ, &k) == ERROR_INVALID_HANDLE);
    CHECK(RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE", 0, KEY_READ, NULL) == ERROR_INVALID_PARAMETER);
    CHECK(rl_get_last_error() == 1234);   /* registry calls leave the last error alone */

    /* Creating, writing, enumerating, deleting. */
    HKEY t = NULL, sub = NULL;
    DWORD disp = 0;
    CHECK(RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\RLTest\\Sub", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &sub, &disp) == 0);
    CHECK(disp == REG_CREATED_NEW_KEY);
    CHECK(RegCreateKeyExA(HKEY_CURRENT_USER, "software\\rltest\\SUB", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &t, &disp) == 0);
    CHECK(disp == REG_OPENED_EXISTING_KEY);
    RegCloseKey(t);
    CHECK(RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\RLTest", 0, KEY_ALL_ACCESS, &t) == 0);
    CHECK(RegSetValueExA(t, "Str", 0, REG_SZ, (const BYTE *)"h\xe9llo\x80", 7) == 0);
    DWORD dw = 0xdeadbeef;
    CHECK(RegSetValueExA(t, "Num", 0, REG_DWORD, (const BYTE *)&dw, 4) == 0);
    CHECK(RegSetValueExW(t, u"Wide", 0, REG_SZ, (const BYTE *)u"abc", 8) == 0);
    CHECK(RegSetValueExA(t, NULL, 0, REG_SZ, (const BYTE *)"def", 4) == 0);
    CHECK(RegSetValueExA(t, "Bad", 0, REG_BINARY, NULL, 4) == ERROR_NOACCESS);
    size = sizeof wbuf;
    CHECK(RegQueryValueExW(t, u"Str", NULL, &type, (BYTE *)wbuf, &size) == 0);
    CHECK(size == 14 && wbuf[1] == 0x00e9 && wbuf[5] == 0x20ac && wbuf[6] == 0);
    size = sizeof buf;
    CHECK(RegQueryValueExA(t, "str", NULL, NULL, (BYTE *)buf, &size) == 0);
    CHECK(size == 7 && !strcmp(buf, "h\xe9llo\x80"));
    size = sizeof buf;
    CHECK(RegQueryValueExA(t, "Wide", NULL, &type, (BYTE *)buf, &size) == 0 && size == 4 && !strcmp(buf, "abc"));
    DWORD got = 0;
    size = 4;
    CHECK(RegQueryValueExA(t, "Num", NULL, &type, (BYTE *)&got, &size) == 0 && type == REG_DWORD && got == dw);
    size = 2;
    CHECK(RegQueryValueExA(t, "Num", NULL, NULL, (BYTE *)&got, &size) == ERROR_MORE_DATA && size == 4);
    size = sizeof buf;
    CHECK(RegQueryValueExA(t, "", NULL, NULL, (BYTE *)buf, &size) == 0 && !strcmp(buf, "def"));

    /* Subkeys enumerate in case-insensitive order. */
    HKEY tmp;
    RegCreateKeyExA(t, "b", 0, NULL, 0, 0, NULL, &tmp, NULL); RegCloseKey(tmp);
    RegCreateKeyExA(t, "A", 0, NULL, 0, 0, NULL, &tmp, NULL); RegCloseKey(tmp);
    RegCreateKeyExA(t, "c", 0, NULL, 0, 0, NULL, &tmp, NULL); RegCloseKey(tmp);
    const char *expect[] = { "A", "b", "c", "Sub" };
    for (DWORD i = 0; i < 4; i++) {
        char name[32];
        DWORD nl = sizeof name;
        CHECK(RegEnumKeyExA(t, i, name, &nl, NULL, NULL, NULL, NULL) == 0);
        CHECK(!strcmp(name, expect[i]) && nl == strlen(expect[i]));
    }
    char name[32];
    DWORD nl = sizeof name;
    CHECK(RegEnumKeyExA(t, 4, name, &nl, NULL, NULL, NULL, NULL) == ERROR_NO_MORE_ITEMS);
    nl = 3;
    CHECK(RegEnumKeyExA(t, 3, name, &nl, NULL, NULL, NULL, NULL) == ERROR_MORE_DATA && nl == 3);
    WCHAR wname[32];
    nl = 32;
    CHECK(RegEnumKeyExW(t, 3, wname, &nl, NULL, NULL, NULL, NULL) == 0 && nl == 3 && !rl_wcscmp(wname, u"Sub"));

    /* Values enumerate in creation order. */
    nl = sizeof name;
    size = sizeof buf;
    CHECK(RegEnumValueA(t, 0, name, &nl, NULL, &type, (BYTE *)buf, &size) == 0);
    CHECK(!strcmp(name, "Str") && nl == 3 && type == REG_SZ && size == 7);
    nl = sizeof name;
    size = 2;
    CHECK(RegEnumValueA(t, 1, name, &nl, NULL, &type, (BYTE *)buf, &size) == ERROR_MORE_DATA && size == 4);
    nl = 3;
    size = sizeof buf;
    CHECK(RegEnumValueA(t, 0, name, &nl, NULL, NULL, (BYTE *)buf, &size) == ERROR_MORE_DATA);
    nl = 32;
    size = sizeof wbuf;
    CHECK(RegEnumValueW(t, 2, wname, &nl, NULL, &type, (BYTE *)wbuf, &size) == 0 && size == 8 && !rl_wcscmp(wname, u"Wide"));
    nl = sizeof name;
    CHECK(RegEnumValueA(t, 3, name, &nl, NULL, NULL, NULL, NULL) == 0 && nl == 0 && !name[0]);
    nl = sizeof name;
    CHECK(RegEnumValueA(t, 4, name, &nl, NULL, NULL, NULL, NULL) == ERROR_NO_MORE_ITEMS);

    DWORD nsub = 0, msub = 0, nval = 0, mname = 0, mdata = 0;
    CHECK(RegQueryInfoKeyA(t, NULL, NULL, NULL, &nsub, &msub, NULL, &nval, &mname, &mdata, NULL, NULL) == 0);
    CHECK(nsub == 4 && msub == 3 && nval == 4 && mname == 4 && mdata == 14);

    /* Legacy calls. */
    HKEY same = NULL;
    CHECK(RegOpenKeyA(t, NULL, &same) == 0 && same == t);
    CHECK(RegOpenKeyA(t, "", &same) == 0 && same == t);
    LONG lsize = sizeof buf;
    CHECK(RegQueryValueA(t, NULL, buf, &lsize) == 0 && lsize == 4 && !strcmp(buf, "def"));
    lsize = sizeof buf;
    memset(buf, 'x', 4);
    CHECK(RegQueryValueA(t, "Sub", buf, &lsize) == 0 && lsize == 1 && buf[0] == 0);
    lsize = sizeof wbuf;
    CHECK(RegQueryValueW(t, u"Sub", wbuf, &lsize) == 0 && lsize == 2 && wbuf[0] == 0);
    CHECK(RegQueryValueA(t, "Missing", buf, &lsize) == ERROR_FILE_NOT_FOUND);

    /* Deleting. */
    CHECK(RegDeleteValueA(t, "Num") == 0);
    CHECK(RegDeleteValueA(t, "Num") == ERROR_FILE_NOT_FOUND);
    size = 4;
    CHECK(RegQueryValueExA(t, "Num", NULL, NULL, (BYTE *)&got, &size) == ERROR_FILE_NOT_FOUND);
    HKEY parent;
    CHECK(RegOpenKeyExA(HKEY_CURRENT_USER, "Software", 0, KEY_ALL_ACCESS, &parent) == 0);
    CHECK(RegDeleteKeyA(parent, "RLTest") == ERROR_ACCESS_DENIED);   /* has subkeys */
    CHECK(RegDeleteKeyA(t, "Sub") == 0);
    CHECK(RegOpenKeyExA(t, "Sub", 0, KEY_READ, &tmp) == ERROR_FILE_NOT_FOUND);
    size = sizeof buf;
    CHECK(RegQueryValueExA(sub, "x", NULL, NULL, (BYTE *)buf, &size) == ERROR_KEY_DELETED);
    CHECK(RegCloseKey(sub) == 0);
    CHECK(RegDeleteKeyA(HKEY_LOCAL_MACHINE, "") == ERROR_ACCESS_DENIED);
    RegCloseKey(parent);
    RegCloseKey(t);
    CHECK(RegCloseKey(HKEY_LOCAL_MACHINE) == 0);

    /* HKEY_CLASSES_ROOT is HKLM\Software\Classes; it accepts a leading backslash. */
    CHECK(RegCreateKeyExA(HKEY_CLASSES_ROOT, ".rune", 0, NULL, 0, 0, NULL, &tmp, NULL) == 0);
    RegCloseKey(tmp);
    CHECK(RegOpenKeyExA(HKEY_LOCAL_MACHINE, "Software\\Classes\\.rune", 0, KEY_READ, &tmp) == 0);
    RegCloseKey(tmp);
    CHECK(RegOpenKeyExA(HKEY_CLASSES_ROOT, "\\.rune", 0, KEY_READ, &tmp) == 0);
    RegCloseKey(tmp);

    /* The calling convention: stdcall, 5 arguments for RegOpenKeyExA. */
    int popped = -1;
    uint32_t a[5] = { (uint32_t)(uintptr_t)HKEY_LOCAL_MACHINE, (uint32_t)(uintptr_t)"SOFTWARE", 0, KEY_READ,
                      (uint32_t)(uintptr_t)&tmp };
    CHECK(raw_call((void *)RegOpenKeyExA, NULL, 5, a, &popped) == 0 && popped == 20);
    RegCloseKey(tmp);
}

static void test_username(void)
{
    GetUserNameA_t GetUserNameA;
    GetUserNameW_t GetUserNameW;
    GET(GetUserNameA, "advapi32.dll", "GetUserNameA");
    GET(GetUserNameW, "advapi32.dll", "GetUserNameW");
    char buf[16];
    DWORD size = 3;
    rl_set_last_error(0);
    CHECK(!GetUserNameA(buf, &size) && rl_get_last_error() == ERROR_INSUFFICIENT_BUFFER && size == 7);
    size = 7;
    CHECK(GetUserNameA(buf, &size) && size == 7 && !strcmp(buf, "Player"));
    WCHAR w[16];
    size = 0;
    CHECK(!GetUserNameW(w, &size) && rl_get_last_error() == ERROR_INSUFFICIENT_BUFFER && size == 7);
    size = 256;
    CHECK(GetUserNameW(w, &size) && size == 7 && !rl_wcscmp(w, u"Player"));

    BOOLEAN (WINAPI *RtlGenRandom)(PVOID, ULONG);
    GET(RtlGenRandom, "advapi32.dll", "SystemFunction036");
    BYTE r[32] = { 0 }, zero[32] = { 0 };
    CHECK(RtlGenRandom(r, sizeof r) && memcmp(r, zero, sizeof r));
}

/* ---- shell32 ---- */

static void test_shell(void)
{
    HINSTANCE (WINAPI *ShellExecuteA)(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT);
    HINSTANCE (WINAPI *ShellExecuteW)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
    BOOL (WINAPI *Shell_NotifyIconA)(DWORD, void *);
    HRESULT (WINAPI *SHGetFolderPathA)(HWND, int, HANDLE, DWORD, LPSTR);
    HRESULT (WINAPI *SHGetFolderPathW)(HWND, int, HANDLE, DWORD, LPWSTR);
    BOOL (WINAPI *SHGetSpecialFolderPathW)(HWND, LPWSTR, int, BOOL);
    BOOL (WINAPI *SHGetSpecialFolderPathA)(HWND, LPSTR, int, BOOL);
    LPWSTR *(WINAPI *CommandLineToArgvW)(LPCWSTR, int *);
    void (WINAPI *DragAcceptFiles)(HWND, BOOL);
    GET(ShellExecuteA, "shell32.dll", "ShellExecuteA");
    GET(ShellExecuteW, "shell32.dll", "ShellExecuteW");
    GET(Shell_NotifyIconA, "shell32.dll", "Shell_NotifyIconA");
    GET(SHGetFolderPathA, "shell32.dll", "SHGetFolderPathA");
    GET(SHGetFolderPathW, "shell32.dll", "SHGetFolderPathW");
    GET(SHGetSpecialFolderPathW, "shell32.dll", "SHGetSpecialFolderPathW");
    GET(SHGetSpecialFolderPathA, "shell32.dll", "SHGetSpecialFolderPathA");
    GET(CommandLineToArgvW, "shell32.dll", "CommandLineToArgvW");
    GET(DragAcceptFiles, "shell32.dll", "DragAcceptFiles");

    CHECK((uintptr_t)ShellExecuteA(NULL, "open", "http://www.runegame.com", NULL, NULL, 1) == 42);
    CHECK((uintptr_t)ShellExecuteW(NULL, NULL, u"notepad.exe", u"x.txt", NULL, 1) == 42);
    CHECK(Shell_NotifyIconA(0, NULL) == TRUE);
    DragAcceptFiles(NULL, TRUE);
    int popped = -1;
    uint32_t a6[6] = { 0, 0, (uint32_t)(uintptr_t)"x", 0, 0, 1 };
    CHECK(raw_call((void *)ShellExecuteA, NULL, 6, a6, &popped) == 42 && popped == 24);

    char path[MAX_PATH];
    CHECK(SHGetFolderPathA(NULL, CSIDL_PERSONAL, NULL, 0, path) == S_OK);
    CHECK(!strcmp(path, "C:\\Rune\\System\\.home\\Documents"));
    char host[1100];
    struct stat st;
    snprintf(host, sizeof host, "%s/System/.home/Documents", rl_game_root);
    CHECK(stat(host, &st) == 0 && S_ISDIR(st.st_mode));
    WCHAR wpath[MAX_PATH];
    CHECK(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, wpath) == S_OK);
    CHECK(!rl_wcscmp(wpath, u"C:\\Rune\\System\\.home\\AppData\\Roaming"));
    snprintf(host, sizeof host, "%s/System/.home/AppData/Roaming", rl_game_root);
    CHECK(stat(host, &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(SHGetSpecialFolderPathW(NULL, wpath, CSIDL_LOCAL_APPDATA, TRUE) == TRUE);
    CHECK(!rl_wcscmp(wpath, u"C:\\Rune\\System\\.home\\AppData\\Local"));
    CHECK(SHGetSpecialFolderPathA(NULL, path, CSIDL_PROFILE, FALSE) == TRUE && !strcmp(path, "C:\\Rune\\System\\.home"));
    CHECK(SHGetFolderPathA(NULL, CSIDL_WINDOWS, NULL, 0, path) == S_OK && !strcmp(path, "C:\\windows"));
    CHECK(SHGetFolderPathA(NULL, 0x7f, NULL, 0, path) == E_INVALIDARG);
    CHECK(SHGetSpecialFolderPathW(NULL, wpath, 0x7f, FALSE) == FALSE);

    int n = 0;
    int before = fake_localalloc_calls;
    LPWSTR *argv = CommandLineToArgvW(u"\"C:\\Rune\\System\\Rune.exe\" -log \"a b\" c\\\"d e\\\\\"f g\" h\\\\i \"\"", &n);
    CHECK(argv && n == 7);
    if (argv && n == 7) {
        CHECK(!rl_wcscmp(argv[0], u"C:\\Rune\\System\\Rune.exe"));
        CHECK(!rl_wcscmp(argv[1], u"-log"));
        CHECK(!rl_wcscmp(argv[2], u"a b"));
        CHECK(!rl_wcscmp(argv[3], u"c\"d"));
        CHECK(!rl_wcscmp(argv[4], u"e\\f g"));
        CHECK(!rl_wcscmp(argv[5], u"h\\\\i"));
        CHECK(!rl_wcscmp(argv[6], u""));
        CHECK(argv[7] == NULL);
    }
    CHECK(fake_localalloc_calls == before + 1);
    free(argv);
    argv = CommandLineToArgvW(u"Rune.exe", &n);
    CHECK(argv && n == 1 && !rl_wcscmp(argv[0], u"Rune.exe"));
    free(argv);
    argv = CommandLineToArgvW(u"", &n);
    CHECK(argv && n == 1 && argv[0][0] && !argv[1]);
    free(argv);
    CHECK(CommandLineToArgvW(u"x", NULL) == NULL && rl_get_last_error() == ERROR_INVALID_PARAMETER);
}

/* ---- ole32 ---- */

typedef HRESULT (WINAPI *CoInitialize_t)(LPVOID);
static CoInitialize_t p_CoInitialize;
static void (WINAPI *p_CoUninitialize)(void);

static void *ole_thread(void *arg)
{
    __asm__ volatile("movw %w0, %%fs" ::"r"(0));   /* not the creator's TEB */
    rl_thread_attach();
    HRESULT *r = arg;
    r[0] = p_CoInitialize(NULL);
    r[1] = p_CoInitialize(NULL);
    p_CoUninitialize();
    p_CoUninitialize();
    rl_thread_detach();
    return NULL;
}

static void test_ole(void)
{
    HRESULT (WINAPI *CoInitializeEx)(LPVOID, DWORD);
    HRESULT (WINAPI *CoCreateGuid)(GUID *);
    INT (WINAPI *StringFromGUID2)(REFGUID, LPWSTR, INT);
    HRESULT (WINAPI *CLSIDFromString)(LPCWSTR, CLSID *);
    HRESULT (WINAPI *CoCreateInstance)(REFCLSID, IUnknown *, DWORD, REFIID, void **);
    LPVOID (WINAPI *CoTaskMemAlloc)(SIZE_T);
    LPVOID (WINAPI *CoTaskMemRealloc)(LPVOID, SIZE_T);
    void (WINAPI *CoTaskMemFree)(LPVOID);
    HRESULT (WINAPI *OleInitialize)(LPVOID);
    void (WINAPI *OleUninitialize)(void);
    GET(p_CoInitialize, "ole32.dll", "CoInitialize");
    GET(p_CoUninitialize, "ole32.dll", "CoUninitialize");
    GET(CoInitializeEx, "ole32.dll", "CoInitializeEx");
    GET(CoCreateGuid, "ole32.dll", "CoCreateGuid");
    GET(StringFromGUID2, "ole32.dll", "StringFromGUID2");
    GET(CLSIDFromString, "ole32.dll", "CLSIDFromString");
    GET(CoCreateInstance, "ole32.dll", "CoCreateInstance");
    GET(CoTaskMemAlloc, "ole32.dll", "CoTaskMemAlloc");
    GET(CoTaskMemRealloc, "ole32.dll", "CoTaskMemRealloc");
    GET(CoTaskMemFree, "ole32.dll", "CoTaskMemFree");
    GET(OleInitialize, "ole32.dll", "OleInitialize");
    GET(OleUninitialize, "ole32.dll", "OleUninitialize");

    static const CLSID CLSID_DirectDraw7 = { 0x3c305196, 0x50db, 0x11d3, { 0x9c, 0xfe, 0x00, 0xc0, 0x4f, 0xd9, 0x30, 0xc5 } };
    static const CLSID CLSID_Other = { 0x12345678, 0x1234, 0x1234, { 1, 2, 3, 4, 5, 6, 7, 8 } };
    void *obj = (void *)1;
    CHECK(CoCreateInstance(&CLSID_Other, NULL, 1, &IID_IDirectDraw2_, &obj) == CO_E_NOTINITIALIZED && obj == NULL);

    CHECK(p_CoInitialize(NULL) == S_OK);
    CHECK(p_CoInitialize(NULL) == S_FALSE);
    CHECK(CoInitializeEx(NULL, COINIT_MULTITHREADED) == RPC_E_CHANGED_MODE);
    CHECK(OleInitialize(NULL) == S_FALSE);
    OleUninitialize();
    HRESULT tr[2] = { -1, -1 };
    pthread_t th;
    pthread_create(&th, NULL, ole_thread, tr);
    pthread_join(th, NULL);
    CHECK(tr[0] == S_OK && tr[1] == S_FALSE);   /* apartments are per thread */

    obj = (void *)1;
    CHECK(CoCreateInstance(&CLSID_Other, NULL, 1, &IID_IDirectDraw2_, &obj) == REGDB_E_CLASSNOTREG && obj == NULL);
    CHECK(CoCreateInstance(&CLSID_DirectDraw7, NULL, 1, &IID_IDirectDraw2_, &obj) == S_OK);
    CHECK(obj == &fake_dd && fdd_create_iid_ok && fdd_qi == 1 && fdd_release == 1);
    CHECK(!memcmp(&fdd_last_iid, &IID_IDirectDraw2_, sizeof(IID)));
    CHECK(CoCreateInstance(&CLSID_DirectDraw7, NULL, 1, &IID_IDirectDraw2_, NULL) == E_POINTER);
    p_CoUninitialize();
    p_CoUninitialize();
    CHECK(p_CoInitialize(NULL) == S_OK);
    p_CoUninitialize();

    GUID g1, g2;
    CHECK(CoCreateGuid(&g1) == S_OK && CoCreateGuid(&g2) == S_OK);
    CHECK(memcmp(&g1, &g2, sizeof g1) != 0);
    CHECK((g1.Data3 >> 12) == 4 && (g1.Data4[0] & 0xc0) == 0x80);
    WCHAR s[40];
    CHECK(StringFromGUID2(&CLSID_DirectDraw7, s, 39) == 39);
    CHECK(!rl_wcscmp(s, u"{3C305196-50DB-11D3-9CFE-00C04FD930C5}"));
    CHECK(StringFromGUID2(&g1, s, 38) == 0);
    CHECK(StringFromGUID2(&g1, s, 40) == 39);
    CLSID back;
    CHECK(CLSIDFromString(s, &back) == S_OK && !memcmp(&back, &g1, sizeof back));
    CHECK(CLSIDFromString(u"{3c305196-50db-11d3-9cfe-00c04fd930c5}", &back) == S_OK &&
          !memcmp(&back, &CLSID_DirectDraw7, sizeof back));
    CHECK(CLSIDFromString(u"Some.ProgID", &back) == CO_E_CLASSSTRING);
    CHECK(CLSIDFromString(u"{3c305196-50db-11d3-9cfe-00c04fd930c}", &back) == CO_E_CLASSSTRING);

    char *m = CoTaskMemAlloc(16);
    CHECK(m != NULL);
    strcpy(m, "abc");
    m = CoTaskMemRealloc(m, 4096);
    CHECK(m && !strcmp(m, "abc"));
    CoTaskMemFree(m);
    CoTaskMemFree(NULL);
}

/* ---- winmm ---- */

typedef MMRESULT (WINAPI *timeSetEvent_t)(UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
typedef MMRESULT (WINAPI *timeKillEvent_t)(UINT);
static timeSetEvent_t p_timeSetEvent;
static timeKillEvent_t p_timeKillEvent;
static TEB *main_teb;

struct timer_probe {
    int count;
    int bad_args;
    int no_teb;
    UINT id;
    int kill_at;
    MMRESULT kill_result;
};

static void CALLBACK timer_cb(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2)
{
    struct timer_probe *p = (struct timer_probe *)user;
    if (!rl_thread_has_teb() || rl_teb() == main_teb || rl_teb()->Self != rl_teb())
        p->no_teb++;
    if ((p->id && id != p->id) || msg || dw1 || dw2)
        p->bad_args++;
    int n = __atomic_add_fetch(&p->count, 1, __ATOMIC_SEQ_CST);
    if (p->kill_at && n == p->kill_at)
        p->kill_result = p_timeKillEvent(id);
    rl_set_last_error(77);   /* game code in the callback uses its own TEB */
}

static void test_winmm(void)
{
    DWORD (WINAPI *timeGetTime)(void);
    MMRESULT (WINAPI *timeGetDevCaps)(LPTIMECAPS, UINT);
    MMRESULT (WINAPI *timeBeginPeriod)(UINT);
    MMRESULT (WINAPI *timeEndPeriod)(UINT);
    UINT (WINAPI *joyGetNumDevs)(void);
    MMRESULT (WINAPI *joyGetDevCapsA)(UINT_PTR, void *, UINT);
    MMRESULT (WINAPI *joyGetPosEx)(UINT, void *);
    MMRESULT (WINAPI *waveOutOpen)(HANDLE *, UINT, const void *, DWORD_PTR, DWORD_PTR, DWORD);
    MMRESULT (WINAPI *waveOutWrite)(HANDLE, void *, UINT);
    GET(timeGetTime, "winmm.dll", "timeGetTime");
    GET(timeGetDevCaps, "winmm.dll", "timeGetDevCaps");
    GET(timeBeginPeriod, "winmm.dll", "timeBeginPeriod");
    GET(timeEndPeriod, "winmm.dll", "timeEndPeriod");
    GET(p_timeSetEvent, "winmm.dll", "timeSetEvent");
    GET(p_timeKillEvent, "winmm.dll", "timeKillEvent");
    GET(joyGetNumDevs, "winmm.dll", "joyGetNumDevs");
    GET(joyGetDevCapsA, "winmm.dll", "joyGetDevCapsA");
    GET(joyGetPosEx, "winmm.dll", "joyGetPosEx");
    GET(waveOutOpen, "winmm.dll", "waveOutOpen");
    GET(waveOutWrite, "winmm.dll", "waveOutWrite");
    need("winmm.dll", "waveOutClose");
    need("winmm.dll", "waveOutPrepareHeader");
    need("winmm.dll", "waveOutUnprepareHeader");
    need("winmm.dll", "waveOutReset");
    main_teb = rl_teb();

    DWORD t0 = timeGetTime();
    sleep_ms(50);
    DWORD dt = timeGetTime() - t0;
    CHECK(dt >= 45 && dt < 500);
    TIMECAPS tc;
    CHECK(timeGetDevCaps(&tc, sizeof tc) == TIMERR_NOERROR && tc.wPeriodMin == 1 && tc.wPeriodMax == 1000000);
    CHECK(timeGetDevCaps(&tc, 4) == TIMERR_NOCANDO);
    CHECK(timeBeginPeriod(1) == TIMERR_NOERROR && timeEndPeriod(1) == TIMERR_NOERROR);
    CHECK(timeBeginPeriod(0) == TIMERR_NOCANDO);

    /* Periodic. */
    struct timer_probe per = { 0 };
    rl_set_last_error(5);
    UINT id = p_timeSetEvent(10, 1, timer_cb, (DWORD_PTR)&per, TIME_PERIODIC | TIME_CALLBACK_FUNCTION);
    per.id = id;
    CHECK(id != 0);
    sleep_ms(125);
    CHECK(p_timeKillEvent(id) == TIMERR_NOERROR);
    int after_kill = per.count;
    CHECK(after_kill >= 5 && after_kill <= 16);
    sleep_ms(40);
    CHECK(per.count == after_kill);   /* nothing fires after timeKillEvent returns */
    CHECK(per.bad_args == 0 && per.no_teb == 0);
    CHECK(rl_get_last_error() == 5);
    CHECK(p_timeKillEvent(id) == MMSYSERR_INVALPARAM);

    /* One-shot: fires once and its id goes away. */
    struct timer_probe one = { 0 };
    UINT id2 = p_timeSetEvent(20, 0, timer_cb, (DWORD_PTR)&one, TIME_ONESHOT);
    one.id = id2;
    CHECK(id2 != 0 && id2 != id);
    sleep_ms(100);
    CHECK(one.count == 1 && one.bad_args == 0 && one.no_teb == 0);
    CHECK(p_timeKillEvent(id2) == MMSYSERR_INVALPARAM);

    /* One-shot killed before it fires. */
    struct timer_probe early = { 0 };
    UINT id3 = p_timeSetEvent(200, 0, timer_cb, (DWORD_PTR)&early, TIME_ONESHOT);
    CHECK(p_timeKillEvent(id3) == TIMERR_NOERROR);
    sleep_ms(30);
    CHECK(early.count == 0);

    /* Killed from inside its own callback: no deadlock, no more calls. */
    struct timer_probe self = { .kill_at = 3 };
    UINT id4 = p_timeSetEvent(5, 0, timer_cb, (DWORD_PTR)&self, TIME_PERIODIC);
    self.id = id4;
    sleep_ms(100);
    CHECK(self.count == 3 && self.kill_result == TIMERR_NOERROR);

    /* Event timers signal through kernel32. */
    UINT id5 = p_timeSetEvent(10, 0, (LPTIMECALLBACK)(uintptr_t)0x1238, 0, TIME_PERIODIC | TIME_CALLBACK_EVENT_SET);
    sleep_ms(60);
    CHECK(p_timeKillEvent(id5) == TIMERR_NOERROR);
    CHECK(fake_setevent_calls >= 3 && fake_event_last == (HANDLE)(uintptr_t)0x1238);
    UINT id6 = p_timeSetEvent(10, 0, (LPTIMECALLBACK)(uintptr_t)0x123c, 0, TIME_ONESHOT | TIME_CALLBACK_EVENT_PULSE);
    sleep_ms(60);
    CHECK(id6 && fake_pulseevent_calls == 1 && fake_event_last == (HANDLE)(uintptr_t)0x123c);

    CHECK(p_timeSetEvent(0, 0, timer_cb, 0, TIME_ONESHOT) == 0);

    int popped = -1;
    uint32_t a5[5] = { 1000, 0, (uint32_t)(uintptr_t)timer_cb, (uint32_t)(uintptr_t)&early, TIME_ONESHOT };
    uint32_t tid = raw_call((void *)p_timeSetEvent, NULL, 5, a5, &popped);
    CHECK(tid && popped == 20);
    uint32_t a1[1] = { tid };
    CHECK(raw_call((void *)p_timeKillEvent, NULL, 1, a1, &popped) == 0 && popped == 4);

    CHECK(joyGetNumDevs() == 0);
    BYTE caps[0x194];
    CHECK(joyGetDevCapsA(0, caps, sizeof caps) == MMSYSERR_NODRIVER);
    BYTE info[52];
    CHECK(joyGetPosEx(0, info) == JOYERR_UNPLUGGED);
    HANDLE wo = (HANDLE)1;
    CHECK(waveOutOpen(&wo, 0xffffffffu, NULL, 0, 0, 0) == MMSYSERR_NODRIVER && wo == NULL);
    CHECK(waveOutWrite((HANDLE)1, NULL, 0) == MMSYSERR_INVALHANDLE);
}

/* ---- wsock32 ---- */

typedef int (WINAPI *WSAStartup_t)(WORD, LPWSADATA);
static struct {
    WSAStartup_t WSAStartup;
    int (WINAPI *WSACleanup)(void);
    int (WINAPI *WSAGetLastError)(void);
    SOCKET (WINAPI *socket)(int, int, int);
    int (WINAPI *closesocket)(SOCKET);
    int (WINAPI *bind)(SOCKET, const void *, int);
    int (WINAPI *connect)(SOCKET, const void *, int);
    int (WINAPI *listen)(SOCKET, int);
    SOCKET (WINAPI *accept)(SOCKET, void *, int *);
    int (WINAPI *getsockname)(SOCKET, void *, int *);
    int (WINAPI *getpeername)(SOCKET, void *, int *);
    int (WINAPI *ioctlsocket)(SOCKET, LONG, ULONG *);
    int (WINAPI *setsockopt)(SOCKET, int, int, const char *, int);
    int (WINAPI *getsockopt)(SOCKET, int, int, char *, int *);
    int (WINAPI *recv)(SOCKET, char *, int, int);
    int (WINAPI *recvfrom)(SOCKET, char *, int, int, void *, int *);
    int (WINAPI *send)(SOCKET, const char *, int, int);
    int (WINAPI *sendto)(SOCKET, const char *, int, int, const void *, int);
    int (WINAPI *select)(int, WS_fd_set *, WS_fd_set *, WS_fd_set *, const WS_timeval *);
    int (WINAPI *shutdown)(SOCKET, int);
    int (WINAPI *WSAFDIsSet)(SOCKET, WS_fd_set *);
    WS_hostent *(WINAPI *gethostbyname)(const char *);
    int (WINAPI *gethostname)(char *, int);
    DWORD (WINAPI *inet_addr)(const char *);
    char *(WINAPI *inet_ntoa)(DWORD);
    DWORD (WINAPI *htonl)(DWORD);
    USHORT (WINAPI *htons)(USHORT);
    USHORT (WINAPI *ntohs)(USHORT);
    WS_protoent *(WINAPI *getprotobyname)(const char *);
} ws;

static void *ws_ord(const char *dll, int ord, const char *name)
{
    const struct rl_export *e = rl_builtin_lookup(dll, NULL, ord);
    if (!e || !e->name || strcmp(e->name, name)) {
        printf("FAIL %s ordinal %d is %s, expected %s\n", dll, ord, e && e->name ? e->name : "(none)", name);
        failures++;
        return NULL;
    }
    checks++;
    const struct rl_export *byname = rl_builtin_lookup(dll, name, 0);
    CHECK(byname && byname->addr == e->addr);
    return e->addr;
}

static WS_sockaddr_in loopback(USHORT port)
{
    WS_sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = WS_AF_INET;
    a.sin_port = ws.htons(port);
    a.sin_addr = ws.inet_addr("127.0.0.1");
    return a;
}

static USHORT local_port(SOCKET s)
{
    WS_sockaddr_in a;
    int len = sizeof a;
    if (ws.getsockname(s, &a, &len))
        return 0;
    return ws.ntohs(a.sin_port);
}

static void test_winsock(void)
{
    /* The ordinals IpDrv.dll imports, and the rest of the Winsock 1.1 set. */
    static const struct { int ord; const char *name; } ords[] = {
        { 1, "accept" }, { 2, "bind" }, { 3, "closesocket" }, { 4, "connect" }, { 5, "getpeername" },
        { 6, "getsockname" }, { 7, "getsockopt" }, { 8, "htonl" }, { 9, "htons" }, { 10, "inet_addr" },
        { 11, "inet_ntoa" }, { 12, "ioctlsocket" }, { 13, "listen" }, { 14, "ntohl" }, { 15, "ntohs" },
        { 16, "recv" }, { 17, "recvfrom" }, { 18, "select" }, { 19, "send" }, { 20, "sendto" },
        { 21, "setsockopt" }, { 22, "shutdown" }, { 23, "socket" }, { 51, "gethostbyaddr" },
        { 52, "gethostbyname" }, { 53, "getprotobyname" }, { 54, "getprotobynumber" },
        { 55, "getservbyname" }, { 56, "getservbyport" }, { 57, "gethostname" },
        { 101, "WSAAsyncSelect" }, { 102, "WSAAsyncGetHostByAddr" }, { 103, "WSAAsyncGetHostByName" },
        { 108, "WSACancelAsyncRequest" }, { 111, "WSAGetLastError" }, { 112, "WSASetLastError" },
        { 115, "WSAStartup" }, { 116, "WSACleanup" }, { 151, "__WSAFDIsSet" },
    };
    for (size_t i = 0; i < sizeof ords / sizeof ords[0]; i++) {
        ws_ord("wsock32.dll", ords[i].ord, ords[i].name);
        ws_ord("ws2_32.dll", ords[i].ord, ords[i].name);
    }
    ws.WSAStartup = ws_ord("wsock32.dll", 115, "WSAStartup");
    ws.WSACleanup = ws_ord("wsock32.dll", 116, "WSACleanup");
    ws.WSAGetLastError = ws_ord("wsock32.dll", 111, "WSAGetLastError");
    ws.socket = ws_ord("wsock32.dll", 23, "socket");
    ws.closesocket = ws_ord("wsock32.dll", 3, "closesocket");
    ws.bind = ws_ord("wsock32.dll", 2, "bind");
    ws.connect = ws_ord("wsock32.dll", 4, "connect");
    ws.listen = ws_ord("wsock32.dll", 13, "listen");
    ws.accept = ws_ord("wsock32.dll", 1, "accept");
    ws.getsockname = ws_ord("wsock32.dll", 6, "getsockname");
    ws.getpeername = ws_ord("wsock32.dll", 5, "getpeername");
    ws.ioctlsocket = ws_ord("wsock32.dll", 12, "ioctlsocket");
    ws.setsockopt = ws_ord("wsock32.dll", 21, "setsockopt");
    ws.getsockopt = ws_ord("wsock32.dll", 7, "getsockopt");
    ws.recv = ws_ord("wsock32.dll", 16, "recv");
    ws.recvfrom = ws_ord("wsock32.dll", 17, "recvfrom");
    ws.send = ws_ord("wsock32.dll", 19, "send");
    ws.sendto = ws_ord("wsock32.dll", 20, "sendto");
    ws.select = ws_ord("wsock32.dll", 18, "select");
    ws.shutdown = ws_ord("wsock32.dll", 22, "shutdown");
    ws.WSAFDIsSet = ws_ord("wsock32.dll", 151, "__WSAFDIsSet");
    ws.gethostbyname = ws_ord("wsock32.dll", 52, "gethostbyname");
    ws.gethostname = ws_ord("wsock32.dll", 57, "gethostname");
    ws.inet_addr = ws_ord("wsock32.dll", 10, "inet_addr");
    ws.inet_ntoa = ws_ord("wsock32.dll", 11, "inet_ntoa");
    ws.htonl = ws_ord("wsock32.dll", 8, "htonl");
    ws.htons = ws_ord("wsock32.dll", 9, "htons");
    ws.ntohs = ws_ord("wsock32.dll", 15, "ntohs");
    ws.getprotobyname = ws_ord("wsock32.dll", 53, "getprotobyname");
    if (failures)
        return;

    /* Before WSAStartup. */
    CHECK(ws.socket(WS_AF_INET, 2, 17) == INVALID_SOCKET && ws.WSAGetLastError() == WSANOTINITIALISED);
    WSADATA wd;
    memset(&wd, 0xcc, sizeof wd);
    CHECK(ws.WSAStartup(0x0000, &wd) == WSAVERNOTSUPPORTED);
    int popped = -1;
    uint32_t sa[2] = { 0x0101, (uint32_t)(uintptr_t)&wd };
    CHECK(raw_call((void *)ws.WSAStartup, NULL, 2, sa, &popped) == 0 && popped == 8);
    CHECK(wd.wVersion == 0x0101 && wd.wHighVersion == 0x0202);
    CHECK(wd.iMaxSockets == 32767 && wd.iMaxUdpDg == 65467);
    CHECK(!strcmp(wd.szSystemStatus, "Running"));
    /* The offsets IpDrv reads. */
    CHECK(*(USHORT *)((BYTE *)&wd + 390) == 32767 && *(USHORT *)((BYTE *)&wd + 392) == 65467);

    CHECK(ws.htons(0x1234) == 0x3412 && ws.htonl(0x12345678) == 0x78563412 && ws.ntohs(0x3412) == 0x1234);
    CHECK(ws.inet_addr("1.2.3.4") == 0x04030201 && ws.inet_addr("bogus") == 0xffffffffu);
    CHECK(!strcmp(ws.inet_ntoa(0x0100007f), "127.0.0.1"));
    uint32_t hs[1] = { 0xabcd1234 };
    CHECK((raw_call((void *)ws.htons, NULL, 1, hs, &popped) & 0xffff) == 0x3412 && popped == 4);

    /* UDP over loopback. */
    SOCKET a = ws.socket(WS_AF_INET, 2, 17), b = ws.socket(WS_AF_INET, 2, 17);
    CHECK(a != INVALID_SOCKET && b != INVALID_SOCKET && a != b);
    int one = 1;
    CHECK(ws.setsockopt(a, WS_SOL_SOCKET, WS_SO_REUSEADDR, (const char *)&one, 4) == 0);
    CHECK(ws.setsockopt(a, WS_SOL_SOCKET, WS_SO_BROADCAST, (const char *)&one, 4) == 0);
    WS_sockaddr_in addr = loopback(0);
    CHECK(ws.bind(a, &addr, sizeof addr) == 0);
    USHORT pa = local_port(a);
    CHECK(pa != 0);
    WS_sockaddr_in unbound;
    int ulen = sizeof unbound;
    CHECK(ws.getsockname(b, &unbound, &ulen) == SOCKET_ERROR && ws.WSAGetLastError() == WSAEINVAL);
    WS_sockaddr_in to = loopback(pa);
    CHECK(ws.sendto(b, "hello", 5, 0, &to, sizeof to) == 5);
    USHORT pb = local_port(b);
    char buf[256];
    WS_sockaddr_in from;
    int fromlen = sizeof from;
    sleep_ms(10);
    ULONG avail = 0;
    CHECK(ws.ioctlsocket(a, WS_FIONREAD, &avail) == 0 && avail == 5);
    CHECK(ws.recvfrom(a, buf, sizeof buf, 0, &from, &fromlen) == 5 && !memcmp(buf, "hello", 5));
    CHECK(fromlen == 16 && from.sin_family == WS_AF_INET && ws.ntohs(from.sin_port) == pb &&
          from.sin_addr == ws.inet_addr("127.0.0.1"));

    /* Non-blocking: nothing queued is WSAEWOULDBLOCK, in the last error too. */
    ULONG nb = 1;
    CHECK(ws.ioctlsocket(a, WS_FIONBIO, &nb) == 0);
    rl_set_last_error(0);
    CHECK(ws.recvfrom(a, buf, sizeof buf, 0, &from, &fromlen) == SOCKET_ERROR);
    CHECK(ws.WSAGetLastError() == WSAEWOULDBLOCK && rl_get_last_error() == WSAEWOULDBLOCK);

    /* An oversized datagram fails with WSAEMSGSIZE and leaves the start in the buffer. */
    char big[100];
    for (int i = 0; i < 100; i++)
        big[i] = (char)i;
    CHECK(ws.sendto(b, big, 100, 0, &to, sizeof to) == 100);
    sleep_ms(10);
    memset(buf, 0, sizeof buf);
    CHECK(ws.recv(a, buf, 10, 0) == SOCKET_ERROR && ws.WSAGetLastError() == WSAEMSGSIZE);
    CHECK(!memcmp(buf, big, 10));

    /* select with Windows fd_sets. */
    WS_fd_set rs = { 1, { a } }, wsets = { 1, { b } };
    WS_timeval tv0 = { 0, 0 };
    CHECK(ws.select(0, &rs, NULL, NULL, &tv0) == 0 && rs.fd_count == 0);
    CHECK(ws.sendto(b, "x", 1, 0, &to, sizeof to) == 1);
    rs.fd_count = 1;
    rs.fd_array[0] = a;
    WS_timeval tv = { 1, 0 };
    CHECK(ws.select((int)a + 1, &rs, &wsets, NULL, &tv) == 2);
    CHECK(rs.fd_count == 1 && rs.fd_array[0] == a && ws.WSAFDIsSet(a, &rs));
    CHECK(wsets.fd_count == 1 && ws.WSAFDIsSet(b, &wsets) && !ws.WSAFDIsSet(a, &wsets));
    uint32_t sel[5] = { 0, (uint32_t)(uintptr_t)&rs, 0, 0, (uint32_t)(uintptr_t)&tv0 };
    rs.fd_count = 1;
    CHECK(raw_call((void *)ws.select, NULL, 5, sel, &popped) == 1 && popped == 20);
    CHECK(ws.recv(a, buf, sizeof buf, 0) == 1);
    CHECK(ws.select(0, NULL, NULL, NULL, &tv0) == SOCKET_ERROR && ws.WSAGetLastError() == WSAEINVAL);
    WS_fd_set bad = { 1, { (SOCKET)0x12345 } };
    CHECK(ws.select(0, &bad, NULL, NULL, &tv0) == SOCKET_ERROR && ws.WSAGetLastError() == WSAENOTSOCK);
    rs.fd_count = 1;
    rs.fd_array[0] = a;
    DWORD t0 = (DWORD)time(NULL);
    WS_timeval tv150 = { 0, 150000 };
    struct timespec ts0, ts1;
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    CHECK(ws.select(0, &rs, NULL, NULL, &tv150) == 0);
    clock_gettime(CLOCK_MONOTONIC, &ts1);
    long waited = (ts1.tv_sec - ts0.tv_sec) * 1000 + (ts1.tv_nsec - ts0.tv_nsec) / 1000000;
    CHECK(waited >= 140 && waited < 1000);
    (void)t0;

    /* Options: Windows numbers, linger with 16-bit fields, real buffer sizes. */
    int sz = 0x20000, got = 0, gl = 4;
    CHECK(ws.setsockopt(a, WS_SOL_SOCKET, WS_SO_RCVBUF, (const char *)&sz, 4) == 0);
    CHECK(ws.getsockopt(a, WS_SOL_SOCKET, WS_SO_RCVBUF, (char *)&got, &gl) == 0 && gl == 4 && got == sz);
    gl = 4;
    CHECK(ws.getsockopt(a, WS_SOL_SOCKET, WS_SO_TYPE, (char *)&got, &gl) == 0 && got == 2);
    gl = 4;
    CHECK(ws.getsockopt(a, WS_SOL_SOCKET, WS_SO_REUSEADDR, (char *)&got, &gl) == 0 && got != 0);
    gl = 4;
    CHECK(ws.getsockopt(a, WS_SOL_SOCKET, WS_SO_ERROR, (char *)&got, &gl) == 0 && got == 0);
    CHECK(ws.getsockopt(a, 0x1234, 1, (char *)&got, &gl) == SOCKET_ERROR && ws.WSAGetLastError() == WSAEINVAL);
    CHECK(ws.getsockopt(a, WS_SOL_SOCKET, 0x7777, (char *)&got, &gl) == SOCKET_ERROR &&
          ws.WSAGetLastError() == WSAENOPROTOOPT);
    int ttl = 9;
    CHECK(ws.setsockopt(a, WS_IPPROTO_IP, WS1_IP_TTL, (const char *)&ttl, 4) == 0);
    gl = 4;
    CHECK(ws.getsockopt(a, WS_IPPROTO_IP, WS1_IP_TTL, (char *)&got, &gl) == 0 && got == 9);
    int (WINAPI *ws2_getsockopt)(SOCKET, int, int, char *, int *) = ws_ord("ws2_32.dll", 7, "getsockopt");
    gl = 4;
    CHECK(ws2_getsockopt && ws2_getsockopt(a, WS_IPPROTO_IP, WS2_IP_TTL, (char *)&got, &gl) == 0 && got == 9);

    CHECK(ws.closesocket(a) == 0 && ws.closesocket(b) == 0);
    CHECK(ws.closesocket(a) == SOCKET_ERROR && ws.WSAGetLastError() == WSAENOTSOCK);
    CHECK(ws.recv(a, buf, 1, 0) == SOCKET_ERROR && ws.WSAGetLastError() == WSAENOTSOCK);

    /* TCP: non-blocking connect, accept inherits non-blocking, data, close. */
    SOCKET l = ws.socket(WS_AF_INET, 1, 6);
    addr = loopback(0);
    CHECK(ws.bind(l, &addr, sizeof addr) == 0 && ws.listen(l, 5) == 0);
    CHECK(ws.ioctlsocket(l, WS_FIONBIO, &nb) == 0);
    USHORT pl = local_port(l);
    SOCKET c = ws.socket(WS_AF_INET, 1, 6);
    CHECK(ws.ioctlsocket(c, WS_FIONBIO, &nb) == 0);
    WS_sockaddr_in la = loopback(pl);
    int r = ws.connect(c, &la, sizeof la);
    CHECK(r == 0 || (r == SOCKET_ERROR && ws.WSAGetLastError() == WSAEWOULDBLOCK));
    WS_fd_set wr = { 1, { c } }, ex = { 1, { c } };
    CHECK(ws.select(0, NULL, &wr, &ex, &tv) == 1 && wr.fd_count == 1 && ex.fd_count == 0);
    WS_fd_set lr = { 1, { l } };
    CHECK(ws.select(0, &lr, NULL, NULL, &tv) == 1);
    WS_sockaddr_in peer;
    int plen = sizeof peer;
    SOCKET s = ws.accept(l, &peer, &plen);
    CHECK(s != INVALID_SOCKET && plen == 16 && ws.ntohs(peer.sin_port) == local_port(c));
    CHECK(ws.recv(s, buf, sizeof buf, 0) == SOCKET_ERROR && ws.WSAGetLastError() == WSAEWOULDBLOCK);
    CHECK(ws.send(c, "ping", 4, 0) == 4);
    WS_fd_set sr = { 1, { s } };
    CHECK(ws.select(0, &sr, NULL, NULL, &tv) == 1);
    CHECK(ws.recv(s, buf, sizeof buf, 0) == 4 && !memcmp(buf, "ping", 4));
    plen = sizeof peer;
    CHECK(ws.getpeername(c, &peer, &plen) == 0 && ws.ntohs(peer.sin_port) == pl);
    WS_linger lg = { 1, 0 };
    CHECK(ws.setsockopt(c, WS_SOL_SOCKET, WS_SO_LINGER, (const char *)&lg, sizeof lg) == 0);
    WS_linger lg2 = { 7, 7 };
    gl = sizeof lg2;
    CHECK(ws.getsockopt(c, WS_SOL_SOCKET, WS_SO_LINGER, (char *)&lg2, &gl) == 0 && gl == 4 &&
          lg2.l_onoff == 1 && lg2.l_linger == 0);
    CHECK(ws.setsockopt(c, WS_IPPROTO_TCP, WS_TCP_NODELAY, (const char *)&one, 4) == 0);
    CHECK(ws.shutdown(c, 1) == 0);
    CHECK(ws.select(0, &sr, NULL, NULL, &tv) == 1);
    CHECK(ws.recv(s, buf, sizeof buf, 0) == 0);   /* orderly close */
    CHECK(ws.send(c, "x", 1, 0) == SOCKET_ERROR && ws.WSAGetLastError() == WSAESHUTDOWN);   /* no SIGPIPE */
    ws.closesocket(s);
    ws.closesocket(c);

    /* A refused non-blocking connect shows in exceptfds only. */
    ws.closesocket(l);
    c = ws.socket(WS_AF_INET, 1, 6);
    ws.ioctlsocket(c, WS_FIONBIO, &nb);
    r = ws.connect(c, &la, sizeof la);
    if (r == SOCKET_ERROR && ws.WSAGetLastError() == WSAEWOULDBLOCK) {
        wr.fd_count = 1;
        wr.fd_array[0] = c;
        ex.fd_count = 1;
        ex.fd_array[0] = c;
        CHECK(ws.select(0, NULL, &wr, &ex, &tv) == 1 && wr.fd_count == 0 && ex.fd_count == 1);
        gl = 4;
        CHECK(ws.getsockopt(c, WS_SOL_SOCKET, WS_SO_ERROR, (char *)&got, &gl) == 0 && got == WSAECONNREFUSED);
    } else {
        CHECK(r == SOCKET_ERROR && ws.WSAGetLastError() == WSAECONNREFUSED);
    }
    ws.closesocket(c);

    /* Name lookups: Windows hostent layout with 16-bit fields. */
    WS_hostent *he = ws.gethostbyname("localhost");
    CHECK(he != NULL);
    if (he) {
        CHECK(*(SHORT *)((BYTE *)he + 8) == WS_AF_INET && *(SHORT *)((BYTE *)he + 10) == 4);
        char **list = *(char ***)((BYTE *)he + 12);
        CHECK(list && list[0] && *(DWORD *)list[0] == ws.inet_addr("127.0.0.1"));
        CHECK(he->h_name && he->h_name[0]);
    }
    char hostname[256];
    CHECK(ws.gethostname(hostname, sizeof hostname) == 0 && hostname[0]);
    CHECK(ws.gethostname(hostname, 1) == SOCKET_ERROR && ws.WSAGetLastError() == WSAEFAULT);
    ws.gethostname(hostname, sizeof hostname);
    he = ws.gethostbyname(hostname);
    CHECK(he && he->h_addrtype == WS_AF_INET && he->h_length == 4 && he->h_addr_list[0]);
    if (he)
        printf("local host %s resolves to %s\n", hostname, ws.inet_ntoa(*(DWORD *)he->h_addr_list[0]));
    he = ws.gethostbyname("does-not-exist.invalid");
    int herr = ws.WSAGetLastError();
    CHECK(he == NULL && (herr == WSAHOST_NOT_FOUND || herr == WSANO_DATA || herr == WSATRY_AGAIN));
    WS_protoent *pe = ws.getprotobyname("udp");
    if (pe)
        CHECK(pe->p_proto == 17);

    CHECK(ws.WSACleanup() == 0);
    CHECK(ws.WSACleanup() == SOCKET_ERROR && ws.WSAGetLastError() == WSANOTINITIALISED);
}

/* ---- openal32 ---- */

static void test_openal(void)
{
    ALCdevice *(CDECL *alcOpenDevice)(const ALCchar *);
    ALCboolean (CDECL *alcCloseDevice)(ALCdevice *);
    ALCcontext *(CDECL *alcCreateContext)(ALCdevice *, const ALCint *);
    ALCboolean (CDECL *alcMakeContextCurrent)(ALCcontext *);
    void (CDECL *alcDestroyContext)(ALCcontext *);
    void (CDECL *alGenBuffers)(ALsizei, ALuint *);
    void (CDECL *alDeleteBuffers)(ALsizei, const ALuint *);
    void (CDECL *alGenSources)(ALsizei, ALuint *);
    void (CDECL *alDeleteSources)(ALsizei, const ALuint *);
    void (CDECL *alBufferData)(ALuint, ALenum, const ALvoid *, ALsizei, ALsizei);
    void (CDECL *alSourceQueueBuffers)(ALuint, ALsizei, const ALuint *);
    void (CDECL *alSourceUnqueueBuffers)(ALuint, ALsizei, ALuint *);
    void (CDECL *alSourcePlay)(ALuint);
    void (CDECL *alSourceStop)(ALuint);
    void (CDECL *alGetSourcei)(ALuint, ALenum, ALint *);
    void (CDECL *alGetSourcef)(ALuint, ALenum, ALfloat *);
    void (CDECL *alListenerfv)(ALenum, const ALfloat *);
    ALenum (CDECL *alGetError)(void);
    ALboolean (CDECL *alIsExtensionPresent)(const ALchar *);
    void *(CDECL *alGetProcAddress)(const ALchar *);
    const ALchar *(CDECL *alGetString)(ALenum);
    GET(alcOpenDevice, "openal32.dll", "alcOpenDevice");
    GET(alcCloseDevice, "openal32.dll", "alcCloseDevice");
    GET(alcCreateContext, "openal32.dll", "alcCreateContext");
    GET(alcMakeContextCurrent, "openal32.dll", "alcMakeContextCurrent");
    GET(alcDestroyContext, "openal32.dll", "alcDestroyContext");
    GET(alGenBuffers, "openal32.dll", "alGenBuffers");
    GET(alDeleteBuffers, "openal32.dll", "alDeleteBuffers");
    GET(alGenSources, "openal32.dll", "alGenSources");
    GET(alDeleteSources, "openal32.dll", "alDeleteSources");
    GET(alBufferData, "openal32.dll", "alBufferData");
    GET(alSourceQueueBuffers, "openal32.dll", "alSourceQueueBuffers");
    GET(alSourceUnqueueBuffers, "openal32.dll", "alSourceUnqueueBuffers");
    GET(alSourcePlay, "openal32.dll", "alSourcePlay");
    GET(alSourceStop, "openal32.dll", "alSourceStop");
    GET(alGetSourcei, "openal32.dll", "alGetSourcei");
    GET(alGetSourcef, "openal32.dll", "alGetSourcef");
    GET(alListenerfv, "openal32.dll", "alListenerfv");
    GET(alGetError, "openal32.dll", "alGetError");
    GET(alIsExtensionPresent, "openal32.dll", "alIsExtensionPresent");
    GET(alGetProcAddress, "openal32.dll", "alGetProcAddress");
    GET(alGetString, "openal32.dll", "alGetString");

    /* Every function ALAudio.dll imports, plus the 1.1 extras asked for. */
    static const char *const names[] = {
        "alBufferData", "alDeleteBuffers", "alDeleteSources", "alDistanceModel", "alDopplerFactor",
        "alGenBuffers", "alGenSources", "alGetError", "alGetSourcef", "alGetSourcei", "alListenerfv",
        "alSourcePause", "alSourcePlay", "alSourceQueueBuffers", "alSourceRewind", "alSourceStop",
        "alSourceUnqueueBuffers", "alSourcef", "alSourcefv", "alSourcei", "alcCloseDevice",
        "alcCreateContext", "alcDestroyContext", "alcMakeContextCurrent", "alcOpenDevice",
        "alGetProcAddress", "alcGetProcAddress", "alIsExtensionPresent", "alcIsExtensionPresent",
        "alGetString", "alcGetString", "alcGetIntegerv", "alcGetError", "alGetEnumValue",
        "alListenerf", "alListener3f", "alListeneri", "alSource3f", "alGetSourcefv", "alGetListenerf",
        "alGetListenerfv", "alIsSource", "alIsBuffer", "alSpeedOfSound", "alDopplerVelocity",
        "alcGetContextsDevice", "alcGetCurrentContext", "alcProcessContext", "alcSuspendContext",
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        CHECK(alGetProcAddress(names[i]) == rl_builtin_lookup("openal32.dll", names[i], 0)->addr);
    CHECK(alGetProcAddress("alGenEffects") == NULL);
    CHECK(alGetProcAddress("EAXSet") == NULL);

    ALCdevice *dev = alcOpenDevice("DirectSound3D");
    CHECK(dev != NULL);
    if (!dev)
        return;
    ALCint attrs[] = { ALC_FREQUENCY, 44100, 0 };
    ALCcontext *ctx = alcCreateContext(dev, attrs);
    CHECK(ctx != NULL);
    CHECK(alcMakeContextCurrent(ctx) == ALC_TRUE);
    CHECK(alIsExtensionPresent("EAX2.0") == AL_FALSE && alIsExtensionPresent("EAX") == AL_FALSE);
    const char *ext = alGetString(AL_EXTENSIONS);
    CHECK(ext && !strstr(ext, "EAX") && !strstr(ext, "EFX"));
    printf("AL_EXTENSIONS offered: %s\n", ext ? ext : "(null)");

    ALuint bufs[2], src;
    alGenBuffers(2, bufs);
    static short silence[4410];
    alBufferData(bufs[0], AL_FORMAT_MONO16, silence, sizeof silence, 44100);
    alBufferData(bufs[1], AL_FORMAT_MONO16, silence, sizeof silence, 44100);
    alGenSources(1, &src);
    ALfloat ori[6] = { 0, 0, -1, 0, 1, 0 };
    alListenerfv(AL_ORIENTATION, ori);
    /* alSourcef the way ALAudio calls it: cdecl, caller pops. */
    int popped = -1;
    uint32_t sf[3] = { src, AL_GAIN, f2u(0.5f) };
    raw_call(rl_builtin_lookup("openal32.dll", "alSourcef", 0)->addr, NULL, 3, sf, &popped);
    CHECK(popped == 0);
    ALfloat gain = 0;
    alGetSourcef(src, AL_GAIN, &gain);
    CHECK(gain == 0.5f);
    alSourceQueueBuffers(src, 2, bufs);
    alSourcePlay(src);
    ALint state = 0, queued = 0;
    alGetSourcei(src, AL_SOURCE_STATE, &state);
    alGetSourcei(src, AL_BUFFERS_QUEUED, &queued);
    CHECK(state == AL_PLAYING && queued == 2);
    CHECK(alGetError() == AL_NO_ERROR);
    alSourceStop(src);
    ALint processed = 0;
    alGetSourcei(src, AL_BUFFERS_PROCESSED, &processed);
    CHECK(processed == 2);
    ALuint out[2];
    alSourceUnqueueBuffers(src, 2, out);
    CHECK(alGetError() == AL_NO_ERROR);
    alDeleteSources(1, &src);
    alDeleteBuffers(2, bufs);
    CHECK(alGetError() == AL_NO_ERROR);
    alcMakeContextCurrent(NULL);
    alcDestroyContext(ctx);
    CHECK(alcCloseDevice(dev) == ALC_TRUE);
}

/* ---- steam_api ---- */

static void *vslot(void *obj, int slot)
{
    return (*(void ***)obj)[slot];
}

static uint32_t vcall(void *obj, int slot, int nargs, const uint32_t *args, int *popped)
{
    return raw_call(vslot(obj, slot), obj, nargs, args, popped);
}

static void CDECL warning_hook(int sev, const char *msg)
{
}

static void test_steam(void)
{
    static const char *const flat[] = {
        "SteamAPI_Init", "SteamAPI_IsSteamRunning", "SteamAPI_RegisterCallback",
        "SteamAPI_RestartAppIfNecessary", "SteamAPI_RunCallbacks", "SteamAPI_SetMiniDumpComment",
        "SteamAPI_Shutdown", "SteamAPI_UnregisterCallback", "SteamAPI_WriteMiniDump", "SteamApps",
        "SteamClient", "SteamUser", "SteamUserStats", "SteamUtils",
    };
    for (size_t i = 0; i < sizeof flat / sizeof flat[0]; i++)
        need("steam_api.dll", flat[i]);
    int popped = -1;
    uint32_t app[1] = { RUNE_STEAM_APPID };
    CHECK((raw_call(need("steam_api.dll", "SteamAPI_RestartAppIfNecessary"), NULL, 1, app, &popped) & 0xff) == 0);
    CHECK(popped == 0);
    CHECK((raw_call(need("steam_api.dll", "SteamAPI_Init"), NULL, 0, NULL, &popped) & 0xff) == 1 && popped == 0);
    CHECK((raw_call(need("steam_api.dll", "SteamAPI_IsSteamRunning"), NULL, 0, NULL, &popped) & 0xff) == 1);

    void *client = (void *)(uintptr_t)raw_call(need("steam_api.dll", "SteamClient"), NULL, 0, NULL, &popped);
    void *utils = (void *)(uintptr_t)raw_call(need("steam_api.dll", "SteamUtils"), NULL, 0, NULL, &popped);
    void *apps = (void *)(uintptr_t)raw_call(need("steam_api.dll", "SteamApps"), NULL, 0, NULL, &popped);
    void *user = (void *)(uintptr_t)raw_call(need("steam_api.dll", "SteamUser"), NULL, 0, NULL, &popped);
    void *stats = (void *)(uintptr_t)raw_call(need("steam_api.dll", "SteamUserStats"), NULL, 0, NULL, &popped);
    CHECK(client && utils && apps && user && stats);

    /* Rune.exe */
    uint32_t hook[1] = { (uint32_t)(uintptr_t)warning_hook };
    vcall(client, 21, 1, hook, &popped);
    CHECK(popped == 4);
    uint32_t pos[1] = { 1 };
    vcall(utils, 10, 1, pos, &popped);
    CHECK(popped == 4);
    /* Core.dll */
    const char *lang = (const char *)(uintptr_t)vcall(apps, 4, 0, NULL, &popped);
    CHECK(popped == 0 && lang && !strcmp(lang, "english"));
    /* Engine.dll */
    CHECK(vcall(utils, 9, 0, NULL, &popped) == RUNE_STEAM_APPID && popped == 0);
    CHECK((vcall(stats, 0, 0, NULL, &popped) & 0xff) == 1 && popped == 0);
    uint32_t setint[2] = { (uint32_t)(uintptr_t)"Kills", 42 };
    CHECK((vcall(stats, 4, 2, setint, &popped) & 0xff) == 1 && popped == 8);
    int32_t iv = 0;
    uint32_t getint[2] = { (uint32_t)(uintptr_t)"Kills", (uint32_t)(uintptr_t)&iv };
    CHECK((vcall(stats, 2, 2, getint, &popped) & 0xff) == 1 && popped == 8 && iv == 42);
    uint32_t setf[2] = { (uint32_t)(uintptr_t)"Time", f2u(2.5f) };
    CHECK((vcall(stats, 3, 2, setf, &popped) & 0xff) == 1 && popped == 8);
    float fv = 0;
    uint32_t getf[2] = { (uint32_t)(uintptr_t)"Time", (uint32_t)(uintptr_t)&fv };
    CHECK((vcall(stats, 1, 2, getf, &popped) & 0xff) == 1 && popped == 8 && fv == 2.5f);
    BYTE achieved = 7;
    uint32_t getach[2] = { (uint32_t)(uintptr_t)"ACH_ONE", (uint32_t)(uintptr_t)&achieved };
    CHECK((vcall(stats, 6, 2, getach, &popped) & 0xff) == 1 && popped == 8 && achieved == 0);
    uint32_t setach[1] = { (uint32_t)(uintptr_t)"ACH_ONE" };
    CHECK((vcall(stats, 7, 1, setach, &popped) & 0xff) == 1 && popped == 4);
    CHECK((vcall(stats, 6, 2, getach, &popped) & 0xff) == 1 && achieved == 1);
    CHECK((vcall(stats, 10, 0, NULL, &popped) & 0xff) == 1 && popped == 0);
    uint32_t prog[3] = { (uint32_t)(uintptr_t)"ACH_TWO", 3, 10 };
    CHECK((vcall(stats, 13, 3, prog, &popped) & 0xff) == 1 && popped == 12);
    /* UpdateAvgRateStat(name, float, double): 16 bytes of arguments. */
    double session = 4.0;
    uint32_t avg[4] = { (uint32_t)(uintptr_t)"Rate", f2u(2.0f), 0, 0 };
    memcpy(&avg[2], &session, 8);
    vcall(stats, 5, 4, avg, &popped);
    CHECK(popped == 16);
    uint32_t getrate[2] = { (uint32_t)(uintptr_t)"Rate", (uint32_t)(uintptr_t)&fv };
    vcall(stats, 1, 2, getrate, &popped);
    CHECK(fv == 0.5f);

    /* The same slots through typed thiscall pointers, as C++ callers see them. */
    typedef uint32_t (THISCALL *u32_void_t)(void *);
    typedef BYTE (THISCALL *bool_void_t)(void *);
    typedef BYTE (THISCALL *bool_str_t)(void *, const char *);
    typedef BYTE (THISCALL *bool_str_int_t)(void *, const char *, int32_t);
    typedef BYTE (THISCALL *bool_str_pint_t)(void *, const char *, int32_t *);
    typedef BYTE (THISCALL *bool_str_float_t)(void *, const char *, float);
    typedef BYTE (THISCALL *bool_str_pfloat_t)(void *, const char *, float *);
    typedef BYTE (THISCALL *bool_str_pbool_t)(void *, const char *, BYTE *);
    typedef BYTE (THISCALL *bool_str_u32_u32_t)(void *, const char *, uint32_t, uint32_t);
    typedef const char *(THISCALL *str_void_t)(void *);
    typedef void (THISCALL *void_int_t)(void *, int);
    typedef void (THISCALL *void_hook_t)(void *, void (CDECL *)(int, const char *));
    typedef BYTE (THISCALL *bool_app_t)(void *, uint32_t);
    typedef uint64_t *(THISCALL *steamid_t)(void *, uint64_t *);
    ((void_hook_t)vslot(client, 21))(client, warning_hook);
    ((void_int_t)vslot(utils, 10))(utils, 1);
    CHECK(((u32_void_t)vslot(utils, 9))(utils) == RUNE_STEAM_APPID);
    CHECK(!strcmp(((str_void_t)vslot(apps, 4))(apps), "english"));
    CHECK(((bool_void_t)vslot(stats, 0))(stats) == 1);
    CHECK(((bool_str_int_t)vslot(stats, 4))(stats, "Typed", 7) == 1);
    iv = 0;
    CHECK(((bool_str_pint_t)vslot(stats, 2))(stats, "Typed", &iv) == 1 && iv == 7);
    CHECK(((bool_str_float_t)vslot(stats, 3))(stats, "TypedF", 1.25f) == 1);
    fv = 0;
    CHECK(((bool_str_pfloat_t)vslot(stats, 1))(stats, "TypedF", &fv) == 1 && fv == 1.25f);
    CHECK(((bool_str_t)vslot(stats, 7))(stats, "ACH_TYPED") == 1);
    achieved = 0;
    CHECK(((bool_str_pbool_t)vslot(stats, 6))(stats, "ACH_TYPED", &achieved) == 1 && achieved == 1);
    CHECK(((bool_str_u32_u32_t)vslot(stats, 13))(stats, "ACH_TYPED", 1, 2) == 1);
    CHECK(((bool_void_t)vslot(stats, 10))(stats) == 1);
    CHECK(((bool_app_t)vslot(apps, 6))(apps, 210950) == 1);
    CHECK(((bool_app_t)vslot(apps, 7))(apps, 210951) == 1);
    CHECK(((bool_void_t)vslot(user, 1))(user) == 1);
    uint64_t typed_sid = 0;
    CHECK(((steamid_t)vslot(user, 2))(user, &typed_sid) == &typed_sid && typed_sid == 76561197960265729ull);

    /* Ownership: the game and its DLC. */
    CHECK((vcall(apps, 0, 0, NULL, &popped) & 0xff) == 1);
    uint32_t dlc[1] = { 210951 };
    CHECK((vcall(apps, 6, 1, app, &popped) & 0xff) == 1 && popped == 4);
    CHECK((vcall(apps, 7, 1, dlc, &popped) & 0xff) == 1 && popped == 4);

    /* SteamUser: CSteamID comes back through the hidden pointer. */
    CHECK((vcall(user, 1, 0, NULL, &popped) & 0xff) == 1);
    uint64_t sid = 0;
    uint32_t ret[1] = { (uint32_t)(uintptr_t)&sid };
    CHECK(vcall(user, 2, 1, ret, &popped) == (uint32_t)(uintptr_t)&sid && popped == 4);
    CHECK(sid == 76561197960265729ull);

    /* ISteamClient hands out the same objects. */
    uint32_t gi[3] = { 1, 1, (uint32_t)(uintptr_t)"SteamUser016" };
    CHECK(vcall(client, 5, 3, gi, &popped) == (uint32_t)(uintptr_t)user && popped == 12);
    uint32_t gu[2] = { 1, (uint32_t)(uintptr_t)"SteamUtils005" };
    CHECK(vcall(client, 9, 2, gu, &popped) == (uint32_t)(uintptr_t)utils && popped == 8);
    uint32_t gs[3] = { 1, 1, (uint32_t)(uintptr_t)"STEAMUSERSTATS_INTERFACE_VERSION010" };
    CHECK(vcall(client, 13, 3, gs, &popped) == (uint32_t)(uintptr_t)stats);
    uint32_t ga[3] = { 1, 1, (uint32_t)(uintptr_t)"STEAMAPPS_INTERFACE_VERSION005" };
    CHECK(vcall(client, 15, 3, ga, &popped) == (uint32_t)(uintptr_t)apps);
    CHECK(vcall(client, 12, 3, ga, &popped) == (uint32_t)(uintptr_t)apps);
    uint32_t gf[3] = { 1, 1, (uint32_t)(uintptr_t)"SteamFriends011" };
    CHECK(vcall(client, 8, 3, gf, &popped) == 0 && popped == 12);

    /* Callbacks: the flag and id the SDK headers rely on. */
    void *dummy_vtbl[4] = { 0 };
    steam_CCallbackBase cb = { dummy_vtbl, 0, 0 };
    uint32_t reg[2] = { (uint32_t)(uintptr_t)&cb, 1101 };
    raw_call(need("steam_api.dll", "SteamAPI_RegisterCallback"), NULL, 2, reg, &popped);
    CHECK(popped == 0 && cb.m_nCallbackFlags == STEAM_CALLBACK_FLAG_REGISTERED && cb.m_iCallback == 1101);
    raw_call(need("steam_api.dll", "SteamAPI_RunCallbacks"), NULL, 0, NULL, &popped);
    uint32_t unreg[1] = { (uint32_t)(uintptr_t)&cb };
    raw_call(need("steam_api.dll", "SteamAPI_UnregisterCallback"), NULL, 1, unreg, &popped);
    CHECK(popped == 0 && cb.m_nCallbackFlags == 0);
    raw_call(need("steam_api.dll", "SteamAPI_UnregisterCallback"), NULL, 1, unreg, &popped);
    CHECK(cb.m_nCallbackFlags == 0);

    uint32_t md[1] = { (uint32_t)(uintptr_t)"comment" };
    raw_call(need("steam_api.dll", "SteamAPI_SetMiniDumpComment"), NULL, 1, md, &popped);
    CHECK(popped == 0);
    uint32_t wmd[3] = { 0xc0000005, 0, 0 };
    raw_call(need("steam_api.dll", "SteamAPI_WriteMiniDump"), NULL, 3, wmd, &popped);
    CHECK(popped == 0);

    /* A slot nobody implemented stops the process and names itself. */
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        int p;
        vcall(apps, 30, 0, NULL, &p);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 70);

    raw_call(need("steam_api.dll", "SteamAPI_Shutdown"), NULL, 0, NULL, &popped);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    char root[] = "/tmp/rl_misc_XXXXXX";
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        return 1;
    }
    snprintf(rl_game_root, sizeof rl_game_root, "%s", root);
    char sys[1100];
    snprintf(sys, sizeof sys, "%s/System", root);
    mkdir(sys, 0755);
    setenv("ALSOFT_DRIVERS", "null", 0);
    rl_thread_attach();

    struct { const char *name; void (*fn)(void); } tests[] = {
        { "registry", test_registry }, { "username", test_username }, { "shell", test_shell },
        { "ole", test_ole }, { "winmm", test_winmm }, { "winsock", test_winsock },
        { "openal", test_openal }, { "steam", test_steam },
    };
    for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        int before = failures;
        tests[i].fn();
        printf("%-9s %s\n", tests[i].name, failures == before ? "ok" : "FAILED");
    }
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    if (system(cmd))
        printf("could not remove %s\n", root);
    printf("misc: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
