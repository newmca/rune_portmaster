/* Unit tests for the win package: user32 (classes, windows, messages,
 * input, dialogs, menus, resources, clipboard, metrics, wsprintf), gdi32
 * (DCs, DIB sections, blits, pixel formats), imm32/comctl32/comdlg32 and
 * the SDL2/GLES2 video layer (offscreen driver, frame dumps, scripted
 * input). Run with tests/run_win.sh, which sets the environment (window
 * 320x240, nearest filtering, every frame dumped, an input script).
 *
 * Functions are reached through the export registry as the game reaches
 * them; raw_call() calls the way MSVC code does and reports how many
 * argument bytes the callee popped, checking each stdcall signature. */
#define _GNU_SOURCE
#include "user32_private.h"
#include "gdi32_private.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
#define CHECKX(cond, fmt, ...)                                                   \
    do {                                                                         \
        checks++;                                                                \
        if (!(cond)) {                                                           \
            failures++;                                                          \
            printf("FAIL %s:%d: %s: " fmt "\n", __FILE__, __LINE__, #cond, __VA_ARGS__); \
        }                                                                        \
    } while (0)

#define W(s) ((LPCWSTR)u##s)

static void *need(const char *dll, const char *name)
{
    const struct rl_export *e = rl_builtin_lookup(dll, name, 0);
    if (!e) {
        printf("FAIL missing export %s!%s\n", dll, name);
        exit(1);
    }
    return e->addr;
}
#define GET(var, dll) (var = (__typeof__(var))need(dll, #var + 2))

static int weq(LPCWSTR a, LPCWSTR b) { return !rl_wcscmp(a, b); }

/* ---- raw_call: MSVC-style call, reports the bytes the callee popped ---- */

uint32_t raw_call(void *fn, int nargs, const uint32_t *args, int *popped);
__asm__(".text\n"
        ".globl raw_call\n"
        ".type raw_call, @function\n"
        "raw_call:\n"
        "    pushl %ebp\n"
        "    movl %esp, %ebp\n"
        "    pushl %ebx\n"
        "    pushl %esi\n"
        "    pushl %edi\n"
        "    movl 12(%ebp), %ecx\n"
        "    movl 16(%ebp), %esi\n"
        "    andl $-16, %esp\n"
        "    subl $4, %esp\n"
        "    movl %esp, %ebx\n"
        "1:  testl %ecx, %ecx\n"
        "    jz 2f\n"
        "    decl %ecx\n"
        "    pushl (%esi,%ecx,4)\n"
        "    jmp 1b\n"
        "2:  call *8(%ebp)\n"
        "    movl %esp, %ecx\n"
        "    subl %ebx, %ecx\n"
        "    movl 12(%ebp), %edx\n"
        "    leal (%ecx,%edx,4), %ecx\n"
        "    movl 20(%ebp), %edx\n"
        "    movl %ecx, (%edx)\n"
        "    leal -12(%ebp), %esp\n"
        "    popl %edi\n"
        "    popl %esi\n"
        "    popl %ebx\n"
        "    popl %ebp\n"
        "    ret\n");

/* ---- API pointers ---- */

static ATOM (WINAPI *p_RegisterClassExW)(const WNDCLASSEXW *);
static ATOM (WINAPI *p_RegisterClassExA)(const WNDCLASSEXA *);
static BOOL (WINAPI *p_GetClassInfoExW)(HINSTANCE, LPCWSTR, WNDCLASSEXW *);
static BOOL (WINAPI *p_GetClassInfoExA)(HINSTANCE, LPCSTR, WNDCLASSEXA *);
static HWND (WINAPI *p_CreateWindowExW)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static HWND (WINAPI *p_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static BOOL (WINAPI *p_DestroyWindow)(HWND);
static LRESULT (WINAPI *p_DefWindowProcW)(HWND, UINT, WPARAM, LPARAM);
static LRESULT (WINAPI *p_DefWindowProcA)(HWND, UINT, WPARAM, LPARAM);
static LRESULT (WINAPI *p_CallWindowProcW)(WNDPROC, HWND, UINT, WPARAM, LPARAM);
static LRESULT (WINAPI *p_CallWindowProcA)(WNDPROC, HWND, UINT, WPARAM, LPARAM);
static LONG (WINAPI *p_GetWindowLongW)(HWND, int);
static LONG (WINAPI *p_SetWindowLongW)(HWND, int, LONG);
static LONG (WINAPI *p_SetWindowLongA)(HWND, int, LONG);
static BOOL (WINAPI *p_SetPropW)(HWND, LPCWSTR, HANDLE);
static HANDLE (WINAPI *p_GetPropW)(HWND, LPCWSTR);
static HANDLE (WINAPI *p_RemovePropW)(HWND, LPCWSTR);
static BOOL (WINAPI *p_SetPropA)(HWND, LPCSTR, HANDLE);
static HANDLE (WINAPI *p_GetPropA)(HWND, LPCSTR);
static BOOL (WINAPI *p_PostMessageW)(HWND, UINT, WPARAM, LPARAM);
static BOOL (WINAPI *p_PostThreadMessageA)(DWORD, UINT, WPARAM, LPARAM);
static void (WINAPI *p_PostQuitMessage)(int);
static BOOL (WINAPI *p_PeekMessageW)(MSG *, HWND, UINT, UINT, UINT);
static BOOL (WINAPI *p_GetMessageW)(MSG *, HWND, UINT, UINT);
static BOOL (WINAPI *p_TranslateMessage)(const MSG *);
static LRESULT (WINAPI *p_DispatchMessageW)(const MSG *);
static LRESULT (WINAPI *p_SendMessageW)(HWND, UINT, WPARAM, LPARAM);
static LRESULT (WINAPI *p_SendMessageA)(HWND, UINT, WPARAM, LPARAM);
static LRESULT (WINAPI *p_SendMessageTimeoutW)(HWND, UINT, WPARAM, LPARAM, UINT, UINT, DWORD_PTR *);
static BOOL (WINAPI *p_ShowWindow)(HWND, int);
static BOOL (WINAPI *p_SetWindowPos)(HWND, HWND, int, int, int, int, UINT);
static BOOL (WINAPI *p_MoveWindow)(HWND, int, int, int, int, BOOL);
static BOOL (WINAPI *p_GetWindowRect)(HWND, LPRECT);
static BOOL (WINAPI *p_GetClientRect)(HWND, LPRECT);
static BOOL (WINAPI *p_ClientToScreen)(HWND, LPPOINT);
static BOOL (WINAPI *p_ScreenToClient)(HWND, LPPOINT);
static int (WINAPI *p_MapWindowPoints)(HWND, HWND, LPPOINT, UINT);
static BOOL (WINAPI *p_IsWindow)(HWND);
static BOOL (WINAPI *p_IsWindowVisible)(HWND);
static HWND (WINAPI *p_GetDesktopWindow)(void);
static HWND (WINAPI *p_FindWindowExW)(HWND, HWND, LPCWSTR, LPCWSTR);
static HWND (WINAPI *p_FindWindowExA)(HWND, HWND, LPCSTR, LPCSTR);
static BOOL (WINAPI *p_EnumChildWindows)(HWND, BOOL (CALLBACK *)(HWND, LPARAM), LPARAM);
static HWND (WINAPI *p_SetFocus)(HWND);
static HWND (WINAPI *p_GetFocus)(void);
static HWND (WINAPI *p_SetActiveWindow)(HWND);
static HWND (WINAPI *p_GetActiveWindow)(void);
static BOOL (WINAPI *p_SetForegroundWindow)(HWND);
static HWND (WINAPI *p_GetForegroundWindow)(void);
static DWORD (WINAPI *p_GetWindowThreadProcessId)(HWND, LPDWORD);
static HWND (WINAPI *p_GetParent)(HWND);
static HWND (WINAPI *p_SetParent)(HWND, HWND);
static BOOL (WINAPI *p_EnableWindow)(HWND, BOOL);
static BOOL (WINAPI *p_IsWindowEnabled)(HWND);
static BOOL (WINAPI *p_InvalidateRect)(HWND, const RECT *, BOOL);
static BOOL (WINAPI *p_ValidateRect)(HWND, const RECT *);
static BOOL (WINAPI *p_UpdateWindow)(HWND);
static BOOL (WINAPI *p_GetUpdateRect)(HWND, LPRECT, BOOL);
static HDC (WINAPI *p_BeginPaint)(HWND, LPPAINTSTRUCT);
static BOOL (WINAPI *p_EndPaint)(HWND, const PAINTSTRUCT *);
static HDC (WINAPI *p_GetDC)(HWND);
static int (WINAPI *p_ReleaseDC)(HWND, HDC);
static UINT (WINAPI *p_RegisterWindowMessageW)(LPCWSTR);
static UINT (WINAPI *p_RegisterWindowMessageA)(LPCSTR);
static SHORT (WINAPI *p_GetKeyState)(int);
static SHORT (WINAPI *p_GetAsyncKeyState)(int);
static BOOL (WINAPI *p_GetCursorPos)(LPPOINT);
static BOOL (WINAPI *p_SetCursorPos)(int, int);
static int (WINAPI *p_ShowCursor)(BOOL);
static BOOL (WINAPI *p_ClipCursor)(const RECT *);
static HWND (WINAPI *p_SetCapture)(HWND);
static BOOL (WINAPI *p_ReleaseCapture)(void);
static HWND (WINAPI *p_GetCapture)(void);
static UINT_PTR (WINAPI *p_SetTimer)(HWND, UINT_PTR, UINT, void *);
static BOOL (WINAPI *p_KillTimer)(HWND, UINT_PTR);
static LONG (WINAPI *p_GetMessageTime)(void);
static int (WINAPI *p_GetSystemMetrics)(int);
static BOOL (WINAPI *p_SystemParametersInfoW)(UINT, UINT, void *, UINT);
static int (WINAPI *p_MessageBoxW)(HWND, LPCWSTR, LPCWSTR, UINT);
static int (CDECL *p_wsprintfW)(LPWSTR, LPCWSTR, ...);
static int (CDECL *p_wsprintfA)(LPSTR, LPCSTR, ...);
static INT_PTR (WINAPI *p_DialogBoxParamW)(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM);
static INT_PTR (WINAPI *p_DialogBoxIndirectParamW)(HINSTANCE, const void *, HWND, DLGPROC, LPARAM);
static HWND (WINAPI *p_CreateDialogParamW)(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM);
static BOOL (WINAPI *p_EndDialog)(HWND, INT_PTR);
static HWND (WINAPI *p_GetDlgItem)(HWND, int);
static int (WINAPI *p_GetDlgCtrlID)(HWND);
static BOOL (WINAPI *p_SetDlgItemTextW)(HWND, int, LPCWSTR);
static BOOL (WINAPI *p_CheckDlgButton)(HWND, int, UINT);
static UINT (WINAPI *p_IsDlgButtonChecked)(HWND, int);
static int (WINAPI *p_GetWindowTextW)(HWND, LPWSTR, int);
static int (WINAPI *p_GetWindowTextA)(HWND, LPSTR, int);
static BOOL (WINAPI *p_SetWindowTextA)(HWND, LPCSTR);
static int (WINAPI *p_GetClassNameW)(HWND, LPWSTR, int);
static int (WINAPI *p_LoadStringW)(HINSTANCE, UINT, LPWSTR, int);
static int (WINAPI *p_LoadStringA)(HINSTANCE, UINT, LPSTR, int);
static HMENU (WINAPI *p_LoadMenuW)(HINSTANCE, LPCWSTR);
static HMENU (WINAPI *p_CreateMenu)(void);
static HMENU (WINAPI *p_CreatePopupMenu)(void);
static BOOL (WINAPI *p_AppendMenuW)(HMENU, UINT, UINT_PTR, LPCWSTR);
static DWORD (WINAPI *p_CheckMenuItem)(HMENU, UINT, UINT);
static UINT (WINAPI *p_GetMenuState)(HMENU, UINT, UINT);
static int (WINAPI *p_GetMenuItemCount)(HMENU);
static HMENU (WINAPI *p_GetSubMenu)(HMENU, int);
static BOOL (WINAPI *p_DeleteMenu)(HMENU, UINT, UINT);
static BOOL (WINAPI *p_GetMenuItemInfoW)(HMENU, UINT, BOOL, MENUITEMINFOW *);
static BOOL (WINAPI *p_SetMenuItemInfoW)(HMENU, UINT, BOOL, const MENUITEMINFOW *);
static BOOL (WINAPI *p_SetMenu)(HWND, HMENU);
static HMENU (WINAPI *p_GetMenu)(HWND);
static HICON (WINAPI *p_LoadIconW)(HINSTANCE, LPCWSTR);
static HCURSOR (WINAPI *p_LoadCursorW)(HINSTANCE, LPCWSTR);
static HCURSOR (WINAPI *p_SetCursor)(HCURSOR);
static BOOL (WINAPI *p_OpenClipboard)(HWND);
static BOOL (WINAPI *p_CloseClipboard)(void);
static BOOL (WINAPI *p_EmptyClipboard)(void);
static HANDLE (WINAPI *p_SetClipboardData)(UINT, HANDLE);
static HANDLE (WINAPI *p_GetClipboardData)(UINT);
static BOOL (WINAPI *p_GetMonitorInfoW)(HMONITOR, MONITORINFO *);
static HMONITOR (WINAPI *p_MonitorFromWindow)(HWND, DWORD);
static BOOL (WINAPI *p_EnumDisplaySettingsW)(LPCWSTR, DWORD, DEVMODEW *);
static LONG (WINAPI *p_ChangeDisplaySettingsW)(DEVMODEW *, DWORD);
static UINT (WINAPI *p_MapVirtualKeyW)(UINT, UINT);
static int (WINAPI *p_ToAscii)(UINT, UINT, const BYTE *, LPWORD, UINT);
static BOOL (WINAPI *p_GetWindowPlacement)(HWND, WINDOWPLACEMENT *);
/* gdi32 */
static HDC (WINAPI *p_CreateCompatibleDC)(HDC);
static BOOL (WINAPI *p_DeleteDC)(HDC);
static HBITMAP (WINAPI *p_CreateDIBSection)(HDC, const BITMAPINFO *, UINT, void **, HANDLE, DWORD);
static HBITMAP (WINAPI *p_CreateBitmap)(int, int, UINT, UINT, const void *);
static HBITMAP (WINAPI *p_CreateCompatibleBitmap)(HDC, int, int);
static HBITMAP (WINAPI *p_CreateDIBitmap)(HDC, const BITMAPINFOHEADER *, DWORD, const void *, const BITMAPINFO *, UINT);
static HGDIOBJ (WINAPI *p_SelectObject)(HDC, HGDIOBJ);
static BOOL (WINAPI *p_DeleteObject)(HGDIOBJ);
static HGDIOBJ (WINAPI *p_GetStockObject)(int);
static int (WINAPI *p_GetObjectW)(HGDIOBJ, int, void *);
static BOOL (WINAPI *p_BitBlt)(HDC, int, int, int, int, HDC, int, int, DWORD);
static BOOL (WINAPI *p_StretchBlt)(HDC, int, int, int, int, HDC, int, int, int, int, DWORD);
static int (WINAPI *p_StretchDIBits)(HDC, int, int, int, int, int, int, int, int, const void *, const BITMAPINFO *, UINT, DWORD);
static BOOL (WINAPI *p_PatBlt)(HDC, int, int, int, int, DWORD);
static COLORREF (WINAPI *p_GetPixel)(HDC, int, int);
static COLORREF (WINAPI *p_SetPixel)(HDC, int, int, COLORREF);
static HBRUSH (WINAPI *p_CreateSolidBrush)(COLORREF);
static HBRUSH (WINAPI *p_CreatePatternBrush)(HBITMAP);
static int (WINAPI *p_GetDeviceCaps)(HDC, int);
static int (WINAPI *p_GetDIBits)(HDC, HBITMAP, UINT, UINT, void *, BITMAPINFO *, UINT);
static int (WINAPI *p_SetDIBits)(HDC, HBITMAP, UINT, UINT, const void *, const BITMAPINFO *, UINT);
static BOOL (WINAPI *p_GetTextExtentPoint32W)(HDC, LPCWSTR, int, SIZE *);
static BOOL (WINAPI *p_GetTextMetricsW)(HDC, TEXTMETRICW *);
static int (WINAPI *p_SetBkMode)(HDC, int);
static COLORREF (WINAPI *p_SetTextColor)(HDC, COLORREF);
static int (WINAPI *p_FillRect)(HDC, const RECT *, HBRUSH);
static int (WINAPI *p_DrawTextExW)(HDC, LPWSTR, int, LPRECT, UINT, DRAWTEXTPARAMS *);
static HFONT (WINAPI *p_CreateFontW)(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, LPCWSTR);
static BOOL (WINAPI *p_TextOutW)(HDC, int, int, LPCWSTR, int);

static void resolve(void)
{
    GET(p_RegisterClassExW, "user32.dll"); GET(p_RegisterClassExA, "user32.dll");
    GET(p_GetClassInfoExW, "user32.dll"); GET(p_GetClassInfoExA, "user32.dll");
    GET(p_CreateWindowExW, "user32.dll"); GET(p_CreateWindowExA, "user32.dll");
    GET(p_DestroyWindow, "user32.dll"); GET(p_DefWindowProcW, "user32.dll"); GET(p_DefWindowProcA, "user32.dll");
    GET(p_CallWindowProcW, "user32.dll"); GET(p_CallWindowProcA, "user32.dll");
    GET(p_GetWindowLongW, "user32.dll"); GET(p_SetWindowLongW, "user32.dll"); GET(p_SetWindowLongA, "user32.dll");
    GET(p_SetPropW, "user32.dll"); GET(p_GetPropW, "user32.dll"); GET(p_RemovePropW, "user32.dll");
    GET(p_SetPropA, "user32.dll"); GET(p_GetPropA, "user32.dll");
    GET(p_PostMessageW, "user32.dll"); GET(p_PostThreadMessageA, "user32.dll"); GET(p_PostQuitMessage, "user32.dll");
    GET(p_PeekMessageW, "user32.dll"); GET(p_GetMessageW, "user32.dll"); GET(p_TranslateMessage, "user32.dll");
    GET(p_DispatchMessageW, "user32.dll"); GET(p_SendMessageW, "user32.dll"); GET(p_SendMessageA, "user32.dll");
    GET(p_SendMessageTimeoutW, "user32.dll"); GET(p_ShowWindow, "user32.dll"); GET(p_SetWindowPos, "user32.dll");
    GET(p_MoveWindow, "user32.dll"); GET(p_GetWindowRect, "user32.dll"); GET(p_GetClientRect, "user32.dll");
    GET(p_ClientToScreen, "user32.dll"); GET(p_ScreenToClient, "user32.dll"); GET(p_MapWindowPoints, "user32.dll");
    GET(p_IsWindow, "user32.dll"); GET(p_IsWindowVisible, "user32.dll"); GET(p_GetDesktopWindow, "user32.dll");
    GET(p_FindWindowExW, "user32.dll"); GET(p_FindWindowExA, "user32.dll"); GET(p_EnumChildWindows, "user32.dll");
    GET(p_SetFocus, "user32.dll"); GET(p_GetFocus, "user32.dll"); GET(p_SetActiveWindow, "user32.dll");
    GET(p_GetActiveWindow, "user32.dll"); GET(p_SetForegroundWindow, "user32.dll");
    GET(p_GetForegroundWindow, "user32.dll"); GET(p_GetWindowThreadProcessId, "user32.dll");
    GET(p_GetParent, "user32.dll"); GET(p_SetParent, "user32.dll"); GET(p_EnableWindow, "user32.dll");
    GET(p_IsWindowEnabled, "user32.dll"); GET(p_InvalidateRect, "user32.dll"); GET(p_ValidateRect, "user32.dll");
    GET(p_UpdateWindow, "user32.dll"); GET(p_GetUpdateRect, "user32.dll"); GET(p_BeginPaint, "user32.dll");
    GET(p_EndPaint, "user32.dll"); GET(p_GetDC, "user32.dll"); GET(p_ReleaseDC, "user32.dll");
    GET(p_RegisterWindowMessageW, "user32.dll"); GET(p_RegisterWindowMessageA, "user32.dll");
    GET(p_GetKeyState, "user32.dll"); GET(p_GetAsyncKeyState, "user32.dll"); GET(p_GetCursorPos, "user32.dll");
    GET(p_SetCursorPos, "user32.dll"); GET(p_ShowCursor, "user32.dll"); GET(p_ClipCursor, "user32.dll");
    GET(p_SetCapture, "user32.dll"); GET(p_ReleaseCapture, "user32.dll"); GET(p_GetCapture, "user32.dll");
    GET(p_SetTimer, "user32.dll"); GET(p_KillTimer, "user32.dll"); GET(p_GetMessageTime, "user32.dll");
    GET(p_GetSystemMetrics, "user32.dll"); GET(p_SystemParametersInfoW, "user32.dll");
    GET(p_MessageBoxW, "user32.dll"); GET(p_wsprintfW, "user32.dll"); GET(p_wsprintfA, "user32.dll");
    GET(p_DialogBoxParamW, "user32.dll"); GET(p_DialogBoxIndirectParamW, "user32.dll");
    GET(p_CreateDialogParamW, "user32.dll"); GET(p_EndDialog, "user32.dll"); GET(p_GetDlgItem, "user32.dll");
    GET(p_GetDlgCtrlID, "user32.dll"); GET(p_SetDlgItemTextW, "user32.dll"); GET(p_CheckDlgButton, "user32.dll");
    GET(p_IsDlgButtonChecked, "user32.dll"); GET(p_GetWindowTextW, "user32.dll"); GET(p_GetWindowTextA, "user32.dll");
    GET(p_SetWindowTextA, "user32.dll"); GET(p_GetClassNameW, "user32.dll"); GET(p_LoadStringW, "user32.dll");
    GET(p_LoadStringA, "user32.dll"); GET(p_LoadMenuW, "user32.dll"); GET(p_CreateMenu, "user32.dll");
    GET(p_CreatePopupMenu, "user32.dll"); GET(p_AppendMenuW, "user32.dll"); GET(p_CheckMenuItem, "user32.dll");
    GET(p_GetMenuState, "user32.dll"); GET(p_GetMenuItemCount, "user32.dll"); GET(p_GetSubMenu, "user32.dll");
    GET(p_DeleteMenu, "user32.dll"); GET(p_GetMenuItemInfoW, "user32.dll"); GET(p_SetMenuItemInfoW, "user32.dll");
    GET(p_SetMenu, "user32.dll"); GET(p_GetMenu, "user32.dll"); GET(p_LoadIconW, "user32.dll");
    GET(p_LoadCursorW, "user32.dll"); GET(p_SetCursor, "user32.dll"); GET(p_OpenClipboard, "user32.dll");
    GET(p_CloseClipboard, "user32.dll"); GET(p_EmptyClipboard, "user32.dll"); GET(p_SetClipboardData, "user32.dll");
    GET(p_GetClipboardData, "user32.dll"); GET(p_GetMonitorInfoW, "user32.dll"); GET(p_MonitorFromWindow, "user32.dll");
    GET(p_EnumDisplaySettingsW, "user32.dll"); GET(p_ChangeDisplaySettingsW, "user32.dll");
    GET(p_MapVirtualKeyW, "user32.dll"); GET(p_ToAscii, "user32.dll"); GET(p_GetWindowPlacement, "user32.dll");
    GET(p_CreateCompatibleDC, "gdi32.dll"); GET(p_DeleteDC, "gdi32.dll"); GET(p_CreateDIBSection, "gdi32.dll");
    GET(p_CreateBitmap, "gdi32.dll"); GET(p_CreateCompatibleBitmap, "gdi32.dll"); GET(p_CreateDIBitmap, "gdi32.dll");
    GET(p_SelectObject, "gdi32.dll"); GET(p_DeleteObject, "gdi32.dll"); GET(p_GetStockObject, "gdi32.dll");
    GET(p_GetObjectW, "gdi32.dll"); GET(p_BitBlt, "gdi32.dll"); GET(p_StretchBlt, "gdi32.dll");
    GET(p_StretchDIBits, "gdi32.dll"); GET(p_PatBlt, "gdi32.dll"); GET(p_GetPixel, "gdi32.dll");
    GET(p_SetPixel, "gdi32.dll"); GET(p_CreateSolidBrush, "gdi32.dll"); GET(p_CreatePatternBrush, "gdi32.dll");
    GET(p_GetDeviceCaps, "gdi32.dll"); GET(p_GetDIBits, "gdi32.dll"); GET(p_SetDIBits, "gdi32.dll");
    GET(p_GetTextExtentPoint32W, "gdi32.dll"); GET(p_GetTextMetricsW, "gdi32.dll"); GET(p_SetBkMode, "gdi32.dll");
    GET(p_SetTextColor, "gdi32.dll"); GET(p_FillRect, "user32.dll"); GET(p_DrawTextExW, "user32.dll");
    GET(p_CreateFontW, "gdi32.dll"); GET(p_TextOutW, "gdi32.dll");
}

/* ==================================================================== */
/* Exports and calling conventions                                       */
/* ==================================================================== */

static void test_exports(void)
{
    FILE *f = fopen("docs/imports.tsv", "r");
    CHECK(f != NULL);
    if (f) {
        char line[512];
        int n = 0;
        while (fgets(line, sizeof line, f)) {
            char dll[64], fn[128], mods[256], pkg[32];
            if (sscanf(line, "%63[^\t]\t%127[^\t]\t%255[^\t]\t%31s", dll, fn, mods, pkg) != 4 || strcmp(pkg, "win"))
                continue;
            n++;
            const struct rl_export *e = fn[0] == '#' ? rl_builtin_lookup(dll, NULL, atoi(fn + 1))
                                                     : rl_builtin_lookup(dll, fn, 0);
            CHECKX(e != NULL, "%s!%s", dll, fn);
        }
        fclose(f);
        CHECKX(n == 142, "%d win rows", n);
    }
    /* Argument bytes each stdcall export pops (Windows signatures). */
    static const struct { const char *dll, *name; int args; } sig[] = {
        { "comdlg32.dll", "ChooseColorA", 1 }, { "gdi32.dll", "BitBlt", 9 }, { "gdi32.dll", "CreateBitmap", 5 },
        { "gdi32.dll", "CreateCompatibleDC", 1 }, { "gdi32.dll", "CreateDIBSection", 6 },
        { "gdi32.dll", "CreateDIBitmap", 6 }, { "gdi32.dll", "CreatePatternBrush", 1 },
        { "gdi32.dll", "CreateSolidBrush", 1 }, { "gdi32.dll", "DeleteDC", 1 }, { "gdi32.dll", "DeleteObject", 1 },
        { "gdi32.dll", "GetDeviceCaps", 2 }, { "gdi32.dll", "GetStockObject", 1 },
        { "gdi32.dll", "GetTextExtentPoint32A", 4 }, { "gdi32.dll", "GetTextExtentPoint32W", 4 },
        { "gdi32.dll", "PatBlt", 6 }, { "gdi32.dll", "SelectObject", 2 }, { "gdi32.dll", "SetBkMode", 2 },
        { "gdi32.dll", "SetTextColor", 2 }, { "gdi32.dll", "TextOutW", 5 }, { "imm32.dll", "ImmAssociateContext", 2 },
        { "user32.dll", "AdjustWindowRect", 3 }, { "user32.dll", "AppendMenuA", 4 }, { "user32.dll", "AppendMenuW", 4 },
        { "user32.dll", "BeginPaint", 2 }, { "user32.dll", "CallWindowProcA", 5 }, { "user32.dll", "CallWindowProcW", 5 },
        { "user32.dll", "CheckMenuItem", 3 }, { "user32.dll", "ClientToScreen", 2 }, { "user32.dll", "ClipCursor", 1 },
        { "user32.dll", "CloseClipboard", 0 }, { "user32.dll", "CreateDialogParamA", 5 },
        { "user32.dll", "CreateDialogParamW", 5 }, { "user32.dll", "CreateWindowExA", 12 },
        { "user32.dll", "CreateWindowExW", 12 }, { "user32.dll", "DefMDIChildProcA", 4 },
        { "user32.dll", "DefMDIChildProcW", 4 }, { "user32.dll", "DefWindowProcA", 4 },
        { "user32.dll", "DefWindowProcW", 4 }, { "user32.dll", "DeleteMenu", 3 }, { "user32.dll", "DestroyWindow", 1 },
        { "user32.dll", "DialogBoxParamA", 5 }, { "user32.dll", "DialogBoxParamW", 5 },
        { "user32.dll", "DispatchMessageA", 1 }, { "user32.dll", "DispatchMessageW", 1 },
        { "user32.dll", "DrawMenuBar", 1 }, { "user32.dll", "DrawTextExA", 6 }, { "user32.dll", "DrawTextExW", 6 },
        { "user32.dll", "EmptyClipboard", 0 }, { "user32.dll", "EnableWindow", 2 }, { "user32.dll", "EndDialog", 2 },
        { "user32.dll", "EndPaint", 2 }, { "user32.dll", "EnumChildWindows", 3 }, { "user32.dll", "FillRect", 3 },
        { "user32.dll", "FindWindowExA", 4 }, { "user32.dll", "FindWindowExW", 4 },
        { "user32.dll", "GetActiveWindow", 0 }, { "user32.dll", "GetClassInfoExA", 3 },
        { "user32.dll", "GetClassInfoExW", 3 }, { "user32.dll", "GetClientRect", 2 },
        { "user32.dll", "GetClipboardData", 1 }, { "user32.dll", "GetCursorPos", 1 }, { "user32.dll", "GetDC", 1 },
        { "user32.dll", "GetDesktopWindow", 0 }, { "user32.dll", "GetDlgItem", 2 }, { "user32.dll", "GetFocus", 0 },
        { "user32.dll", "GetForegroundWindow", 0 }, { "user32.dll", "GetKeyState", 1 }, { "user32.dll", "GetMenu", 1 },
        { "user32.dll", "GetMenuItemCount", 1 }, { "user32.dll", "GetMenuItemInfoA", 4 },
        { "user32.dll", "GetMenuItemInfoW", 4 }, { "user32.dll", "GetMenuState", 3 }, { "user32.dll", "GetMessageA", 4 },
        { "user32.dll", "GetMessageTime", 0 }, { "user32.dll", "GetPropA", 2 }, { "user32.dll", "GetPropW", 2 },
        { "user32.dll", "GetSubMenu", 2 }, { "user32.dll", "GetUpdateRect", 3 }, { "user32.dll", "GetWindowLongA", 2 },
        { "user32.dll", "GetWindowLongW", 2 }, { "user32.dll", "GetWindowRect", 2 },
        { "user32.dll", "GetWindowThreadProcessId", 2 }, { "user32.dll", "InvalidateRect", 3 },
        { "user32.dll", "IsWindow", 1 }, { "user32.dll", "IsWindowVisible", 1 }, { "user32.dll", "IsZoomed", 1 },
        { "user32.dll", "LoadCursorA", 2 }, { "user32.dll", "LoadCursorW", 2 }, { "user32.dll", "LoadIconA", 2 },
        { "user32.dll", "LoadIconW", 2 }, { "user32.dll", "LoadMenuA", 2 }, { "user32.dll", "LoadMenuW", 2 },
        { "user32.dll", "MapWindowPoints", 4 }, { "user32.dll", "MessageBoxW", 4 }, { "user32.dll", "MoveWindow", 6 },
        { "user32.dll", "OpenClipboard", 1 }, { "user32.dll", "PeekMessageA", 5 }, { "user32.dll", "PeekMessageW", 5 },
        { "user32.dll", "PostMessageA", 4 }, { "user32.dll", "PostMessageW", 4 }, { "user32.dll", "PostQuitMessage", 1 },
        { "user32.dll", "PostThreadMessageA", 4 }, { "user32.dll", "RegisterClassExA", 1 },
        { "user32.dll", "RegisterClassExW", 1 }, { "user32.dll", "RegisterHotKey", 4 },
        { "user32.dll", "RegisterWindowMessageA", 1 }, { "user32.dll", "RegisterWindowMessageW", 1 },
        { "user32.dll", "ReleaseCapture", 0 }, { "user32.dll", "ReleaseDC", 2 }, { "user32.dll", "RemovePropA", 2 },
        { "user32.dll", "RemovePropW", 2 }, { "user32.dll", "ScreenToClient", 2 }, { "user32.dll", "SendMessageA", 4 },
        { "user32.dll", "SendMessageTimeoutW", 7 }, { "user32.dll", "SendMessageW", 4 },
        { "user32.dll", "SetActiveWindow", 1 }, { "user32.dll", "SetCapture", 1 },
        { "user32.dll", "SetClipboardData", 2 }, { "user32.dll", "SetCursor", 1 }, { "user32.dll", "SetCursorPos", 2 },
        { "user32.dll", "SetFocus", 1 }, { "user32.dll", "SetForegroundWindow", 1 }, { "user32.dll", "SetMenu", 2 },
        { "user32.dll", "SetMenuItemInfoA", 4 }, { "user32.dll", "SetMenuItemInfoW", 4 },
        { "user32.dll", "SetParent", 2 }, { "user32.dll", "SetPropA", 3 }, { "user32.dll", "SetPropW", 3 },
        { "user32.dll", "SetWindowLongA", 3 }, { "user32.dll", "SetWindowLongW", 3 },
        { "user32.dll", "SetWindowPos", 7 }, { "user32.dll", "ShowCursor", 1 }, { "user32.dll", "ShowWindow", 2 },
        { "user32.dll", "SystemParametersInfoA", 4 }, { "user32.dll", "SystemParametersInfoW", 4 },
        { "user32.dll", "TrackPopupMenu", 7 }, { "user32.dll", "TranslateMessage", 1 },
        { "user32.dll", "UnregisterHotKey", 2 }, { "user32.dll", "UpdateWindow", 1 },
        { "user32.dll", "ValidateRect", 2 },
        /* extras */
        { "user32.dll", "GetSystemMetrics", 1 }, { "user32.dll", "GetAsyncKeyState", 1 },
        { "user32.dll", "MapVirtualKeyA", 2 }, { "user32.dll", "MapVirtualKeyW", 2 },
        { "user32.dll", "GetKeyboardState", 1 }, { "user32.dll", "ToAscii", 5 }, { "user32.dll", "GetClassNameA", 3 },
        { "user32.dll", "GetClassNameW", 3 }, { "user32.dll", "GetParent", 1 }, { "user32.dll", "GetWindow", 2 },
        { "user32.dll", "IsChild", 2 }, { "user32.dll", "IsIconic", 1 }, { "user32.dll", "GetWindowTextA", 3 },
        { "user32.dll", "GetWindowTextW", 3 }, { "user32.dll", "SetWindowTextA", 2 },
        { "user32.dll", "SetWindowTextW", 2 }, { "user32.dll", "SetDlgItemTextA", 3 },
        { "user32.dll", "SetDlgItemTextW", 3 }, { "user32.dll", "SendDlgItemMessageA", 5 },
        { "user32.dll", "SendDlgItemMessageW", 5 }, { "user32.dll", "GetDlgCtrlID", 1 },
        { "user32.dll", "CheckDlgButton", 3 }, { "user32.dll", "IsDlgButtonChecked", 2 },
        { "user32.dll", "LoadImageA", 6 }, { "user32.dll", "LoadImageW", 6 }, { "user32.dll", "LoadBitmapA", 2 },
        { "user32.dll", "LoadBitmapW", 2 }, { "user32.dll", "LoadStringA", 4 }, { "user32.dll", "LoadStringW", 4 },
        { "user32.dll", "GetCursor", 0 }, { "user32.dll", "CreateCursor", 7 }, { "user32.dll", "DestroyCursor", 1 },
        { "user32.dll", "DestroyIcon", 1 }, { "user32.dll", "KillTimer", 2 },
        { "user32.dll", "GetWindowPlacement", 2 }, { "user32.dll", "SetWindowPlacement", 2 },
        { "user32.dll", "MonitorFromWindow", 2 }, { "user32.dll", "GetMonitorInfoA", 2 },
        { "user32.dll", "GetMonitorInfoW", 2 }, { "user32.dll", "EnumDisplaySettingsA", 3 },
        { "user32.dll", "EnumDisplaySettingsW", 3 }, { "user32.dll", "ChangeDisplaySettingsA", 2 },
        { "user32.dll", "ChangeDisplaySettingsW", 2 }, { "user32.dll", "RedrawWindow", 4 },
        { "user32.dll", "WindowFromPoint", 2 }, { "user32.dll", "IsWindowEnabled", 1 },
        { "user32.dll", "BringWindowToTop", 1 }, { "user32.dll", "TrackMouseEvent", 1 },
        { "user32.dll", "GetCapture", 0 }, { "comctl32.dll", "InitCommonControlsEx", 1 },
        { "comctl32.dll", "InitCommonControls", 0 }, { "gdi32.dll", "GetObjectA", 3 }, { "gdi32.dll", "GetObjectW", 3 },
        { "gdi32.dll", "GetDIBits", 7 }, { "gdi32.dll", "SetDIBits", 7 }, { "gdi32.dll", "StretchBlt", 11 },
        { "gdi32.dll", "StretchDIBits", 13 }, { "gdi32.dll", "SetDIBitsToDevice", 12 },
        { "gdi32.dll", "CreateFontA", 14 }, { "gdi32.dll", "CreateFontW", 14 },
        { "gdi32.dll", "CreateFontIndirectA", 1 }, { "gdi32.dll", "CreateFontIndirectW", 1 },
        { "gdi32.dll", "SetBkColor", 2 }, { "gdi32.dll", "GetTextMetricsA", 2 }, { "gdi32.dll", "GetTextMetricsW", 2 },
        { "gdi32.dll", "SetStretchBltMode", 2 }, { "gdi32.dll", "ExtTextOutA", 8 }, { "gdi32.dll", "ExtTextOutW", 8 },
        { "gdi32.dll", "Rectangle", 5 }, { "gdi32.dll", "CreatePen", 3 }, { "gdi32.dll", "GetPixel", 3 },
        { "gdi32.dll", "SetPixel", 4 }, { "imm32.dll", "ImmGetContext", 1 }, { "imm32.dll", "ImmReleaseContext", 2 },
    };
    uint32_t zero[16] = { 0 };
    for (size_t i = 0; i < sizeof sig / sizeof sig[0]; i++) {
        const struct rl_export *e = rl_builtin_lookup(sig[i].dll, sig[i].name, 0);
        CHECKX(e != NULL, "%s!%s", sig[i].dll, sig[i].name);
        if (!e)
            continue;
        int popped = -1;
        raw_call(e->addr, sig[i].args, zero, &popped);
        CHECKX(popped == 4 * sig[i].args, "%s!%s popped %d, want %d", sig[i].dll, sig[i].name, popped, 4 * sig[i].args);
    }
    /* comctl32 ordinal 17 */
    const struct rl_export *e = rl_builtin_lookup("comctl32.dll", NULL, 17);
    CHECK(e && e->name && !strcmp(e->name, "InitCommonControls"));
    /* Undo the zero-argument calls' side effects. */
    p_ShowCursor(TRUE);
    p_CloseClipboard();
    MSG m;
    while (p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
        ;
}

/* ==================================================================== */
/* Classes                                                               */
/* ==================================================================== */

#define MAXLOG 128
static struct { HWND hwnd; UINT msg; WPARAM wp; LPARAM lp; } msglog[MAXLOG];
static int nlog, logging;
static LPVOID seen_create_param;
static LRESULT nccreate_result = TRUE, create_result = 0;

static void log_msg(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (logging && nlog < MAXLOG && m != WM_SETCURSOR && m != WM_NCHITTEST)
        msglog[nlog++] = (typeof(msglog[0])){ h, m, w, l };
}

static int log_find(UINT m, int from)
{
    for (int i = from; i < nlog; i++)
        if (msglog[i].msg == m)
            return i;
    return -1;
}

static LRESULT CALLBACK test_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    log_msg(h, m, w, l);
    if (m == WM_NCCREATE) {
        seen_create_param = ((CREATESTRUCTW *)l)->lpCreateParams;
        if (!nccreate_result)
            return FALSE;
    }
    if (m == WM_CREATE)
        return create_result;
    return p_DefWindowProcW(h, m, w, l);
}

static void test_classes(void)
{
    WNDCLASSEXW wc = { sizeof wc };
    wc.lpfnWndProc = test_proc;
    wc.cbWndExtra = 8;
    wc.cbClsExtra = 4;
    wc.lpszClassName = W("TestClass");
    wc.hInstance = (HINSTANCE)0x400000;
    ATOM a = p_RegisterClassExW(&wc);
    CHECK(a >= 0xC000);
    rl_set_last_error(0);
    CHECK(p_RegisterClassExW(&wc) == 0 && rl_get_last_error() == ERROR_CLASS_ALREADY_EXISTS);
    WNDCLASSEXW out = { sizeof out };
    CHECK(p_GetClassInfoExW((HINSTANCE)0x400000, W("testclass"), &out) == a);
    CHECK(out.lpfnWndProc == test_proc && out.cbWndExtra == 8 && out.cbClsExtra == 4);
    rl_set_last_error(0);
    CHECK(!p_GetClassInfoExW(NULL, W("NoSuchClass"), &out) && rl_get_last_error() == ERROR_CLASS_DOES_NOT_EXIST);
    /* System classes, as Window.dll subclasses them. */
    static const WCHAR *sys[] = { W("LISTBOX"), W("STATIC"), W("EDIT"), W("COMBOBOX"), W("BUTTON"),
                                  W("msctls_trackbar32"), W("msctls_progress32") };
    for (size_t i = 0; i < sizeof sys / sizeof sys[0]; i++) {
        WNDCLASSEXW s = { sizeof s };
        CHECK(p_GetClassInfoExW(NULL, sys[i], &s) != 0);
        CHECK(s.lpfnWndProc != NULL && s.lpszMenuName == NULL);
    }
    WNDCLASSEXA sa = { sizeof sa };
    CHECK(p_GetClassInfoExA(NULL, "EDIT", &sa) && sa.lpfnWndProc && sa.lpszMenuName == NULL);
    /* A class (A) registered on top of EDIT */
    sa.lpszClassName = "TestEditA";
    sa.hInstance = (HINSTANCE)0x400000;
    CHECK(p_RegisterClassExA(&sa) != 0);
    /* RegisterWindowMessage: same string, same id, case-insensitive */
    UINT m1 = p_RegisterWindowMessageW(W("UnrealNidMessage")), m2 = p_RegisterWindowMessageA("unrealnidmessage");
    CHECK(m1 >= 0xC000 && m1 == m2);
    CHECK(p_RegisterWindowMessageA("Other") != m1);
}

/* ==================================================================== */
/* Creation and destruction                                              */
/* ==================================================================== */

static int seq_is(const UINT *want, int n)
{
    int j = 0;
    for (int i = 0; i < nlog && j < n; i++)
        if (msglog[i].msg == want[j])
            j++;
        else if (msglog[i].msg != WM_GETTEXT && msglog[i].msg != WM_NCPAINT && msglog[i].msg != WM_ERASEBKGND &&
                 msglog[i].msg != WM_STYLECHANGING && msglog[i].msg != WM_PAINT)
            return 0;
    return j == n;
}

static void dump_log(void)
{
    for (int i = 0; i < nlog; i++)
        printf("    %p %04x %08x %08x\n", msglog[i].hwnd, msglog[i].msg, msglog[i].wp, (unsigned)msglog[i].lp);
}

static void test_create(void)
{
    /* Invisible top-level window */
    nlog = 0;
    logging = 1;
    HWND h = p_CreateWindowExW(0, W("TestClass"), W("Title"), WS_OVERLAPPEDWINDOW, 10, 20, 200, 100, NULL, NULL,
                               (HINSTANCE)0x400000, (LPVOID)0x1234);
    logging = 0;
    CHECK(h != NULL && p_IsWindow(h));
    CHECK(seen_create_param == (LPVOID)0x1234);
    static const UINT inv[] = { WM_GETMINMAXINFO, WM_NCCREATE, WM_NCCALCSIZE, WM_CREATE, WM_SIZE, WM_MOVE };
    CHECK(seq_is(inv, 6) && nlog == 6);
    if (!(seq_is(inv, 6) && nlog == 6))
        dump_log();
    int i = log_find(WM_SIZE, 0);
    CHECK(i >= 0 && msglog[i].wp == SIZE_RESTORED && msglog[i].lp == MAKELPARAM(200, 100));
    i = log_find(WM_MOVE, 0);
    CHECK(i >= 0 && msglog[i].lp == MAKELPARAM(10, 20));
    WCHAR t[32];
    CHECK(p_GetWindowTextW(h, t, 32) == 5 && weq(t, W("Title")));
    char ta[32];
    CHECK(p_GetWindowTextA(h, ta, 32) == 5 && !strcmp(ta, "Title"));
    CHECK(!p_IsWindowVisible(h));
    RECT r;
    CHECK(p_GetWindowRect(h, &r) && r.left == 10 && r.top == 20 && r.right == 210 && r.bottom == 120);
    CHECK(p_GetClientRect(h, &r) && r.left == 0 && r.top == 0 && r.right == 200 && r.bottom == 100);
    CHECK((p_GetWindowLongW(h, GWL_STYLE) & (WS_CAPTION | WS_CLIPSIBLINGS)) == (WS_CAPTION | WS_CLIPSIBLINGS));

    /* Showing it: activation and focus (it had its WM_SIZE/WM_MOVE). */
    nlog = 0;
    logging = 1;
    CHECK(p_ShowWindow(h, SW_SHOW) == FALSE);
    logging = 0;
    static const UINT show[] = { WM_SHOWWINDOW, WM_WINDOWPOSCHANGING, WM_ACTIVATEAPP, WM_NCACTIVATE, WM_ACTIVATE,
                                 WM_SETFOCUS, WM_WINDOWPOSCHANGED };
    CHECK(seq_is(show, 7) && log_find(WM_SIZE, 0) < 0);
    if (!seq_is(show, 7))
        dump_log();
    i = log_find(WM_ACTIVATE, 0);
    CHECK(i >= 0 && msglog[i].wp == WA_ACTIVE && msglog[i].lp == 0);
    i = log_find(WM_ACTIVATEAPP, 0);
    CHECK(i >= 0 && msglog[i].wp == TRUE);
    CHECK(p_IsWindowVisible(h) && p_GetActiveWindow() == h && p_GetFocus() == h && p_GetForegroundWindow() == h);
    CHECK(p_ShowWindow(h, SW_SHOW) == TRUE);
    DWORD pid = 0;
    CHECK(p_GetWindowThreadProcessId(h, &pid) == rl_teb()->UniqueThread && pid == (DWORD)getpid());

    /* Created visible: show, activation, then size and move. */
    nlog = 0;
    logging = 1;
    HWND v = p_CreateWindowExW(0, W("TestClass"), NULL, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 30, 30, NULL, NULL,
                               NULL, NULL);
    logging = 0;
    /* (the first WM_NCACTIVATE/WM_ACTIVATE pair deactivates h) */
    static const UINT vis[] = { WM_GETMINMAXINFO, WM_NCCREATE, WM_NCCALCSIZE, WM_CREATE, WM_SHOWWINDOW,
                                WM_WINDOWPOSCHANGING, WM_NCACTIVATE, WM_ACTIVATE, WM_NCACTIVATE, WM_ACTIVATE,
                                WM_KILLFOCUS, WM_SETFOCUS, WM_WINDOWPOSCHANGED, WM_SIZE, WM_MOVE };
    CHECK(v && seq_is(vis, 15));
    if (!seq_is(vis, 15))
        dump_log();
    CHECK(log_find(WM_ACTIVATEAPP, 0) < 0);   /* same application */
    CHECK(p_GetActiveWindow() == v && p_GetFocus() == v);
    /* h was deactivated: WM_NCACTIVATE FALSE, WM_ACTIVATE WA_INACTIVE, WM_KILLFOCUS */
    i = log_find(WM_ACTIVATE, 0);
    CHECK(i >= 0 && msglog[i].hwnd == h && msglog[i].wp == WA_INACTIVE && (HWND)msglog[i].lp == v);
    p_DestroyWindow(v);
    CHECK(p_GetActiveWindow() == h);

    /* WM_NCCREATE returning FALSE and WM_CREATE returning -1 abort. */
    nccreate_result = FALSE;
    CHECK(p_CreateWindowExW(0, W("TestClass"), NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL) == NULL);
    nccreate_result = TRUE;
    create_result = -1;
    nlog = 0;
    logging = 1;
    CHECK(p_CreateWindowExW(0, W("TestClass"), NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL) == NULL);
    logging = 0;
    create_result = 0;
    CHECK(log_find(WM_DESTROY, 0) >= 0 && log_find(WM_NCDESTROY, 0) > log_find(WM_DESTROY, 0));

    /* Child windows and destruction order */
    HWND c = p_CreateWindowExW(0, W("TestClass"), W("Child"), WS_CHILD | WS_VISIBLE, 5, 6, 50, 40, h, (HMENU)77,
                               NULL, NULL);
    CHECK(c && p_GetParent(c) == h && p_GetDlgCtrlID(c) == 77 && p_IsWindowVisible(c));
    POINT pt = { 1, 2 };
    CHECK(p_ClientToScreen(c, &pt) && pt.x == 10 + 5 + 1 && pt.y == 20 + 6 + 2);
    CHECK(p_ScreenToClient(c, &pt) && pt.x == 1 && pt.y == 2);
    POINT pts[2] = { { 0, 0 }, { 3, 3 } };
    int mw = p_MapWindowPoints(c, h, pts, 2);
    CHECK(pts[0].x == 5 && pts[0].y == 6 && pts[1].x == 8 && LOWORD(mw) == 5 && HIWORD(mw) == 6);
    CHECK(p_FindWindowExW(h, NULL, W("TestClass"), W("Child")) == c);
    CHECK(p_FindWindowExA(NULL, NULL, "TestClass", "Title") == h);
    CHECK(p_FindWindowExW(NULL, NULL, W("NoSuchClass"), NULL) == NULL);
    HWND gc = p_CreateWindowExW(0, W("TestClass"), NULL, WS_CHILD, 0, 0, 5, 5, c, (HMENU)78, NULL, NULL);
    CHECK(gc != NULL);
    nlog = 0;
    logging = 1;
    CHECK(p_DestroyWindow(h));
    logging = 0;
    /* parent WM_DESTROY first, then children; WM_NCDESTROY children first */
    int pd = -1, cd = -1, gd = -1, pn = -1, cn = -1, gn = -1;
    for (int k = 0; k < nlog; k++) {
        if (msglog[k].msg == WM_DESTROY)
            *(msglog[k].hwnd == h ? &pd : msglog[k].hwnd == c ? &cd : &gd) = k;
        if (msglog[k].msg == WM_NCDESTROY)
            *(msglog[k].hwnd == h ? &pn : msglog[k].hwnd == c ? &cn : &gn) = k;
    }
    CHECK(pd >= 0 && pd < cd && cd < gd && gd < gn && gn < cn && cn < pn);
    CHECK(!p_IsWindow(h) && !p_IsWindow(c) && !p_IsWindow(gc));
    CHECK(p_GetActiveWindow() == NULL && p_GetFocus() == NULL);
    rl_set_last_error(0);
    CHECK(!p_DestroyWindow(h) && rl_get_last_error() == ERROR_INVALID_WINDOW_HANDLE);
}

/* ==================================================================== */
/* Window longs, subclassing, properties, text, controls                 */
/* ==================================================================== */

static WNDPROC old_proc;
static int sub_calls;
static char sub_text[64];

/* An ANSI subclass procedure: sees WM_SETTEXT as char*. */
static LRESULT CALLBACK sub_proc_a(HWND h, UINT m, WPARAM w, LPARAM l)
{
    sub_calls++;
    if (m == WM_SETTEXT && l)
        snprintf(sub_text, sizeof sub_text, "%s", (const char *)l);
    if (m == WM_USER + 5)
        return 99;
    return p_CallWindowProcA(old_proc, h, m, w, l);
}

static BOOL CALLBACK enum_proc(HWND h, LPARAM lp)
{
    (*(int *)lp)++;
    return TRUE;
}

static void test_longs(void)
{
    HWND h = p_CreateWindowExW(0, W("TestClass"), W("L"), WS_OVERLAPPED, 0, 0, 50, 50, NULL, NULL, NULL, NULL);
    CHECK(h != NULL);
    CHECK(p_SetWindowLongW(h, GWL_USERDATA, 0x55) == 0 && p_GetWindowLongW(h, GWL_USERDATA) == 0x55);
    CHECK(p_SetWindowLongW(h, 4, 0x66) == 0 && p_GetWindowLongW(h, 4) == 0x66);
    rl_set_last_error(0);
    CHECK(p_GetWindowLongW(h, 8) == 0 && rl_get_last_error() == ERROR_INVALID_INDEX);
    CHECK((WNDPROC)p_GetWindowLongW(h, GWL_WNDPROC) == test_proc);
    CHECK(p_GetWindowLongW(h, GWL_HWNDPARENT) == 0);
    /* Subclass with an ANSI proc */
    old_proc = (WNDPROC)p_SetWindowLongA(h, GWL_WNDPROC, (LONG)(uintptr_t)sub_proc_a);
    CHECK(old_proc == test_proc);
    CHECK(p_SendMessageW(h, WM_USER + 5, 0, 0) == 99 && sub_calls == 1);
    CHECK(p_SendMessageW(h, WM_SETTEXT, 0, (LPARAM)W("Wide text")) == TRUE);
    CHECK(!strcmp(sub_text, "Wide text"));
    WCHAR t[32];
    CHECK(p_GetWindowTextW(h, t, 32) == 9 && weq(t, W("Wide text")));
    CHECK(p_SetWindowTextA(h, "ansi") && !strcmp(sub_text, "ansi"));
    CHECK(p_GetWindowTextW(h, t, 32) == 4 && weq(t, W("ansi")));
    /* Properties: strings and atoms, A and W */
    CHECK(p_SetPropW(h, W("IsBrowser"), (HANDLE)7) && p_GetPropW(h, W("isbrowser")) == (HANDLE)7);
    CHECK(p_GetPropA(h, "IsBrowser") == (HANDLE)7);
    CHECK(p_SetPropA(h, "Other", (HANDLE)8) && p_GetPropW(h, W("Other")) == (HANDLE)8);
    CHECK(p_RemovePropW(h, W("IsBrowser")) == (HANDLE)7 && p_GetPropW(h, W("IsBrowser")) == NULL);
    UINT atom = p_RegisterWindowMessageW(W("PropAtom"));
    CHECK(p_SetPropW(h, (LPCWSTR)(uintptr_t)atom, (HANDLE)9) && p_GetPropW(h, W("PropAtom")) == (HANDLE)9);
    /* Built-in controls */
    HWND edit = p_CreateWindowExW(0, W("EDIT"), W("abc"), WS_CHILD | ES_MULTILINE, 0, 0, 40, 20, h, (HMENU)5, NULL, NULL);
    CHECK(edit != NULL);
    CHECK(p_SendMessageW(edit, WM_GETTEXTLENGTH, 0, 0) == 3);
    p_SendMessageW(edit, EM_SETSEL, 3, 3);
    p_SendMessageW(edit, EM_REPLACESEL, 0, (LPARAM)W("\r\nline2"));
    CHECK(p_SendMessageW(edit, EM_GETLINECOUNT, 0, 0) == 2);
    CHECK(p_SendMessageW(edit, EM_LINEINDEX, 1, 0) == 5);
    char buf[32];
    CHECK(p_SendMessageA(edit, WM_GETTEXT, sizeof buf, (LPARAM)buf) == 10 && !strcmp(buf, "abc\r\nline2"));
    HWND list = p_CreateWindowExW(0, W("LISTBOX"), NULL, WS_CHILD | LBS_SORT, 0, 0, 40, 40, h, (HMENU)6, NULL, NULL);
    CHECK(p_SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)W("pear")) == 0);
    CHECK(p_SendMessageA(list, LB_ADDSTRING, 0, (LPARAM)"apple") == 0);
    CHECK(p_SendMessageW(list, LB_GETCOUNT, 0, 0) == 2);
    CHECK(p_SendMessageA(list, LB_GETTEXT, 1, (LPARAM)buf) == 4 && !strcmp(buf, "pear"));
    CHECK(p_SendMessageW(list, LB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)W("APPLE")) == 0);
    HWND combo = p_CreateWindowExW(0, W("COMBOBOX"), NULL, WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 40, 40, h, (HMENU)7, NULL, NULL);
    p_SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)W("one"));
    p_SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)W("two"));
    CHECK(p_SendMessageW(combo, CB_SETCURSEL, 1, 0) == 1 && p_SendMessageW(combo, CB_GETCURSEL, 0, 0) == 1);
    CHECK(p_GetWindowTextW(combo, t, 32) == 3 && weq(t, W("two")));
    HWND btn = p_CreateWindowExW(0, W("BUTTON"), W("B"), WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 10, 10, h, (HMENU)8, NULL, NULL);
    CHECK(p_SendMessageW(btn, BM_GETCHECK, 0, 0) == 0);
    p_SendMessageW(btn, BM_SETCHECK, BST_CHECKED, 0);
    CHECK(p_SendMessageW(btn, BM_GETCHECK, 0, 0) == BST_CHECKED);
    /* An A class registered over EDIT with the EDIT super proc */
    WNDCLASSEXA sa = { sizeof sa };
    CHECK(p_GetClassInfoExA((HINSTANCE)0x400000, "TestEditA", &sa));
    HWND e2 = p_CreateWindowExA(0, "TestEditA", "xyz", WS_CHILD, 0, 0, 10, 10, h, (HMENU)9, (HINSTANCE)0x400000, NULL);
    CHECK(e2 && p_GetWindowTextW(e2, t, 32) == 3 && weq(t, W("xyz")));
    WCHAR cn[32];
    CHECK(p_GetClassNameW(e2, cn, 32) == 9 && weq(cn, W("TestEditA")));
    int count = 0;
    CHECK(p_EnumChildWindows(h, enum_proc, (LPARAM)&count) && count == 5);
    /* Enable/disable */
    CHECK(p_EnableWindow(btn, FALSE) == FALSE && !p_IsWindowEnabled(btn) && p_EnableWindow(btn, TRUE) == TRUE);
    /* SetParent */
    CHECK(p_SetParent(btn, NULL) == h && p_GetParent(btn) != h);
    CHECK(p_SetParent(btn, h) == p_GetDesktopWindow());
    /* SendMessageTimeout */
    DWORD_PTR res = 0;
    CHECK(p_SendMessageTimeoutW(h, WM_USER + 5, 0, 0, SMTO_ABORTIFHUNG, 100, &res) && res == 99);
    p_DestroyWindow(h);
}

