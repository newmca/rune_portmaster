/* imm32, comctl32 and comdlg32: what the game imports from them. There is
 * no input method (WinDrv's viewport calls ImmAssociateContext(hwnd, NULL)
 * to turn it off), the common controls register their classes with user32
 * (user32_class.c), and common dialogs cannot be shown: they report a
 * cancel. */
#include "user32_private.h"

/* ---- imm32 ---- */

/* A stand-in input context, accepted by the functions below. */
#define DUMMY_HIMC ((HIMC)(uintptr_t)0x00011002)   /* never a valid table handle */

static HIMC WINAPI imm_ImmGetContext(HWND hwnd) { return win_get_quiet(hwnd) ? DUMMY_HIMC : NULL; }
RL_EXPORT("imm32.dll", "ImmGetContext", imm_ImmGetContext);

static BOOL WINAPI imm_ImmReleaseContext(HWND hwnd, HIMC himc) { return TRUE; }
RL_EXPORT("imm32.dll", "ImmReleaseContext", imm_ImmReleaseContext);

/* Returns the previous context: none was ever associated. */
static HIMC WINAPI imm_ImmAssociateContext(HWND hwnd, HIMC himc) { return NULL; }
RL_EXPORT("imm32.dll", "ImmAssociateContext", imm_ImmAssociateContext);

static BOOL WINAPI imm_ImmAssociateContextEx(HWND hwnd, HIMC himc, DWORD flags) { return TRUE; }
RL_EXPORT("imm32.dll", "ImmAssociateContextEx", imm_ImmAssociateContextEx);

static HIMC WINAPI imm_ImmCreateContext(void) { return DUMMY_HIMC; }
RL_EXPORT("imm32.dll", "ImmCreateContext", imm_ImmCreateContext);

static BOOL WINAPI imm_ImmDestroyContext(HIMC himc) { return TRUE; }
RL_EXPORT("imm32.dll", "ImmDestroyContext", imm_ImmDestroyContext);

static BOOL WINAPI imm_ImmGetOpenStatus(HIMC himc) { return FALSE; }
RL_EXPORT("imm32.dll", "ImmGetOpenStatus", imm_ImmGetOpenStatus);

static BOOL WINAPI imm_ImmSetOpenStatus(HIMC himc, BOOL open) { return TRUE; }
RL_EXPORT("imm32.dll", "ImmSetOpenStatus", imm_ImmSetOpenStatus);

static LONG WINAPI imm_ImmGetCompositionStringW(HIMC himc, DWORD index, LPVOID buf, DWORD len) { return 0; }
RL_EXPORT("imm32.dll", "ImmGetCompositionStringW", imm_ImmGetCompositionStringW);
RL_EXPORT("imm32.dll", "ImmGetCompositionStringA", imm_ImmGetCompositionStringW);

static BOOL WINAPI imm_ImmSetCompositionWindow(HIMC himc, void *cf) { return TRUE; }
RL_EXPORT("imm32.dll", "ImmSetCompositionWindow", imm_ImmSetCompositionWindow);

static BOOL WINAPI imm_ImmIsIME(HANDLE hkl) { return FALSE; }
RL_EXPORT("imm32.dll", "ImmIsIME", imm_ImmIsIME);

static BOOL WINAPI imm_ImmDisableIME(DWORD tid) { return TRUE; }
RL_EXPORT("imm32.dll", "ImmDisableIME", imm_ImmDisableIME);

/* ---- comctl32 ---- */

/* Window.dll imports this by ordinal 17 only. */
static void WINAPI cc_InitCommonControls(void)
{
    class_init();
}
RL_EXPORT_ORD("comctl32.dll", 17, "InitCommonControls", cc_InitCommonControls);

static BOOL WINAPI cc_InitCommonControlsEx(const INITCOMMONCONTROLSEX *icc)
{
    if (!icc || icc->dwSize != sizeof *icc)
        return FALSE;
    class_init();
    return TRUE;
}
RL_EXPORT("comctl32.dll", "InitCommonControlsEx", cc_InitCommonControlsEx);

/* ---- comdlg32 ---- */

static BOOL WINAPI cd_ChooseColorA(CHOOSECOLORA *cc)
{
    FIXME("ChooseColorA: no dialog, cancelled");
    return FALSE;
}
RL_EXPORT("comdlg32.dll", "ChooseColorA", cd_ChooseColorA);
RL_EXPORT("comdlg32.dll", "ChooseColorW", cd_ChooseColorA);

static BOOL WINAPI cd_GetOpenFileNameA(void *ofn) { return FALSE; }
RL_EXPORT("comdlg32.dll", "GetOpenFileNameA", cd_GetOpenFileNameA);
RL_EXPORT("comdlg32.dll", "GetOpenFileNameW", cd_GetOpenFileNameA);
RL_EXPORT("comdlg32.dll", "GetSaveFileNameA", cd_GetOpenFileNameA);
RL_EXPORT("comdlg32.dll", "GetSaveFileNameW", cd_GetOpenFileNameA);

static DWORD WINAPI cd_CommDlgExtendedError(void) { return 0; }
RL_EXPORT("comdlg32.dll", "CommDlgExtendedError", cd_CommDlgExtendedError);