/* ==================================================================== */
/* Messages                                                              */
/* ==================================================================== */

static void test_messages(void)
{
    HWND a = p_CreateWindowExW(0, W("TestClass"), NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    HWND b = p_CreateWindowExW(0, W("TestClass"), NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    MSG m;
    while (p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
        ;
    CHECK(!p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE));
    p_PostMessageW(a, WM_USER + 1, 1, 2);
    p_PostMessageW(b, WM_USER + 2, 3, 4);
    p_PostMessageW(a, WM_USER + 3, 5, 6);
    CHECK(p_PostThreadMessageA(rl_teb()->UniqueThread, WM_USER + 4, 7, 8));
    p_PostQuitMessage(33);
    /* PM_NOREMOVE leaves it */
    CHECK(p_PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE) && m.message == WM_USER + 1 && m.hwnd == a);
    CHECK(p_PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE) && m.message == WM_USER + 1);
    /* hwnd filter */
    CHECK(p_PeekMessageW(&m, b, 0, 0, PM_REMOVE) && m.message == WM_USER + 2 && m.wParam == 3 && m.lParam == 4);
    /* range filter */
    CHECK(p_PeekMessageW(&m, NULL, WM_USER + 3, WM_USER + 3, PM_REMOVE) && m.message == WM_USER + 3);
    /* (HWND)-1: thread messages only */
    CHECK(p_PeekMessageW(&m, (HWND)(intptr_t)-1, 0, 0, PM_REMOVE) && m.message == WM_USER + 4 && m.hwnd == NULL);
    /* WM_QUIT only after the remaining posted message */
    CHECK(p_GetMessageW(&m, NULL, 0, 0) > 0 && m.message == WM_USER + 1);
    CHECK(p_GetMessageW(&m, NULL, 0, 0) == 0 && m.message == WM_QUIT && m.wParam == 33);
    CHECK(!p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE));
    CHECK(p_GetMessageTime() != 0);
    /* Dispatch */
    nlog = 0;
    logging = 1;
    p_PostMessageW(a, WM_USER + 9, 1, 2);
    CHECK(p_GetMessageW(&m, NULL, 0, 0) > 0);
    p_DispatchMessageW(&m);
    logging = 0;
    CHECK(nlog == 1 && msglog[0].msg == WM_USER + 9 && msglog[0].hwnd == a);
    /* WM_PAINT for invalid windows, after posted messages */
    p_ShowWindow(a, SW_SHOWNA);
    while (p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
        p_DispatchMessageW(&m);
    CHECK(!p_GetUpdateRect(a, NULL, FALSE));
    RECT r = { 1, 1, 4, 4 };
    p_InvalidateRect(a, &r, TRUE);
    RECT u;
    CHECK(p_GetUpdateRect(a, &u, FALSE) && u.left == 1 && u.right == 4);
    p_PostMessageW(a, WM_USER, 0, 0);
    CHECK(p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE) && m.message == WM_USER);
    CHECK(p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE) && m.message == WM_PAINT && m.hwnd == a);
    p_DispatchMessageW(&m);   /* DefWindowProc validates */
    CHECK(!p_GetUpdateRect(a, NULL, FALSE));
    CHECK(!p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE));
    /* UpdateWindow sends WM_PAINT directly */
    p_InvalidateRect(a, NULL, FALSE);
    nlog = 0;
    logging = 1;
    p_UpdateWindow(a);
    logging = 0;
    CHECK(log_find(WM_PAINT, 0) >= 0);
    /* Timers: WM_TIMER through GetMessage */
    CHECK(p_SetTimer(a, 5, 20, NULL) == 5);
    DWORD t0 = win_ticks();
    CHECK(p_GetMessageW(&m, NULL, 0, 0) > 0 && m.message == WM_TIMER && m.wParam == 5 && m.hwnd == a);
    CHECK(win_ticks() - t0 >= 15);
    CHECK(p_KillTimer(a, 5) && !p_KillTimer(a, 5));
    p_DestroyWindow(a);
    p_DestroyWindow(b);
    while (p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
        ;
}

static int timer_proc_calls;
static void CALLBACK timer_cb(HWND h, UINT m, UINT_PTR id, DWORD t) { timer_proc_calls++; }

static void test_translate(void)
{
    HWND h = p_CreateWindowExW(0, W("TestClass"), NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    MSG m;
    struct { int vk; int shift; WCHAR ch; } cases[] = {
        { 'A', 0, 'a' }, { 'A', 1, 'A' }, { '1', 1, '!' }, { '1', 0, '1' }, { VK_BACK, 0, 8 }, { VK_TAB, 0, 9 },
        { VK_RETURN, 0, 13 }, { VK_ESCAPE, 0, 27 }, { VK_SPACE, 0, ' ' }, { VK_OEM_MINUS, 1, '_' },
        { VK_OEM_2, 0, '/' }, { VK_NUMPAD0 + 7, 0, '7' },
    };
    BYTE ks[256] = { 0 };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        ks[VK_SHIFT] = cases[i].shift ? 0x80 : 0;
        /* The synchronous state the translation uses is set like this by
         * retrieving the shift key's own WM_KEYDOWN. */
        typedef BOOL (WINAPI *sks_t)(BYTE *);
        ((sks_t)need("user32.dll", "SetKeyboardState"))(ks);
        MSG k = { h, WM_KEYDOWN, (WPARAM)cases[i].vk, 0x00010001, 0, { 0, 0 } };
        CHECK(p_TranslateMessage(&k));
        CHECKX(p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE) && m.message == WM_CHAR && m.wParam == cases[i].ch,
               "vk %#x shift %d -> %#x", cases[i].vk, cases[i].shift, (unsigned)m.wParam);
    }
    MSG up = { h, WM_KEYUP, 'A', (LPARAM)0xC0010001, 0, { 0, 0 } };
    CHECK(p_TranslateMessage(&up) && !p_PeekMessageW(&m, NULL, 0, 0, PM_REMOVE));
    MSG other = { h, WM_USER, 0, 0, 0, { 0, 0 } };
    CHECK(!p_TranslateMessage(&other));
    WORD ch = 0;
    BYTE st[256] = { 0 };
    CHECK(p_ToAscii('Q', 0x10, st, &ch, 0) == 1 && ch == 'q');
    CHECK(p_MapVirtualKeyW('A', 0) == 0x1e && p_MapVirtualKeyW(0x1e, 1) == 'A' && p_MapVirtualKeyW('A', 2) == 'A');
    CHECK(p_MapVirtualKeyW(0x2a, 1) == VK_SHIFT && p_MapVirtualKeyW(0x36, 3) == VK_RSHIFT);
    BYTE zero[256] = { 0 };
    ((BOOL (WINAPI *)(BYTE *))need("user32.dll", "SetKeyboardState"))(zero);
    /* Timer callbacks run from DispatchMessage */
    UINT_PTR id = p_SetTimer(NULL, 0, 10, (void *)timer_cb);
    CHECK(id != 0);
    CHECK(p_GetMessageW(&m, NULL, 0, 0) > 0 && m.message == WM_TIMER && m.hwnd == NULL && m.wParam == id);
    p_DispatchMessageW(&m);
    CHECK(timer_proc_calls == 1);
    CHECK(p_KillTimer(NULL, id));
    p_DestroyWindow(h);
}

/* ==================================================================== */
/* Dialogs and resources                                                 */
/* ==================================================================== */

/* A small PE image with RT_STRING, RT_MENU and RT_DIALOG resources. */
static uint8_t res_image[0x3000];

struct rbuild { uint8_t *base; uint32_t at; };
static uint32_t rb_put(struct rbuild *b, const void *p, uint32_t n)
{
    uint32_t off = b->at;
    memcpy(b->base + 0x1000 + off, p, n);
    b->at += (n + 3) & ~3u;
    return off;
}
static uint32_t rb_dir(struct rbuild *b, uint32_t id, uint32_t target, int leaf)
{
    struct { uint32_t ch, ts; uint16_t ma, mi, named, ids; uint32_t name, off; } d = { 0, 0, 0, 0, 0, 1, id, target | (leaf ? 0 : 0x80000000u) };
    return rb_put(b, &d, sizeof d);
}

static void build_res_image(void)
{
    uint8_t *p = res_image;
    p[0] = 'M'; p[1] = 'Z';
    uint32_t lfanew = 0x40;
    memcpy(p + 0x3c, &lfanew, 4);
    memcpy(p + 0x40, "PE\0\0", 4);
    uint8_t *opt = p + 0x40 + 24;
    uint16_t magic = 0x10b;
    memcpy(opt, &magic, 2);
    uint32_t size_image = sizeof res_image, ndirs = 16, rva = 0x1000, rsize = 0x1000;
    memcpy(opt + 56, &size_image, 4);
    memcpy(opt + 92, &ndirs, 4);
    memcpy(opt + 96 + 16, &rva, 4);
    memcpy(opt + 96 + 20, &rsize, 4);

    struct rbuild b = { p, 0 };
    /* Root: three id entries; leave room and fill in afterwards. */
    uint32_t root = b.at;
    struct { uint32_t ch, ts; uint16_t ma, mi, named, ids; struct { uint32_t name, off; } e[3]; } rd;
    memset(&rd, 0, sizeof rd);
    rd.ids = 3;
    rb_put(&b, &rd, sizeof rd);

    /* String block 1 (ids 0..15): id 1 "Hello", id 3 "World!" */
    uint16_t strings[64], n = 0;
    strings[n++] = 0;                           /* id 0 */
    strings[n++] = 5; memcpy(&strings[n], u"Hello", 10); n += 5;
    strings[n++] = 0;                           /* id 2 */
    strings[n++] = 6; memcpy(&strings[n], u"World!", 12); n += 6;
    for (int i = 4; i < 16; i++)
        strings[n++] = 0;
    uint32_t sdata = rb_put(&b, strings, n * 2u);
    struct { uint32_t off, size, cp, res; } de = { 0x1000 + sdata, n * 2u, 0, 0 };
    uint32_t sde = rb_put(&b, &de, sizeof de);
    uint32_t slang = rb_dir(&b, 0x409, sde, 1);
    uint32_t sname = rb_dir(&b, 1, slang, 0);

    /* Menu 300: POPUP "&File" { "&Open" 101, SEPARATOR, "E&xit" 102 }, "&Help" 103 */
    uint8_t menu[256];
    uint32_t m = 0;
#define MW(v) do { uint16_t v_ = (uint16_t)(v); memcpy(menu + m, &v_, 2); m += 2; } while (0)
#define MS(s) do { memcpy(menu + m, u##s, sizeof(u##s)); m += sizeof(u##s); } while (0)
    MW(0); MW(0);
    MW(0x10); MS("&File");
    MW(0); MW(101); MS("&Open");
    MW(0); MW(0); MS("");
    MW(0x80); MW(102); MS("E&xit");
    MW(0x80); MW(103); MS("&Help");
    uint32_t mdata = rb_put(&b, menu, m);
    de = (typeof(de)){ 0x1000 + mdata, m, 0, 0 };
    uint32_t mde = rb_put(&b, &de, sizeof de);
    uint32_t mlang = rb_dir(&b, 0x409, mde, 1);
    uint32_t mname = rb_dir(&b, 300, mlang, 0);

    /* Dialog 200: DS_SETFONT, "Test", BUTTON 1 "OK", EDIT 100 "IDC_Name" */
    uint8_t dlg[256];
    uint32_t d = 0;
    memset(dlg, 0, sizeof dlg);
    uint32_t style = WS_POPUP | WS_CAPTION | DS_SETFONT, ex = 0;
    memcpy(dlg + d, &style, 4); d += 4;
    memcpy(dlg + d, &ex, 4); d += 4;
    uint16_t cnt = 2; memcpy(dlg + d, &cnt, 2); d += 2;
    int16_t geo[4] = { 0, 0, 100, 50 }; memcpy(dlg + d, geo, 8); d += 8;
    uint16_t zero = 0;
    memcpy(dlg + d, &zero, 2); d += 2;          /* menu */
    memcpy(dlg + d, &zero, 2); d += 2;          /* class */
    memcpy(dlg + d, u"Test", 10); d += 10;      /* title */
    uint16_t pt = 8; memcpy(dlg + d, &pt, 2); d += 2;
    memcpy(dlg + d, u"MS Sans Serif", 28); d += 28;
    for (int item = 0; item < 2; item++) {
        d = (d + 3) & ~3u;
        uint32_t ist = WS_CHILD | WS_VISIBLE | (item ? WS_TABSTOP : 0), iex = 0;
        memcpy(dlg + d, &ist, 4); d += 4;
        memcpy(dlg + d, &iex, 4); d += 4;
        int16_t ig[4] = { 5, (int16_t)(5 + 20 * item), 40, 14 }; memcpy(dlg + d, ig, 8); d += 8;
        uint16_t id = item ? 100 : 1; memcpy(dlg + d, &id, 2); d += 2;
        uint16_t cls[2] = { 0xffff, (uint16_t)(item ? 0x81 : 0x80) }; memcpy(dlg + d, cls, 4); d += 4;
        if (item) { memcpy(dlg + d, u"IDC_Name", 18); d += 18; }
        else { memcpy(dlg + d, u"OK", 6); d += 6; }
        memcpy(dlg + d, &zero, 2); d += 2;      /* creation data */
    }
    uint32_t ddata = rb_put(&b, dlg, d);
    de = (typeof(de)){ 0x1000 + ddata, d, 0, 0 };
    uint32_t dde = rb_put(&b, &de, sizeof de);
    uint32_t dlang = rb_dir(&b, 0x409, dde, 1);
    uint32_t dname = rb_dir(&b, 200, dlang, 0);

    rd.e[0].name = 4; rd.e[0].off = mname | 0x80000000u;
    rd.e[1].name = 5; rd.e[1].off = dname | 0x80000000u;
    rd.e[2].name = 6; rd.e[2].off = sname | 0x80000000u;
    memcpy(p + 0x1000 + root, &rd, sizeof rd);
}

static int dlg_init_calls, dlg_items_ok;
static LPARAM dlg_param;

static INT_PTR CALLBACK dlg_proc_end(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INITDIALOG) {
        dlg_init_calls++;
        dlg_param = l;
        HWND ok = p_GetDlgItem(h, 1), ed = p_GetDlgItem(h, 100);
        WCHAR t[32];
        dlg_items_ok = ok && ed && p_GetWindowTextW(ed, t, 32) == 8 && weq(t, W("IDC_Name")) &&
                       p_GetDlgCtrlID(ed) == 100 && (HWND)w == ed;
        p_EndDialog(h, 42);
        return TRUE;
    }
    return FALSE;
}

static INT_PTR CALLBACK dlg_proc_keep(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INITDIALOG)
        dlg_init_calls++;
    return FALSE;
}

/* Maps a game DLL's sections the way the loader does (for its resources). */
static uint8_t *map_dll(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *file = malloc((size_t)n);
    if (fread(file, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(file);
        return NULL;
    }
    fclose(f);
    uint32_t lfanew, size_image, size_hdr;
    memcpy(&lfanew, file + 0x3c, 4);
    uint8_t *nt = file + lfanew;
    uint16_t nsec, optsz;
    memcpy(&nsec, nt + 6, 2);
    memcpy(&optsz, nt + 20, 2);
    memcpy(&size_image, nt + 24 + 56, 4);
    memcpy(&size_hdr, nt + 24 + 60, 4);
    uint8_t *img = calloc(1, size_image);
    memcpy(img, file, size_hdr);
    for (int i = 0; i < nsec; i++) {
        uint8_t *s = nt + 24 + optsz + 40 * i;
        uint32_t vs, va, rs, rp;
        memcpy(&vs, s + 8, 4); memcpy(&va, s + 12, 4); memcpy(&rs, s + 16, 4); memcpy(&rp, s + 20, 4);
        if (rs && rp + rs <= (uint32_t)n && va + rs <= size_image)
            memcpy(img + va, file + rp, rs < vs || !vs ? rs : vs);
    }
    free(file);
    return img;
}

static int wizard_ok;
static INT_PTR CALLBACK wizard_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INITDIALOG) {
        WCHAR t[32], cn[32];
        HWND next = p_GetDlgItem(h, 1004), holder = p_GetDlgItem(h, 1061);
        wizard_ok = next && holder && p_GetDlgItem(h, 2) && p_GetDlgItem(h, 3) && p_GetDlgItem(h, 1005) &&
                    p_GetWindowTextW(next, t, 32) > 0 && weq(t, W("&Next >")) && p_GetClassNameW(next, cn, 32) &&
                    weq(cn, W("Button")) && p_GetClassNameW(holder, cn, 32) && weq(cn, W("Static"));
    }
    return FALSE;
}

static void test_dialogs(void)
{
    build_res_image();
    HINSTANCE inst = (HINSTANCE)res_image;
    /* Strings */
    WCHAR s[32];
    CHECK(p_LoadStringW(inst, 1, s, 32) == 5 && weq(s, W("Hello")));
    CHECK(p_LoadStringW(inst, 3, s, 4) == 3 && weq(s, W("Wor")));
    LPCWSTR ro = NULL;
    CHECK(p_LoadStringW(inst, 3, (LPWSTR)&ro, 0) == 6 && ro && !memcmp(ro, u"World!", 12));
    CHECK(p_LoadStringW(inst, 2, s, 32) == 0 && s[0] == 0);
    CHECK(p_LoadStringW(inst, 77, s, 32) == 0 && s[0] == 0);
    char a[32];
    CHECK(p_LoadStringA(inst, 1, a, 32) == 5 && !strcmp(a, "Hello"));
    /* Menus */
    HMENU menu = p_LoadMenuW(inst, (LPCWSTR)(uintptr_t)300);
    CHECK(menu && p_GetMenuItemCount(menu) == 2);
    HMENU file = p_GetSubMenu(menu, 0);
    CHECK(file && p_GetMenuItemCount(file) == 3);
    CHECK(p_GetMenuState(menu, 101, 0) == 0 && p_GetMenuState(menu, 0, 0x400) == ((3 << 8) | 0x10));
    CHECK(p_GetMenuState(file, 1, 0x400) & 0x800);
    CHECK(p_CheckMenuItem(menu, 102, 8) == 0 && p_CheckMenuItem(menu, 102, 0) == 8);
    CHECK(p_GetMenuState(menu, 999, 0) == (UINT)-1 && p_CheckMenuItem(menu, 999, 8) == (DWORD)-1);
    MENUITEMINFOW mi = { sizeof mi, 0x10 /* MIIM_TYPE */ };
    WCHAR mt[32];
    mi.dwTypeData = mt;
    mi.cch = 32;
    CHECK(p_GetMenuItemInfoW(menu, 1, TRUE, &mi) && mi.cch == 5 && weq(mt, W("&Help")));
    mi.dwTypeData = (LPWSTR)W("Hilfe");
    CHECK(p_SetMenuItemInfoW(menu, 1, TRUE, &mi));
    mi.dwTypeData = mt;
    mi.cch = 32;
    CHECK(p_GetMenuItemInfoW(menu, 103, FALSE, &mi) && weq(mt, W("Hilfe")));
    CHECK(p_DeleteMenu(menu, 102, 0) && p_GetMenuItemCount(file) == 2);
    HMENU empty = p_LoadMenuW(inst, (LPCWSTR)(uintptr_t)999);
    CHECK(empty && p_GetMenuItemCount(empty) == 0);
    HMENU pop = p_CreatePopupMenu();
    CHECK(p_AppendMenuW(pop, 0, 5, W("Five")) && p_GetMenuItemCount(pop) == 1);
    /* Modal dialog that ends during WM_INITDIALOG */
    dlg_init_calls = 0;
    CHECK(p_DialogBoxParamW(inst, (LPCWSTR)(uintptr_t)200, NULL, dlg_proc_end, 0x77) == 42);
    CHECK(dlg_init_calls == 1 && dlg_param == 0x77 && dlg_items_ok);
    /* ... and one that does not: IDCANCEL */
    CHECK(p_DialogBoxParamW(inst, (LPCWSTR)(uintptr_t)200, NULL, dlg_proc_keep, 0) == IDCANCEL);
    CHECK(dlg_init_calls == 2);
    rl_set_last_error(0);
    CHECK(p_DialogBoxParamW(inst, (LPCWSTR)(uintptr_t)201, NULL, dlg_proc_keep, 0) == -1);
    /* Modeless */
    HWND d = p_CreateDialogParamW(inst, (LPCWSTR)(uintptr_t)200, NULL, dlg_proc_keep, 0);
    CHECK(d != NULL && !p_IsWindowVisible(d) && p_GetFocus() == NULL);
    HWND ed = p_GetDlgItem(d, 100);
    CHECK(ed && p_SetDlgItemTextW(d, 100, W("new")) && p_GetWindowTextW(ed, s, 32) == 3 && weq(s, W("new")));
    CHECK(p_CheckDlgButton(d, 1, BST_CHECKED) && p_IsDlgButtonChecked(d, 1) == BST_CHECKED);
    HWND ph = p_GetDlgItem(d, 999);
    CHECK(ph != NULL && p_GetDlgItem(d, 999) == ph);
    CHECK((DLGPROC)p_GetWindowLongW(d, DWL_DLGPROC) == dlg_proc_keep);
    p_DestroyWindow(d);
    /* The game's wizard dialog template (Window.dll resource 104). */
    uint8_t *img = map_dll("/game/System/Window.dll");
    if (img) {
        CHECK(p_DialogBoxParamW((HINSTANCE)img, (LPCWSTR)(uintptr_t)104, NULL, wizard_proc, 0) == IDCANCEL);
        CHECK(wizard_ok);
        HMENU gm = p_LoadMenuW((HINSTANCE)img, (LPCWSTR)(uintptr_t)117);
        CHECK(gm && p_GetMenuItemCount(gm) > 0);
        free(img);
    } else {
        printf("note: /game/System/Window.dll not found, skipping the wizard template test\n");
    }
}

/* ==================================================================== */
/* GDI (memory)                                                          */
/* ==================================================================== */

static HBITMAP make_dib(int w, int h, int bpp, int topdown, int bitfields565, void **bits)
{
    struct { BITMAPINFOHEADER h; DWORD masks[3]; RGBQUAD pal[256]; } bi;
    memset(&bi, 0, sizeof bi);
    bi.h.biSize = sizeof bi.h;
    bi.h.biWidth = w;
    bi.h.biHeight = topdown ? -h : h;
    bi.h.biPlanes = 1;
    bi.h.biBitCount = (WORD)bpp;
    bi.h.biCompression = bitfields565 ? BI_BITFIELDS : BI_RGB;
    if (bitfields565) {
        bi.masks[0] = 0xf800; bi.masks[1] = 0x07e0; bi.masks[2] = 0x001f;
    }
    if (bpp == 8) {
        /* palette in place of the masks */
        RGBQUAD *pal = (RGBQUAD *)bi.masks;
        for (int i = 0; i < 256; i++)
            pal[i] = (RGBQUAD){ (BYTE)i, (BYTE)(255 - i), 0x40, 0 };
    }
    return p_CreateDIBSection(NULL, (BITMAPINFO *)&bi, DIB_RGB_COLORS, bits, NULL, 0);
}

static void test_gdi(void)
{
    HDC mem = p_CreateCompatibleDC(NULL);
    CHECK(mem != NULL);
    void *bits = NULL;
    HBITMAP dib = make_dib(8, 4, 32, 1, 0, &bits);
    CHECK(dib && bits);
    uint32_t *px = bits;
    for (int i = 0; i < 32; i++)
        px[i] = 0x00102030u + (uint32_t)i;
    HGDIOBJ def = p_SelectObject(mem, dib);
    CHECK(def != NULL && def == gdi_default_bitmap());
    BITMAP bm;
    CHECK(p_GetObjectW(def, sizeof bm, &bm) == sizeof bm && bm.bmWidth == 1 && bm.bmBitsPixel == 1);
    DIBSECTION ds;
    CHECK(p_GetObjectW(dib, sizeof ds, &ds) == sizeof ds && ds.dsBm.bmWidth == 8 && ds.dsBm.bmHeight == 4 &&
          ds.dsBm.bmBits == bits && ds.dsBm.bmWidthBytes == 32 && ds.dsBmih.biBitCount == 32);
    CHECK(p_GetPixel(mem, 1, 0) == 0x00312010u);   /* BGRX 0x00102031 is COLORREF 0x312010 */
    CHECK(p_SetPixel(mem, 2, 1, 0x00ccbbaa) == 0x00ccbbaa && px[8 + 2] == 0x00aabbccu);
    CHECK(p_SelectObject(mem, dib) == dib);
    /* A bitmap selected into one DC cannot go into another */
    HDC mem2 = p_CreateCompatibleDC(NULL);
    CHECK(p_SelectObject(mem2, dib) == NULL);
    /* 16 bpp 565 bottom-up and 555 */
    void *b16 = NULL;
    HBITMAP d565 = make_dib(4, 2, 16, 0, 1, &b16);
    CHECK(p_SelectObject(mem2, d565) != NULL);
    uint16_t *p16 = b16;
    p16[0] = 0xf800;   /* memory row 0 = bottom row: (0,1) red */
    CHECK(p_GetPixel(mem2, 0, 1) == 0x0000ff && p_GetPixel(mem2, 0, 0) == 0);
    /* mem -> mem blit with conversion 32 -> 565 */
    px[0] = 0x0000ff00;   /* green at (0,0) */
    CHECK(p_BitBlt(mem2, 1, 0, 2, 1, mem, 0, 0, SRCCOPY));
    uint16_t top_row1 = p16[4 + 1];   /* bottom-up: row 0 of the image is memory row 1 */
    CHECK(top_row1 == 0x07e0);
    /* StretchBlt 2x */
    HDC mem3 = p_CreateCompatibleDC(NULL);
    void *b3;
    HBITMAP d3 = make_dib(16, 8, 32, 1, 0, &b3);
    p_SelectObject(mem3, d3);
    CHECK(p_StretchBlt(mem3, 0, 0, 16, 8, mem, 0, 0, 8, 4, SRCCOPY));
    CHECK(((uint32_t *)b3)[0] == 0x0000ff00 && ((uint32_t *)b3)[1] == 0x0000ff00 && ((uint32_t *)b3)[16] == 0x0000ff00);
    /* PatBlt / FillRect with a brush, BLACKNESS */
    HBRUSH red = p_CreateSolidBrush(0x0000ff);
    p_SelectObject(mem3, red);
    CHECK(p_PatBlt(mem3, 0, 0, 2, 2, PATCOPY));
    CHECK(((uint32_t *)b3)[0] == 0x00ff0000u && ((uint32_t *)b3)[17] == 0x00ff0000u);
    RECT fr = { 4, 0, 6, 1 };
    HBRUSH blue = p_CreateSolidBrush(0xff0000);
    CHECK(p_FillRect(mem3, &fr, blue) && ((uint32_t *)b3)[4] == 0x000000ffu);
    CHECK(p_PatBlt(mem3, 0, 0, 1, 1, BLACKNESS) && ((uint32_t *)b3)[0] == 0);
    /* Pattern brush from a 2x2 bitmap */
    uint32_t pat[4] = { 0x00ffffff, 0, 0, 0x00ffffff };
    HBITMAP pb = p_CreateBitmap(2, 2, 1, 32, pat);
    HBRUSH pbr = p_CreatePatternBrush(pb);
    p_DeleteObject(pb);
    p_SelectObject(mem3, pbr);
    p_PatBlt(mem3, 8, 4, 4, 2, PATCOPY);
    CHECK(((uint32_t *)b3)[4 * 16 + 8] == 0x00ffffff && ((uint32_t *)b3)[4 * 16 + 9] == 0);
    /* CreateCompatibleBitmap of a fresh memory DC is monochrome */
    HDC fresh = p_CreateCompatibleDC(NULL);
    HBITMAP mono = p_CreateCompatibleBitmap(fresh, 8, 8);
    CHECK(p_GetObjectW(mono, sizeof bm, &bm) && bm.bmBitsPixel == 1);
    HDC screen = p_GetDC(NULL);
    HBITMAP cb = p_CreateCompatibleBitmap(screen, 8, 8);
    CHECK(p_GetObjectW(cb, sizeof bm, &bm) && bm.bmBitsPixel == 32 && bm.bmWidthBytes == 32);
    CHECK(p_GetDeviceCaps(screen, 12 /* BITSPIXEL */) == 32 && p_GetDeviceCaps(screen, 88) == 96);
    p_ReleaseDC(NULL, screen);
    /* GetDIBits: header query and 24 bpp bottom-up read-back */
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    CHECK(p_GetDIBits(mem3, d3, 0, 0, NULL, &bi, DIB_RGB_COLORS) && bi.bmiHeader.biWidth == 16 &&
          bi.bmiHeader.biHeight == 8 && bi.bmiHeader.biBitCount == 32);
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    uint8_t out24[48 * 8];
    p_SelectObject(mem3, gdi_default_bitmap());
    CHECK(p_GetDIBits(mem3, d3, 0, 8, out24, &bi, DIB_RGB_COLORS) == 8);
    /* Image row 0 is the last scan line of a bottom-up DIB; pixel (4,0) blue */
    CHECK(out24[7 * 48 + 12] == 0xff && out24[7 * 48 + 13] == 0 && out24[7 * 48 + 14] == 0);
    /* SetDIBits from an 8 bpp palette DIB */
    struct { BITMAPINFOHEADER h; RGBQUAD pal[256]; } b8;
    memset(&b8, 0, sizeof b8);
    b8.h = (BITMAPINFOHEADER){ sizeof b8.h, 4, -1, 1, 8, BI_RGB, 0, 0, 0, 2, 0 };
    b8.pal[1] = (RGBQUAD){ 0x11, 0x22, 0x33, 0 };
    uint8_t idx[4] = { 1, 0, 1, 0 };
    CHECK(p_SetDIBits(mem3, d3, 0, 1, idx, (BITMAPINFO *)&b8, DIB_RGB_COLORS) == 1);
    CHECK(((uint32_t *)b3)[0] == 0x00332211u && ((uint32_t *)b3)[1] == 0);
    /* Text metrics and extents */
    SIZE sz;
    CHECK(p_GetTextExtentPoint32W(mem, W("abcd"), 4, &sz) && sz.cx == 32 && sz.cy == 16);
    TEXTMETRICW tm;
    CHECK(p_GetTextMetricsW(mem, &tm) && tm.tmHeight == 16 && tm.tmAveCharWidth == 8);
    CHECK(p_SetBkMode(mem, TRANSPARENT) == OPAQUE && p_SetTextColor(mem, 0x123456) == 0);
    CHECK(p_TextOutW(mem, 0, 0, W("x"), 1));
    RECT tr = { 0, 0, 0, 0 };
    CHECK(p_DrawTextExW(mem, (LPWSTR)W("ab\ncde"), -1, &tr, 0x400, NULL) == 32 && tr.right == 24 && tr.bottom == 32);
    HFONT f = p_CreateFontW(-12, 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, 0, 0, W("Arial"));
    CHECK(f && p_SelectObject(mem, f) == p_GetStockObject(13 /* SYSTEM_FONT */));
    LOGFONTW lf;
    CHECK(p_GetObjectW(f, sizeof lf, &lf) == sizeof lf && lf.lfHeight == -12 && weq(lf.lfFaceName, W("Arial")));
    /* Stock objects are never deleted; DeleteObject of selected objects is deferred */
    CHECK(p_DeleteObject(p_GetStockObject(0)) && p_GetStockObject(0) != NULL);
    CHECK(p_GetStockObject(9) == NULL && p_GetStockObject(17) != NULL && p_GetStockObject(5) != NULL);
    CHECK(p_DeleteObject(red));
    CHECK(p_DeleteDC(mem) && p_DeleteDC(mem2) && p_DeleteDC(mem3) && p_DeleteDC(fresh));
    CHECK(p_DeleteObject(dib) && p_DeleteObject(d565) && p_DeleteObject(d3));
    CHECK(!p_DeleteObject(dib));
    /* CreateDIBitmap with CBM_INIT */
    uint32_t init[4] = { 0x00010203, 0x00040506, 0x00070809, 0x000a0b0c };
    BITMAPINFO b32;
    memset(&b32, 0, sizeof b32);
    b32.bmiHeader = (BITMAPINFOHEADER){ sizeof b32.bmiHeader, 2, 2, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    HDC sdc = p_GetDC(NULL);
    HBITMAP ddb = p_CreateDIBitmap(sdc, &b32.bmiHeader, 4, init, &b32, DIB_RGB_COLORS);
    HDC m4 = p_CreateCompatibleDC(sdc);
    p_SelectObject(m4, ddb);
    CHECK(p_GetPixel(m4, 0, 1) == 0x00030201u && p_GetPixel(m4, 1, 0) == 0x000c0b0au);
    p_DeleteDC(m4);
    p_ReleaseDC(NULL, sdc);
}

/* ==================================================================== */
/* wsprintf                                                              */
/* ==================================================================== */

static void test_wsprintf(void)
{
    WCHAR b[128];
    char a[128];
#define WS(want, ...)                                                            \
    do {                                                                         \
        int n_ = p_wsprintfW(b, __VA_ARGS__);                                    \
        char got_[128];                                                          \
        rl_w2utf8(b, got_, sizeof got_);                                         \
        CHECKX(!strcmp(got_, want) && n_ == (int)strlen(want), "got \"%s\" (%d), want \"%s\"", got_, n_, want); \
    } while (0)
    WS("-5", W("%d"), -5);
    WS("   42|", W("%5d|"), 42);
    WS("42   |", W("%-5d|"), 42);
    WS("-0042", W("%05d"), -42);
    WS("ff FF", W("%x %X"), 255, 255);
    WS("0xff", W("%#x"), 255);
    WS("4000000000", W("%lu"), 4000000000u);
    WS("-7 -8", W("%ld %i"), -7, -8);
    WS("4294967295", W("%u"), -1);
    WS("wide", W("%s"), W("wide"));
    WS("narrow n2 w2", W("%S %hs %ls"), "narrow", "n2", W("w2"));
    WS("Z y", W("%c %C"), 'Z', 'y');
    WS("abc", W("%.3s"), W("abcdef"));
    WS("     abc|", W("%8.3s|"), W("abcdef"));
    WS("100%", W("100%%"));
    WS("0000BEEF", W("%08X"), 0xBEEF);
    WS("00001234", W("%p"), (void *)0x1234);
    WS("Engine107.dll", W("Engine%i.dll"), 107, 0x55);
    WS("-1234567890123", W("%I64d"), (int64_t)-1234567890123LL);
    WS("(null)", W("%s"), (LPCWSTR)NULL);
    WS("[  -3]", W("[%4d]"), -3);
    WS("x=0001", W("x=%.4d"), 1);
    int n = p_wsprintfA(a, "%s|%S|%c|%d", "a", W("b"), 'c', 12);
    CHECK(n == 8 && !strcmp(a, "a|b|c|12"));
    /* 1024 characters at most */
    static WCHAR big[2048];
    for (int i = 0; i < 2000; i++)
        big[i] = 'x';
    static WCHAR outb[2048];
    CHECK(p_wsprintfW(outb, W("%s"), big) == 1023 && outb[1023] == 0);
}

/* ==================================================================== */
/* Misc                                                                  */
/* ==================================================================== */

static void test_misc(void)
{
    /* Before the video layer runs the screen is RL_WINDOW (320x240 here). */
    CHECK(!rl_video_ready());
    CHECK(p_GetSystemMetrics(0) == 320 && p_GetSystemMetrics(1) == 240);
    CHECK(p_GetSystemMetrics(4 /* SM_CYCAPTION */) == 0 && p_GetSystemMetrics(43) == 3);
    RECT wa;
    CHECK(p_SystemParametersInfoW(0x30, 0, &wa, 0) && wa.right == 320 && wa.bottom == 240);
    BOOL ss = TRUE;
    CHECK(p_SystemParametersInfoW(0x11, FALSE, NULL, 0) && p_SystemParametersInfoW(0x10, 0, &ss, 0) && !ss);
    int mouse[3] = { 0 }, set[3] = { 1, 2, 3 };
    CHECK(p_SystemParametersInfoW(3, 0, mouse, 0) && p_SystemParametersInfoW(4, 0, set, 0) &&
          p_SystemParametersInfoW(3, 0, mouse, 0) && mouse[2] == 3);
    RECT dr;
    CHECK(p_GetWindowRect(p_GetDesktopWindow(), &dr) && dr.right == 320 && dr.bottom == 240);
    /* Message boxes */
    CHECK(p_MessageBoxW(NULL, W("line one\nline two"), W("Caption"), MB_OK) == IDOK);
    CHECK(p_MessageBoxW(NULL, W("question?"), W("Q"), MB_YESNO) == IDYES);
    CHECK(p_MessageBoxW(NULL, W("retry"), W("R"), MB_RETRYCANCEL) == IDCANCEL);
    /* Icons, cursors */
    HICON i1 = p_LoadIconW(NULL, (LPCWSTR)(uintptr_t)32512), i2 = p_LoadIconW(NULL, (LPCWSTR)(uintptr_t)32512);
    CHECK(i1 && i1 == i2);
    HCURSOR c1 = p_LoadCursorW((HINSTANCE)res_image, (LPCWSTR)(uintptr_t)101);
    CHECK(c1 && p_SetCursor(c1) == NULL && p_SetCursor(NULL) == c1);
    /* ShowCursor counter */
    CHECK(p_ShowCursor(FALSE) == -1 && p_ShowCursor(FALSE) == -2 && p_ShowCursor(TRUE) == -1 && p_ShowCursor(TRUE) == 0);
    /* Clipboard (no kernel32 here: data handles are stored as given) */
    CHECK(!p_EmptyClipboard());
    CHECK(p_OpenClipboard(NULL) && p_EmptyClipboard());
    CHECK(p_SetClipboardData(13, (HANDLE)0x1234) == (HANDLE)0x1234 && p_GetClipboardData(13) == (HANDLE)0x1234);
    CHECK(p_CloseClipboard() && !p_GetClipboardData(13));
    /* Monitors and modes */
    MONITORINFO mi = { sizeof mi };
    CHECK(p_GetMonitorInfoW(p_MonitorFromWindow(NULL, 1), &mi) && mi.rcMonitor.right == 320 && (mi.dwFlags & 1));
    DEVMODEW dm = { 0 };
    dm.dmSize = sizeof dm;
    CHECK(p_EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth == 320 && dm.dmBitsPerPel == 32);
    CHECK(p_EnumDisplaySettingsW(NULL, 0, &dm) && !p_EnumDisplaySettingsW(NULL, 2, &dm));
    dm.dmPelsWidth = 1024;
    dm.dmPelsHeight = 768;
    CHECK(p_ChangeDisplaySettingsW(&dm, 4) == DISP_CHANGE_SUCCESSFUL);
    /* imm32, comctl32, comdlg32 */
    HIMC (WINAPI *ac)(HWND, HIMC) = need("imm32.dll", "ImmAssociateContext");
    CHECK(ac(NULL, NULL) == NULL);
    BOOL (WINAPI *cc)(void *) = need("comdlg32.dll", "ChooseColorA");
    CHECK(!cc(NULL));
    /* Capture */
    HWND h = p_CreateWindowExW(0, W("TestClass"), NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    CHECK(p_SetCapture(h) == NULL && p_GetCapture() == h);
    nlog = 0;
    logging = 1;
    CHECK(p_ReleaseCapture() && p_GetCapture() == NULL);
    logging = 0;
    CHECK(log_find(WM_CAPTURECHANGED, 0) >= 0);
    WINDOWPLACEMENT wp = { sizeof wp };
    CHECK(p_GetWindowPlacement(h, &wp) && wp.showCmd == SW_SHOWNORMAL && wp.rcNormalPosition.right == 10);
    HMENU m = p_CreateMenu();
    CHECK(p_SetMenu(h, m) && p_GetMenu(h) == m);
    p_DestroyWindow(h);
}

/* ==================================================================== */
/* Video: frames                                                         */
/* ==================================================================== */

static unsigned frames;   /* frames presented so far */

static uint8_t *read_frame(unsigned n, int *w, int *h)
{
    char path[256];
    snprintf(path, sizeof path, "build/test_win_frames/frame_%05u.ppm", n);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("FAIL cannot open %s\n", path);
        return NULL;
    }
    int maxv;
    if (fscanf(f, "P6 %d %d %d", w, h, &maxv) != 3) {
        fclose(f);
        return NULL;
    }
    fgetc(f);
    uint8_t *px = malloc((size_t)*w * *h * 3);
    if (fread(px, 3, (size_t)*w * *h, f) != (size_t)*w * *h) {
        free(px);
        px = NULL;
    }
    fclose(f);
    return px;
}

static uint32_t frame_px(const uint8_t *f, int w, int x, int y)
{
    const uint8_t *p = f + ((size_t)y * w + x) * 3;
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static HWND viewport;

static LRESULT CALLBACK viewport_proc(HWND h, UINT m, WPARAM w, LPARAM l);

static void blit_and_check(HBITMAP dib, const char *what, uint32_t at_10_10, uint32_t at_300_10, uint32_t at_10_239)
{
    HDC mem = p_CreateCompatibleDC(NULL);
    p_SelectObject(mem, dib);
    HDC dc = p_GetDC(viewport);
    uint32_t args[9] = { (uint32_t)(uintptr_t)dc, 0, 0, 320, 240, (uint32_t)(uintptr_t)mem, 0, 0, SRCCOPY };
    int popped;
    CHECK(raw_call((void *)p_BitBlt, 9, args, &popped) && popped == 36);
    p_ReleaseDC(viewport, dc);
    p_DeleteDC(mem);
    int w, h;
    uint8_t *f = read_frame(frames++, &w, &h);
    CHECK(f && w == 320 && h == 240);
    if (!f)
        return;
    CHECKX(frame_px(f, w, 10, 10) == at_10_10, "%s (10,10) = %06x want %06x", what, frame_px(f, w, 10, 10), at_10_10);
    CHECKX(frame_px(f, w, 300, 10) == at_300_10, "%s (300,10) = %06x want %06x", what, frame_px(f, w, 300, 10), at_300_10);
    CHECKX(frame_px(f, w, 10, 239) == at_10_239, "%s (10,239) = %06x want %06x", what, frame_px(f, w, 10, 239), at_10_239);
    free(f);
}

static void test_video(void)
{
    WNDCLASSEXW wc = { sizeof wc };
    wc.lpfnWndProc = viewport_proc;
    wc.lpszClassName = W("RuneTestWWindowsViewportWindow");
    wc.style = CS_DBLCLKS;
    CHECK(p_RegisterClassExW(&wc));
    viewport = p_CreateWindowExW(0x40000, W("RuneTestWWindowsViewportWindow"), W(""), WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 320, 240, NULL, NULL, NULL, NULL);
    /* run_win.sh sets RL_SOFTCURSOR=1: keep the arrow out of these frames
     * (test_soft_cursor shows it). */
    CHECK(p_ShowCursor(FALSE) == -1);
    CHECK(viewport != NULL && !rl_video_ready());
    /* Through raw_call: the stack is only 4-byte aligned, as from game
     * code, and SDL/Mesa start up underneath. */
    uint32_t sw_args[2] = { (uint32_t)(uintptr_t)viewport, SW_SHOWNOACTIVATE };
    int popped;
    raw_call((void *)p_ShowWindow, 2, sw_args, &popped);
    CHECK(rl_video_ready());
    if (!rl_video_ready())
        return;
    p_SetActiveWindow(viewport);
    CHECK(p_GetActiveWindow() == viewport && p_GetFocus() == viewport);
    int sw, sh;
    rl_video_size(&sw, &sh);
    CHECK(sw == 320 && sh == 240 && p_GetSystemMetrics(0) == 320);

    /* 32 bpp top-down: left half red, right half blue, bottom row green */
    void *bits;
    HBITMAP d32 = make_dib(320, 240, 32, 1, 0, &bits);
    uint32_t *p = bits;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            p[y * 320 + x] = y == 239 ? 0x0000ff00 : x < 160 ? 0x00ff0000 : 0x000000ff;
    blit_and_check(d32, "32 top-down", 0xff0000, 0x0000ff, 0x00ff00);

    /* 32 bpp bottom-up: memory row 0 is the bottom row */
    HBITMAP d32b = make_dib(320, 240, 32, 0, 0, &bits);
    p = bits;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            p[y * 320 + x] = y == 0 ? 0x00ffff00 : x < 160 ? 0x00ff00ff : 0x0000ffff;
    blit_and_check(d32b, "32 bottom-up", 0xff00ff, 0x00ffff, 0xffff00);

    /* 16 bpp 565 top-down */
    HBITMAP d565 = make_dib(320, 240, 16, 1, 1, &bits);
    uint16_t *q = bits;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            q[y * 320 + x] = y == 239 ? 0x07e0 : x < 160 ? 0xf800 : 0x001f;
    blit_and_check(d565, "565", 0xff0000, 0x0000ff, 0x00ff00);

    /* 16 bpp 565 bottom-up */
    HBITMAP d565b = make_dib(320, 240, 16, 0, 1, &bits);
    q = bits;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            q[y * 320 + x] = y == 0 ? 0xffff : x < 160 ? 0x001f : 0xf800;
    blit_and_check(d565b, "565 bottom-up", 0x0000ff, 0xff0000, 0xffffff);

    /* 16 bpp 555 (BI_RGB) is converted */
    HBITMAP d555 = make_dib(320, 240, 16, 1, 0, &bits);
    q = bits;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            q[y * 320 + x] = y == 239 ? 0x03e0 : x < 160 ? 0x7c00 : 0x001f;
    blit_and_check(d555, "555", 0xff0000, 0x0000ff, 0x00ff00);

    /* 8 bpp with a palette, through StretchDIBits */
    struct { BITMAPINFOHEADER h; RGBQUAD pal[256]; } b8;
    memset(&b8, 0, sizeof b8);
    b8.h = (BITMAPINFOHEADER){ sizeof b8.h, 320, -240, 1, 8, BI_RGB, 0, 0, 0, 0, 0 };
    b8.pal[1] = (RGBQUAD){ 0x00, 0x00, 0xff, 0 };
    b8.pal[2] = (RGBQUAD){ 0xff, 0x00, 0x00, 0 };
    b8.pal[3] = (RGBQUAD){ 0x00, 0xff, 0x00, 0 };
    uint8_t *ix = malloc(320 * 240);
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            ix[y * 320 + x] = y == 239 ? 3 : x < 160 ? 1 : 2;
    HDC dc = p_GetDC(viewport);
    CHECK(p_StretchDIBits(dc, 0, 0, 320, 240, 0, 0, 320, 240, ix, (BITMAPINFO *)&b8, DIB_RGB_COLORS, SRCCOPY) == 240);
    int w, h;
    uint8_t *f = read_frame(frames++, &w, &h);
    CHECK(f && frame_px(f, w, 10, 10) == 0xff0000 && frame_px(f, w, 300, 10) == 0x0000ff &&
          frame_px(f, w, 10, 239) == 0x00ff00);
    free(f);

    /* A partial blit composites into the window's copy */
    HDC mem = p_CreateCompatibleDC(NULL);
    p_SelectObject(mem, d32);
    CHECK(p_BitBlt(dc, 100, 100, 50, 50, mem, 0, 0, SRCCOPY));
    f = read_frame(frames++, &w, &h);
    CHECK(f && frame_px(f, w, 110, 110) == 0xff0000 && frame_px(f, w, 10, 10) == 0 && frame_px(f, w, 200, 200) == 0);
    free(f);
    p_DeleteDC(mem);
    p_ReleaseDC(viewport, dc);
    free(ix);

    /* Blits to a window that is not shown draw nothing */
    HWND other = p_CreateWindowExW(0, W("TestClass"), NULL, WS_POPUP | WS_VISIBLE, 0, 0, 320, 240, NULL, NULL, NULL, NULL);
    HDC odc = p_GetDC(other);
    mem = p_CreateCompatibleDC(NULL);
    p_SelectObject(mem, d32);
    CHECK(p_BitBlt(odc, 0, 0, 320, 240, mem, 0, 0, SRCCOPY));
    p_ReleaseDC(other, odc);
    p_DeleteDC(mem);
    struct stat st;
    char path[64];
    snprintf(path, sizeof path, "build/test_win_frames/frame_%05u.ppm", frames);
    CHECK(stat(path, &st) != 0);
    p_DestroyWindow(other);
    p_SetActiveWindow(viewport);

    /* Letterboxing: a 640x240 frame in a 320x240 window, bars above and below */
    uint32_t *wide = malloc(640 * 240 * 4);
    for (int i = 0; i < 640 * 240; i++)
        wide[i] = 0x00808080;
    rl_video_present_frame(wide, 640, 240, 640 * 4, 32);
    f = read_frame(frames++, &w, &h);
    CHECK(f && frame_px(f, w, 160, 10) == 0 && frame_px(f, w, 160, 120) == 0x808080 && frame_px(f, w, 160, 230) == 0);
    free(f);
    /* Odd-width 16 bpp frame with padding (pitch != w*2) */
    uint16_t *odd = calloc(1, 644 * 240);
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 321; x++)
            ((uint16_t *)((uint8_t *)odd + y * 644))[x] = 0x07e0;
    rl_video_present_frame(odd, 321, 240, 644, 16);
    f = read_frame(frames++, &w, &h);
    CHECK(f && frame_px(f, w, 160, 120) == 0x00ff00);
    free(f);
    free(odd);
    free(wide);

    /* Direct3D path: gl_begin, draw (clear), gl_swap; present_frame still works after it */
    typedef void (*clear_color_t)(float, float, float, float);
    typedef void (*clear_t)(unsigned);
    clear_color_t cc = (clear_color_t)rl_video_gl_proc("glClearColor");
    clear_t cl = (clear_t)rl_video_gl_proc("glClear");
    CHECK(cc && cl);
    CHECK(rl_video_gl_begin(320, 240) == 0);
    cc(0, 0, 1, 1);
    cl(0x4000 /* GL_COLOR_BUFFER_BIT */);
    /* a second gl_begin in the same frame keeps what was drawn */
    CHECK(rl_video_gl_begin(320, 240) == 0);
    rl_video_gl_swap();
    f = read_frame(frames++, &w, &h);
    CHECK(f && frame_px(f, w, 160, 120) == 0x0000ff);
    free(f);
    blit_and_check(d32, "after gl_swap", 0xff0000, 0x0000ff, 0x00ff00);
    p_DeleteObject(d32);
    p_DeleteObject(d32b);
    p_DeleteObject(d565);
    p_DeleteObject(d565b);
    p_DeleteObject(d555);
}

/* The software cursor: drawn over software frames while the game shows
 * the Windows cursor over the shown window (RL_SOFTCURSOR=1 here). */
static void test_soft_cursor(void)
{
    if (!rl_video_ready())
        return;
    void *bits;
    HBITMAP d = make_dib(320, 240, 32, 1, 0, &bits);
    for (int i = 0; i < 320 * 240; i++)
        ((uint32_t *)bits)[i] = 0x0000ff00;
    HCURSOR arrow = p_LoadCursorW(NULL, (LPCWSTR)(uintptr_t)32512 /* IDC_ARROW */);
    p_SetCursor(arrow);
    CHECK(p_ShowCursor(TRUE) == 0);
    CHECK(p_SetCursorPos(200, 150));
    /* tip (black) at the hot spot, white inside, transparent beside it */
    blit_and_check(d, "cursor hidden away", 0x00ff00, 0x00ff00, 0x00ff00);
    int w, h;
    uint8_t *f = read_frame(frames - 1, &w, &h);
    CHECKX(f && frame_px(f, w, 200, 150) == 0x000000, "tip %06x", f ? frame_px(f, w, 200, 150) : 0);
    CHECKX(f && frame_px(f, w, 201, 152) == 0xffffff, "inside %06x", f ? frame_px(f, w, 201, 152) : 0);
    CHECKX(f && frame_px(f, w, 205, 150) == 0x00ff00, "beside %06x", f ? frame_px(f, w, 205, 150) : 0);
    CHECK(f && frame_px(f, w, 199, 150) == 0x00ff00);
    free(f);
    /* SetCursor(NULL) and ShowCursor(FALSE) both hide it */
    p_SetCursor(NULL);
    blit_and_check(d, "cursor NULL", 0x00ff00, 0x00ff00, 0x00ff00);
    f = read_frame(frames - 1, &w, &h);
    CHECK(f && frame_px(f, w, 201, 152) == 0x00ff00);
    free(f);
    p_SetCursor(arrow);
    CHECK(p_ShowCursor(FALSE) == -1);
    blit_and_check(d, "cursor hidden", 0x00ff00, 0x00ff00, 0x00ff00);
    f = read_frame(frames - 1, &w, &h);
    CHECK(f && frame_px(f, w, 201, 152) == 0x00ff00);
    free(f);
    CHECK(p_ShowCursor(TRUE) == 0);
    p_DeleteObject(d);
}

/* ==================================================================== */
/* Video: scripted input                                                 */
/* ==================================================================== */

static struct { UINT msg; WPARAM wp; LPARAM lp; SHORT ks; POINT cur; } in_log[256];
static int nin;
static int got_close;

static LRESULT CALLBACK viewport_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_CHAR: case WM_SYSCHAR:
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEWHEEL: case WM_LBUTTONDBLCLK:
        if (nin < 256) {
            in_log[nin].msg = m;
            in_log[nin].wp = w;
            in_log[nin].lp = l;
            in_log[nin].ks = p_GetKeyState((int)(w & 0xff));
            p_GetCursorPos(&in_log[nin].cur);
            nin++;
        }
        if (m == WM_MOUSEMOVE)
            p_SetCursorPos(160, 120);   /* recentre, as WinDrv does */
        if (m == WM_SYSKEYDOWN || m == WM_SYSKEYUP || m == WM_SYSCHAR)
            return 0;
        break;
    case WM_CLOSE:
        got_close = 1;
        return 0;
    }
    return p_DefWindowProcW(h, m, w, l);
}

static int in_find(UINT msg, WPARAM wp, int from)
{
    for (int i = from; i < nin; i++)
        if (in_log[i].msg == msg && (wp == (WPARAM)-1 || in_log[i].wp == wp))
            return i;
    return -1;
}

static void test_input(void)
{
    if (!rl_video_ready())
        return;
    p_ShowCursor(FALSE);   /* mouse look: relative motion */
    p_SetCursorPos(160, 120);
    p_SetTimer(viewport, 99, 6000, NULL);   /* watchdog */
    MSG m;
    int timed_out = 0;
    while (!got_close) {
        uint32_t gm_args[4] = { (uint32_t)(uintptr_t)&m, 0, 0, 0 };
        int popped;
        if ((int)raw_call((void *)p_GetMessageW, 4, gm_args, &popped) <= 0)
            break;
        if (m.message == WM_TIMER && m.wParam == 99) {
            timed_out = 1;
            break;
        }
        p_TranslateMessage(&m);
        p_DispatchMessageW(&m);
    }
    p_KillTimer(viewport, 99);
    CHECK(!timed_out && got_close);
    int i = in_find(WM_KEYDOWN, 'A', 0);
    CHECKX(i >= 0 && in_log[i].lp == 0x001E0001 && (in_log[i].ks & 0x8000), "A down lp %08x ks %04x",
           i >= 0 ? (unsigned)in_log[i].lp : 0, i >= 0 ? (unsigned)(WORD)in_log[i].ks : 0);
    CHECK(i >= 0 && i + 1 < nin && in_log[i + 1].msg == WM_CHAR && in_log[i + 1].wp == 'a');
    i = in_find(WM_KEYUP, 'A', 0);
    CHECKX(i >= 0 && (DWORD)in_log[i].lp == 0xC01E0001u && !(in_log[i].ks & 0x8000), "A up lp %08x",
           i >= 0 ? (unsigned)in_log[i].lp : 0);
    i = in_find(WM_KEYDOWN, VK_SHIFT, 0);
    CHECK(i >= 0 && in_log[i].lp == 0x002A0001);
    i = in_find(WM_KEYDOWN, '1', 0);
    CHECK(i >= 0 && in_log[i].lp == 0x00020001);
    CHECK(in_find(WM_CHAR, '!', 0) >= 0);
    CHECK(in_find(WM_CHAR, 13, 0) >= 0 && in_find(WM_CHAR, 8, 0) >= 0 && in_find(WM_CHAR, 27, 0) >= 0);
    i = in_find(WM_KEYDOWN, VK_LEFT, 0);
    CHECKX(i >= 0 && in_log[i].lp == 0x014B0001, "left lp %08x", i >= 0 ? (unsigned)in_log[i].lp : 0);
    i = in_find(WM_SYSKEYDOWN, VK_MENU, 0);
    CHECKX(i >= 0 && in_log[i].lp == 0x20380001, "alt lp %08x", i >= 0 ? (unsigned)in_log[i].lp : 0);
    i = in_find(WM_SYSKEYDOWN, 'X', 0);
    CHECK(i >= 0 && in_log[i].lp == 0x202D0001);
    CHECK(in_find(WM_SYSCHAR, 'x', 0) >= 0);
    i = in_find(WM_SYSKEYUP, VK_MENU, 0);
    CHECKX(i >= 0 && (DWORD)in_log[i].lp == 0xC0380001u, "alt up lp %08x", i >= 0 ? (unsigned)in_log[i].lp : 0);
    /* Mouse: relative motion from the recentred cursor */
    i = in_find(WM_MOUSEMOVE, (WPARAM)-1, 0);
    CHECKX(i >= 0 && in_log[i].lp == MAKELPARAM(170, 125) && in_log[i].cur.x == 170 && in_log[i].cur.y == 125,
           "move 1 lp %08x", i >= 0 ? (unsigned)in_log[i].lp : 0);
    i = in_find(WM_MOUSEMOVE, (WPARAM)-1, i + 1);
    CHECKX(i >= 0 && in_log[i].lp == MAKELPARAM(157, 124), "move 2 lp %08x", i >= 0 ? (unsigned)in_log[i].lp : 0);
    i = in_find(WM_LBUTTONDOWN, (WPARAM)-1, 0);
    CHECK(i >= 0 && (in_log[i].wp & MK_LBUTTON) && in_log[i].lp == MAKELPARAM(160, 120));
    CHECK(in_find(WM_LBUTTONUP, 0, 0) >= 0);
    i = in_find(WM_MOUSEWHEEL, (WPARAM)-1, 0);
    CHECK(i >= 0 && (SHORT)HIWORD(in_log[i].wp) == 120);
    CHECK(p_GetKeyState('A') >= 0 && p_GetAsyncKeyState('A') == 0);
    /* The screenshot command dumped a frame of its own once a frame came. */
    void *bits;
    HBITMAP d = make_dib(320, 240, 32, 1, 0, &bits);
    memset(bits, 0x7f, 320 * 240 * 4);
    blit_and_check(d, "screenshot", 0x7f7f7f, 0x7f7f7f, 0x7f7f7f);
    p_ShowCursor(TRUE);
    p_DestroyWindow(viewport);
}

int main(void)
{
    snprintf(rl_game_root, sizeof rl_game_root, "/game");
    rl_thread_attach();
    resolve();
    test_exports();
    test_classes();
    test_create();
    test_longs();
    test_messages();
    test_translate();
    test_dialogs();
    test_gdi();
    test_wsprintf();
    test_misc();
    test_video();
    test_soft_cursor();
    test_input();
    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "win ok", checks, failures);
    return failures != 0;
}
