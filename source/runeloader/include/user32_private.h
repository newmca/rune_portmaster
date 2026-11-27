/* Internal interface of the "win" package: user32, gdi32, imm32, comctl32,
 * comdlg32 (src/user32_*.c, src/gdi32*.c, src/win_misc.c) and the extras of
 * the host video layer (src/video.c) that only this package uses.
 *
 * Locking: one recursive mutex (win_lock) guards the handle table, window
 * tree, message queues and timers. It is never held while game code runs
 * (window procedures, timer and enum callbacks): MSVC exceptions thrown by
 * the game unwind straight through our C frames. */
#pragma once

#include "rl.h"
#include "rl_video.h"

/* ==================================================================== */
/* Windows constants                                                     */
/* ==================================================================== */

/* Window messages */
#define WM_NULL               0x0000
#define WM_CREATE             0x0001
#define WM_DESTROY            0x0002
#define WM_MOVE               0x0003
#define WM_SIZE               0x0005
#define WM_ACTIVATE           0x0006
#define WM_SETFOCUS           0x0007
#define WM_KILLFOCUS          0x0008
#define WM_ENABLE             0x000A
#define WM_SETREDRAW          0x000B
#define WM_SETTEXT            0x000C
#define WM_GETTEXT            0x000D
#define WM_GETTEXTLENGTH      0x000E
#define WM_PAINT              0x000F
#define WM_CLOSE              0x0010
#define WM_QUERYENDSESSION    0x0011
#define WM_QUIT               0x0012
#define WM_ERASEBKGND         0x0014
#define WM_SYSCOLORCHANGE     0x0015
#define WM_SHOWWINDOW         0x0018
#define WM_SETTINGCHANGE      0x001A
#define WM_ACTIVATEAPP        0x001C
#define WM_CANCELMODE         0x001F
#define WM_SETCURSOR          0x0020
#define WM_MOUSEACTIVATE      0x0021
#define WM_GETMINMAXINFO      0x0024
#define WM_DRAWITEM           0x002B
#define WM_MEASUREITEM        0x002C
#define WM_SETFONT            0x0030
#define WM_GETFONT            0x0031
#define WM_STYLECHANGING      0x007C
#define WM_STYLECHANGED       0x007D
#define WM_WINDOWPOSCHANGING  0x0046
#define WM_WINDOWPOSCHANGED   0x0047
#define WM_COPYDATA           0x004A
#define WM_NOTIFY             0x004E
#define WM_GETICON            0x007F
#define WM_SETICON            0x0080
#define WM_NCCREATE           0x0081
#define WM_NCDESTROY          0x0082
#define WM_NCCALCSIZE         0x0083
#define WM_NCHITTEST          0x0084
#define WM_NCPAINT            0x0085
#define WM_NCACTIVATE         0x0086
#define WM_GETDLGCODE         0x0087
#define WM_KEYFIRST           0x0100
#define WM_KEYDOWN            0x0100
#define WM_KEYUP              0x0101
#define WM_CHAR               0x0102
#define WM_DEADCHAR           0x0103
#define WM_SYSKEYDOWN         0x0104
#define WM_SYSKEYUP           0x0105
#define WM_SYSCHAR            0x0106
#define WM_SYSDEADCHAR        0x0107
#define WM_KEYLAST            0x0109
#define WM_INITDIALOG         0x0110
#define WM_COMMAND            0x0111
#define WM_SYSCOMMAND         0x0112
#define WM_TIMER              0x0113
#define WM_HSCROLL            0x0114
#define WM_VSCROLL            0x0115
#define WM_INITMENU           0x0116
#define WM_INITMENUPOPUP      0x0117
#define WM_ENTERIDLE          0x0121
#define WM_CTLCOLORMSGBOX     0x0132
#define WM_CTLCOLORSTATIC     0x0138
#define WM_MOUSEFIRST         0x0200
#define WM_MOUSEMOVE          0x0200
#define WM_LBUTTONDOWN        0x0201
#define WM_LBUTTONUP          0x0202
#define WM_LBUTTONDBLCLK      0x0203
#define WM_RBUTTONDOWN        0x0204
#define WM_RBUTTONUP          0x0205
#define WM_RBUTTONDBLCLK      0x0206
#define WM_MBUTTONDOWN        0x0207
#define WM_MBUTTONUP          0x0208
#define WM_MBUTTONDBLCLK      0x0209
#define WM_MOUSEWHEEL         0x020A
#define WM_MOUSELAST          0x020D
#define WM_PARENTNOTIFY       0x0210
#define WM_MDIDESTROY         0x0221
#define WM_CAPTURECHANGED     0x0215
#define WM_MOUSEHOVER         0x02A1
#define WM_MOUSELEAVE         0x02A3
#define WM_CUT                0x0300
#define WM_COPY               0x0301
#define WM_PASTE              0x0302
#define WM_CLEAR              0x0303
#define WM_UNDO               0x0304
#define WM_HOTKEY             0x0312
#define WM_USER               0x0400
#define WM_APP                0x8000

/* Edit control messages */
#define EM_GETSEL             0x00B0
#define EM_SETSEL             0x00B1
#define EM_SCROLL             0x00B5
#define EM_LINESCROLL         0x00B6
#define EM_SCROLLCARET        0x00B7
#define EM_GETMODIFY          0x00B8
#define EM_SETMODIFY          0x00B9
#define EM_GETLINECOUNT       0x00BA
#define EM_LINEINDEX          0x00BB
#define EM_LINELENGTH         0x00C1
#define EM_REPLACESEL         0x00C2
#define EM_GETLINE            0x00C4
#define EM_LIMITTEXT          0x00C5
#define EM_LINEFROMCHAR       0x00C9
#define EM_SETREADONLY        0x00CF
#define EM_GETLIMITTEXT       0x00D5
/* Button messages */
#define BM_GETCHECK           0x00F0
#define BM_SETCHECK           0x00F1
#define BM_GETSTATE           0x00F2
#define BM_SETSTATE           0x00F3
#define BM_SETSTYLE           0x00F4
#define BM_CLICK              0x00F5
#define BM_GETIMAGE           0x00F6
#define BM_SETIMAGE           0x00F7
#define BST_UNCHECKED         0
#define BST_CHECKED           1
/* Static control messages */
#define STM_SETICON           0x0170
#define STM_GETICON           0x0171
#define STM_SETIMAGE          0x0172
#define STM_GETIMAGE          0x0173
/* Combo box messages */
#define CB_GETEDITSEL         0x0140
#define CB_LIMITTEXT          0x0141
#define CB_SETEDITSEL         0x0142
#define CB_ADDSTRING          0x0143
#define CB_DELETESTRING       0x0144
#define CB_GETCOUNT           0x0146
#define CB_GETCURSEL          0x0147
#define CB_GETLBTEXT          0x0148
#define CB_GETLBTEXTLEN       0x0149
#define CB_INSERTSTRING       0x014A
#define CB_RESETCONTENT       0x014B
#define CB_FINDSTRING         0x014C
#define CB_SELECTSTRING       0x014D
#define CB_SETCURSEL          0x014E
#define CB_SHOWDROPDOWN       0x014F
#define CB_GETITEMDATA        0x0150
#define CB_SETITEMDATA        0x0151
#define CB_SETITEMHEIGHT      0x0153
#define CB_GETITEMHEIGHT      0x0154
#define CB_FINDSTRINGEXACT    0x0158
#define CB_GETDROPPEDSTATE    0x0157
#define CB_ERR                (-1)
/* List box messages */
#define LB_ADDSTRING          0x0180
#define LB_INSERTSTRING       0x0181
#define LB_DELETESTRING       0x0182
#define LB_RESETCONTENT       0x0184
#define LB_SETSEL             0x0185
#define LB_SETCURSEL          0x0186
#define LB_GETSEL             0x0187
#define LB_GETCURSEL          0x0188
#define LB_GETTEXT            0x0189
#define LB_GETTEXTLEN         0x018A
#define LB_GETCOUNT           0x018B
#define LB_SELECTSTRING       0x018C
#define LB_GETTOPINDEX        0x018E
#define LB_FINDSTRING         0x018F
#define LB_GETSELCOUNT        0x0190
#define LB_GETSELITEMS        0x0191
#define LB_SETTOPINDEX        0x0197
#define LB_GETITEMRECT        0x0198
#define LB_GETITEMDATA        0x0199
#define LB_SETITEMDATA        0x019A
#define LB_SETCARETINDEX      0x019E
#define LB_GETCARETINDEX      0x019F
#define LB_SETITEMHEIGHT      0x01A0
#define LB_GETITEMHEIGHT      0x01A1
#define LB_FINDSTRINGEXACT    0x01A2
#define LB_ITEMFROMPOINT      0x01A9
#define LB_ERR                (-1)
/* Trackbar / progress (comctl32) */
#define TBM_GETPOS            (WM_USER)
#define TBM_GETRANGEMIN       (WM_USER + 1)
#define TBM_GETRANGEMAX       (WM_USER + 2)
#define TBM_SETPOS            (WM_USER + 5)
#define TBM_SETRANGE          (WM_USER + 6)
#define TBM_SETRANGEMIN       (WM_USER + 7)
#define TBM_SETRANGEMAX       (WM_USER + 8)
#define TBM_SETTICFREQ        (WM_USER + 20)
#define PBM_SETRANGE          (WM_USER + 1)
#define PBM_SETPOS            (WM_USER + 2)
#define PBM_DELTAPOS          (WM_USER + 3)
#define PBM_SETSTEP           (WM_USER + 4)
#define PBM_STEPIT            (WM_USER + 5)
#define PBM_SETRANGE32        (WM_USER + 6)
#define PBM_GETRANGE          (WM_USER + 7)
#define PBM_GETPOS            (WM_USER + 8)

/* Window styles */
#define WS_OVERLAPPED         0x00000000u
#define WS_TABSTOP            0x00010000u
#define WS_MAXIMIZEBOX        0x00010000u
#define WS_GROUP              0x00020000u
#define WS_MINIMIZEBOX        0x00020000u
#define WS_THICKFRAME         0x00040000u
#define WS_SYSMENU            0x00080000u
#define WS_HSCROLL            0x00100000u
#define WS_VSCROLL            0x00200000u
#define WS_DLGFRAME           0x00400000u
#define WS_BORDER             0x00800000u
#define WS_CAPTION            0x00C00000u
#define WS_MAXIMIZE           0x01000000u
#define WS_CLIPCHILDREN       0x02000000u
#define WS_CLIPSIBLINGS       0x04000000u
#define WS_DISABLED           0x08000000u
#define WS_VISIBLE            0x10000000u
#define WS_MINIMIZE           0x20000000u
#define WS_CHILD              0x40000000u
#define WS_POPUP              0x80000000u
#define WS_OVERLAPPEDWINDOW   (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)
#define WS_EX_DLGMODALFRAME   0x00000001u
#define WS_EX_TOPMOST         0x00000008u
#define WS_EX_MDICHILD        0x00000040u
#define WS_EX_CLIENTEDGE      0x00000200u
#define WS_EX_CONTROLPARENT   0x00010000u
#define WS_EX_APPWINDOW       0x00040000u
#define DS_SETFONT            0x40u
#define DS_CONTROL            0x400u
#define ES_MULTILINE          0x0004u
#define ES_READONLY           0x0800u
#define BS_TYPEMASK           0x000Fu
#define BS_CHECKBOX           0x0002u
#define BS_AUTOCHECKBOX       0x0003u
#define BS_RADIOBUTTON        0x0004u
#define BS_3STATE             0x0005u
#define BS_AUTO3STATE         0x0006u
#define BS_AUTORADIOBUTTON    0x0009u
#define CBS_DROPDOWNLIST      0x0003u
#define LBS_SORT              0x0002u
#define CBS_SORT              0x0100u

/* Class styles */
#define CS_VREDRAW            0x0001u
#define CS_HREDRAW            0x0002u
#define CS_DBLCLKS            0x0008u
#define CS_OWNDC              0x0020u
#define CS_GLOBALCLASS        0x4000u

/* Get/SetWindowLong */
#define GWL_WNDPROC           (-4)
#define GWL_HINSTANCE         (-6)
#define GWL_HWNDPARENT        (-8)
#define GWL_STYLE             (-16)
#define GWL_EXSTYLE           (-20)
#define GWL_USERDATA          (-21)
#define GWL_ID                (-12)
#define DWL_MSGRESULT         0
#define DWL_DLGPROC           4
#define DWL_USER              8
#define DLGWINDOWEXTRA        30
#define GCL_MENUNAME          (-8)
#define GCL_HBRBACKGROUND     (-10)
#define GCL_HCURSOR           (-12)
#define GCL_HICON             (-14)
#define GCL_HMODULE           (-16)
#define GCL_CBWNDEXTRA        (-18)
#define GCL_CBCLSEXTRA        (-20)
#define GCL_WNDPROC           (-24)
#define GCL_STYLE             (-26)
#define GCW_ATOM              (-32)
#define GCL_HICONSM           (-34)

/* ShowWindow */
#define SW_HIDE               0
#define SW_SHOWNORMAL         1
#define SW_SHOWMINIMIZED      2
#define SW_SHOWMAXIMIZED      3
#define SW_SHOWNOACTIVATE     4
#define SW_SHOW               5
#define SW_MINIMIZE           6
#define SW_SHOWMINNOACTIVE    7
#define SW_SHOWNA             8
#define SW_RESTORE            9
#define SW_SHOWDEFAULT        10
#define SW_FORCEMINIMIZE      11

/* SetWindowPos */
#define SWP_NOSIZE            0x0001u
#define SWP_NOMOVE            0x0002u
#define SWP_NOZORDER          0x0004u
#define SWP_NOREDRAW          0x0008u
#define SWP_NOACTIVATE        0x0010u
#define SWP_FRAMECHANGED      0x0020u
#define SWP_SHOWWINDOW        0x0040u
#define SWP_HIDEWINDOW        0x0080u
#define SWP_NOCOPYBITS        0x0100u
#define SWP_NOOWNERZORDER     0x0200u
#define SWP_NOSENDCHANGING    0x0400u
#define SWP_DEFERERASE        0x2000u
#define SWP_ASYNCWINDOWPOS    0x4000u
#define SWP_STATECHANGED      0x8000u   /* internal (Wine) */
#define HWND_TOP              ((HWND)0)
#define HWND_BOTTOM           ((HWND)1)
#define HWND_TOPMOST          ((HWND)(intptr_t)-1)
#define HWND_NOTOPMOST        ((HWND)(intptr_t)-2)
#define HWND_MESSAGE          ((HWND)(intptr_t)-3)
#define HWND_BROADCAST        ((HWND)0xffff)

#define SIZE_RESTORED         0
#define SIZE_MINIMIZED        1
#define SIZE_MAXIMIZED        2
#define WA_INACTIVE           0
#define WA_ACTIVE             1
#define WA_CLICKACTIVE        2
#define HTCLIENT              1
#define MA_ACTIVATE           1
#define SC_SIZE               0xF000
#define SC_MOVE               0xF010
#define SC_MINIMIZE           0xF020
#define SC_MAXIMIZE           0xF030
#define SC_CLOSE              0xF060
#define SC_KEYMENU            0xF100
#define SC_RESTORE            0xF120
#define CW_USEDEFAULT         ((int)0x80000000)

/* PeekMessage */
#define PM_NOREMOVE           0x0000u
#define PM_REMOVE             0x0001u
#define PM_NOYIELD            0x0002u
#define QS_ALLINPUT           0x04FFu
/* SendMessageTimeout */
#define SMTO_ABORTIFHUNG      0x0002u

/* Mouse key flags (wParam of mouse messages) */
#define MK_LBUTTON            0x0001
#define MK_RBUTTON            0x0002
#define MK_SHIFT              0x0004
#define MK_CONTROL            0x0008
#define MK_MBUTTON            0x0010
#define WHEEL_DELTA           120

/* Virtual keys */
#define VK_LBUTTON   0x01
#define VK_RBUTTON   0x02
#define VK_CANCEL    0x03
#define VK_MBUTTON   0x04
#define VK_BACK      0x08
#define VK_TAB       0x09
#define VK_CLEAR     0x0C
#define VK_RETURN    0x0D
#define VK_SHIFT     0x10
#define VK_CONTROL   0x11
#define VK_MENU      0x12
#define VK_PAUSE     0x13
#define VK_CAPITAL   0x14
#define VK_ESCAPE    0x1B
#define VK_SPACE     0x20
#define VK_PRIOR     0x21
#define VK_NEXT      0x22
#define VK_END       0x23
#define VK_HOME      0x24
#define VK_LEFT      0x25
#define VK_UP        0x26
#define VK_RIGHT     0x27
#define VK_DOWN      0x28
#define VK_SELECT    0x29
#define VK_PRINT     0x2A
#define VK_SNAPSHOT  0x2C
#define VK_INSERT    0x2D
#define VK_DELETE    0x2E
#define VK_LWIN      0x5B
#define VK_RWIN      0x5C
#define VK_APPS      0x5D
#define VK_NUMPAD0   0x60
#define VK_MULTIPLY  0x6A
#define VK_ADD       0x6B
#define VK_SEPARATOR 0x6C
#define VK_SUBTRACT  0x6D
#define VK_DECIMAL   0x6E
#define VK_DIVIDE    0x6F
#define VK_F1        0x70
#define VK_F10       0x79
#define VK_F12       0x7B
#define VK_NUMLOCK   0x90
#define VK_SCROLL    0x91
#define VK_LSHIFT    0xA0
#define VK_RSHIFT    0xA1
#define VK_LCONTROL  0xA2
#define VK_RCONTROL  0xA3
#define VK_LMENU     0xA4
#define VK_RMENU     0xA5
#define VK_OEM_1     0xBA   /* ;: */
#define VK_OEM_PLUS  0xBB
#define VK_OEM_COMMA 0xBC
#define VK_OEM_MINUS 0xBD
#define VK_OEM_PERIOD 0xBE
#define VK_OEM_2     0xBF   /* /? */
#define VK_OEM_3     0xC0   /* `~ */
#define VK_OEM_4     0xDB   /* [{ */
#define VK_OEM_5     0xDC   /* \| */
#define VK_OEM_6     0xDD   /* ]} */
#define VK_OEM_7     0xDE   /* '" */
#define VK_OEM_102   0xE2

/* Dialog results / message box */
#define IDOK      1
#define IDCANCEL  2
#define IDABORT   3
#define IDRETRY   4
#define IDIGNORE  5
#define IDYES     6
#define IDNO      7
#define IDTRYAGAIN 10
#define IDCONTINUE 11
#define MB_TYPEMASK         0x0Fu
#define MB_OK               0x00u
#define MB_OKCANCEL         0x01u
#define MB_ABORTRETRYIGNORE 0x02u
#define MB_YESNOCANCEL      0x03u
#define MB_YESNO            0x04u
#define MB_RETRYCANCEL      0x05u
#define MB_CANCELTRYCONTINUE 0x06u

/* Errors used by this package */
#define ERROR_INVALID_MENU_HANDLE      1401
#define ERROR_INVALID_CURSOR_HANDLE    1402
#define ERROR_CANNOT_FIND_WND_CLASS    1407
#define ERROR_CLASS_HAS_WINDOWS        1412
#define ERROR_INVALID_INDEX            1413
#define ERROR_CONTROL_ID_NOT_FOUND     1421
#define ERROR_NOT_CHILD_WINDOW         1442
#define ERROR_DC_NOT_FOUND             1425
#define ERROR_INVALID_GW_COMMAND       1443
#define ERROR_CLIPBOARD_NOT_OPEN       1418
#define ERROR_HOTKEY_ALREADY_REGISTERED 1409
#define ERROR_RESOURCE_DATA_NOT_FOUND  1812
#define ERROR_RESOURCE_TYPE_NOT_FOUND  1813
#define ERROR_RESOURCE_NAME_NOT_FOUND  1814
#define ERROR_TIMEOUT_                 1460

/* ==================================================================== */
/* Windows structures this package needs                                */
/* ==================================================================== */

typedef struct {
    HWND hwnd, hwndInsertAfter;
    int x, y, cx, cy;
    UINT flags;
} WINDOWPOS;

typedef struct {
    POINT ptReserved, ptMaxSize, ptMaxPosition, ptMinTrackSize, ptMaxTrackSize;
} MINMAXINFO;

typedef struct {
    RECT rgrc[3];
    WINDOWPOS *lppos;
} NCCALCSIZE_PARAMS;

typedef struct {
    UINT style;
    WNDPROC lpfnWndProc;
    int cbClsExtra, cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HBRUSH hbrBackground;
    LPCWSTR lpszMenuName, lpszClassName;
} WNDCLASSW;

typedef struct {
    UINT style;
    WNDPROC lpfnWndProc;
    int cbClsExtra, cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HBRUSH hbrBackground;
    LPCSTR lpszMenuName, lpszClassName;
} WNDCLASSA;

typedef struct {
    UINT length, flags, showCmd;
    POINT ptMinPosition, ptMaxPosition;
    RECT rcNormalPosition;
} WINDOWPLACEMENT;

typedef struct {
    DWORD cbSize, dwFlags;
    HWND hwndTrack;
    DWORD dwHoverTime;
} TRACKMOUSEEVENT;

typedef struct {
    DWORD cbSize;
    RECT rcMonitor, rcWork;
    DWORD dwFlags;
} MONITORINFO;
typedef struct {
    MONITORINFO mi;
    CHAR szDevice[32];
} MONITORINFOEXA;
typedef struct {
    MONITORINFO mi;
    WCHAR szDevice[32];
} MONITORINFOEXW;

typedef struct {
    CHAR dmDeviceName[32];
    WORD dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
    DWORD dmFields;
    union {
        struct { SHORT dmOrientation, dmPaperSize, dmPaperLength, dmPaperWidth, dmScale, dmCopies, dmDefaultSource, dmPrintQuality; };
        struct { POINT dmPosition; DWORD dmDisplayOrientation, dmDisplayFixedOutput; };
    };
    SHORT dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
    CHAR dmFormName[32];
    WORD dmLogPixels;
    DWORD dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
    DWORD dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2, dmPanningWidth, dmPanningHeight;
} DEVMODEA;

typedef struct {
    WCHAR dmDeviceName[32];
    WORD dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
    DWORD dmFields;
    union {
        struct { SHORT dmOrientation, dmPaperSize, dmPaperLength, dmPaperWidth, dmScale, dmCopies, dmDefaultSource, dmPrintQuality; };
        struct { POINT dmPosition; DWORD dmDisplayOrientation, dmDisplayFixedOutput; };
    };
    SHORT dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
    WCHAR dmFormName[32];
    WORD dmLogPixels;
    DWORD dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
    DWORD dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2, dmPanningWidth, dmPanningHeight;
} DEVMODEW;
#define DM_BITSPERPEL       0x00040000u
#define DM_PELSWIDTH        0x00080000u
#define DM_PELSHEIGHT       0x00100000u
#define DM_DISPLAYFLAGS     0x00200000u
#define DM_DISPLAYFREQUENCY 0x00400000u
#define ENUM_CURRENT_SETTINGS  ((DWORD)-1)
#define ENUM_REGISTRY_SETTINGS ((DWORD)-2)
#define DISP_CHANGE_SUCCESSFUL 0
#define DISP_CHANGE_BADMODE    (-2)

typedef struct {
    UINT cbSize;
    int iTabLength, iLeftMargin, iRightMargin;
    UINT uiLengthDrawn;
} DRAWTEXTPARAMS;

typedef struct {
    ULONG_PTR dwData;
    DWORD cbData;
    PVOID lpData;
} COPYDATASTRUCT;

typedef struct { DWORD dwSize, dwICC; } INITCOMMONCONTROLSEX;

typedef struct {
    DWORD lStructSize;
    HWND hwndOwner;
    HWND hInstance;
    COLORREF rgbResult;
    COLORREF *lpCustColors;
    DWORD Flags;
    LPARAM lCustData;
    void *lpfnHook;
    LPCSTR lpTemplateName;
} CHOOSECOLORA;

/* GDI */
typedef struct {
    LONG bmType, bmWidth, bmHeight, bmWidthBytes;
    WORD bmPlanes, bmBitsPixel;
    LPVOID bmBits;
} BITMAP;

typedef struct {
    BITMAP dsBm;
    BITMAPINFOHEADER dsBmih;
    DWORD dsBitfields[3];
    HANDLE dshSection;
    DWORD dsOffset;
} DIBSECTION;

typedef struct { UINT lbStyle; COLORREF lbColor; ULONG_PTR lbHatch; } LOGBRUSH;
typedef struct { UINT lopnStyle; POINT lopnWidth; COLORREF lopnColor; } LOGPEN;

typedef struct {
    LONG lfHeight, lfWidth, lfEscapement, lfOrientation, lfWeight;
    BYTE lfItalic, lfUnderline, lfStrikeOut, lfCharSet, lfOutPrecision, lfClipPrecision, lfQuality, lfPitchAndFamily;
    WCHAR lfFaceName[32];
} LOGFONTW;
typedef struct {
    LONG lfHeight, lfWidth, lfEscapement, lfOrientation, lfWeight;
    BYTE lfItalic, lfUnderline, lfStrikeOut, lfCharSet, lfOutPrecision, lfClipPrecision, lfQuality, lfPitchAndFamily;
    CHAR lfFaceName[32];
} LOGFONTA;

typedef struct {
    LONG tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading, tmAveCharWidth,
        tmMaxCharWidth, tmWeight, tmOverhang, tmDigitizedAspectX, tmDigitizedAspectY;
    WCHAR tmFirstChar, tmLastChar, tmDefaultChar, tmBreakChar;
    BYTE tmItalic, tmUnderlined, tmStruckOut, tmPitchAndFamily, tmCharSet;
} TEXTMETRICW;
typedef struct {
    LONG tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading, tmAveCharWidth,
        tmMaxCharWidth, tmWeight, tmOverhang, tmDigitizedAspectX, tmDigitizedAspectY;
    BYTE tmFirstChar, tmLastChar, tmDefaultChar, tmBreakChar;
    BYTE tmItalic, tmUnderlined, tmStruckOut, tmPitchAndFamily, tmCharSet;
} TEXTMETRICA;

typedef struct { WORD palVersion, palNumEntries; BYTE palPalEntry[1][4]; } LOGPALETTE;

_Static_assert(sizeof(WINDOWPOS) == 28, "WINDOWPOS");
_Static_assert(sizeof(MINMAXINFO) == 40, "MINMAXINFO");
_Static_assert(sizeof(NCCALCSIZE_PARAMS) == 52, "NCCALCSIZE_PARAMS");
_Static_assert(sizeof(WNDCLASSW) == 40 && sizeof(WNDCLASSA) == 40, "WNDCLASS");
_Static_assert(sizeof(WNDCLASSEXA) == 48, "WNDCLASSEXA");
_Static_assert(sizeof(CREATESTRUCTW) == 48 && offsetof(CREATESTRUCTW, lpszName) == 36, "CREATESTRUCTW");
_Static_assert(sizeof(PAINTSTRUCT) == 64, "PAINTSTRUCT");
_Static_assert(sizeof(WINDOWPLACEMENT) == 44, "WINDOWPLACEMENT");
_Static_assert(sizeof(TRACKMOUSEEVENT) == 16, "TRACKMOUSEEVENT");
_Static_assert(sizeof(MONITORINFO) == 40 && sizeof(MONITORINFOEXA) == 72 && sizeof(MONITORINFOEXW) == 104, "MONITORINFO");
_Static_assert(sizeof(DEVMODEA) == 156 && offsetof(DEVMODEA, dmBitsPerPel) == 104, "DEVMODEA");
_Static_assert(sizeof(DEVMODEW) == 220 && offsetof(DEVMODEW, dmBitsPerPel) == 168, "DEVMODEW");
_Static_assert(sizeof(MENUITEMINFOW) == 48 && sizeof(MENUITEMINFOA) == 48, "MENUITEMINFO");
_Static_assert(sizeof(BITMAP) == 24 && sizeof(DIBSECTION) == 84, "BITMAP");
_Static_assert(sizeof(BITMAPINFOHEADER) == 40, "BITMAPINFOHEADER");
_Static_assert(sizeof(LOGBRUSH) == 12 && sizeof(LOGPEN) == 16, "LOGBRUSH/LOGPEN");
_Static_assert(sizeof(LOGFONTW) == 92 && sizeof(LOGFONTA) == 60, "LOGFONT");
_Static_assert(sizeof(TEXTMETRICW) == 60 && sizeof(TEXTMETRICA) == 56, "TEXTMETRIC");
_Static_assert(sizeof(DRAWTEXTPARAMS) == 20 && sizeof(COPYDATASTRUCT) == 12, "DRAWTEXTPARAMS");
_Static_assert(sizeof(CHOOSECOLORA) == 36, "CHOOSECOLORA");

/* ==================================================================== */
/* Base services (user32_base.c)                                         */
/* ==================================================================== */

void win_lock(void);
void win_unlock(void);

/* Handle table shared by windows, menus, icons/cursors and GDI objects.
 * A handle is (uniq << 16) | (index << 2): never 0, never a small kernel
 * handle value, and a stale handle stops matching once its slot is
 * reused. */
enum {
    WH_ANY = 0, WH_WINDOW, WH_MENU, WH_ICON, WH_DC, WH_BITMAP, WH_BRUSH, WH_PEN,
    WH_FONT, WH_RGN, WH_PALETTE, WH_HOOK, WH_NTYPES
};
HANDLE wh_alloc(void *obj, int type);
void *wh_get(HANDLE h, int type);      /* NULL if invalid or of another type */
int wh_type(HANDLE h);                 /* WH_* or 0 */
void wh_free(HANDLE h);
/* Iterates over all objects of a type; returns the next index or -1. */
int wh_next(int type, int index, void **obj, HANDLE *h);

/* Milliseconds on the GetTickCount clock. */
DWORD win_ticks(void);

/* String helpers. Results are malloc'd; NULL in, NULL out. Integer
 * resources (IS_INTRESOURCE) are returned as is. */
WCHAR *win_a2w_dup(LPCSTR s);
char *win_w2a_dup(LPCWSTR s);
/* Case-insensitive compare of a string or atom name against a class or
 * property name. */
int win_name_eq(LPCWSTR a, LPCWSTR b);

/* Module resources (the .rsrc section of a mapped PE image). type and name
 * are integer ids (IS_INTRESOURCE) or strings. Returns the data and its
 * size, or NULL. */
const void *win_find_resource(HMODULE mod, LPCWSTR type, LPCWSTR name, DWORD *size);
#define RT_CURSOR_      1
#define RT_BITMAP_      2
#define RT_ICON_        3
#define RT_MENU_        4
#define RT_DIALOG_      5
#define RT_STRING_      6
#define RT_GROUP_CURSOR_ 12
#define RT_GROUP_ICON_  14
#define WIN_RES(id) ((LPCWSTR)(uintptr_t)(id))

/* ==================================================================== */
/* Window classes (user32_class.c)                                       */
/* ==================================================================== */

struct wclass {
    struct wclass *next;
    ATOM atom;
    WCHAR *name;
    UINT style;
    WNDPROC proc;
    int unicode;            /* proc expects Unicode messages */
    int cls_extra, wnd_extra;
    HINSTANCE hinst;
    HICON icon, icon_sm;
    HCURSOR cursor;
    HBRUSH background;
    WCHAR *menu_name;       /* string or integer resource */
    char *menu_name_a;      /* GetClassInfoExA view of menu_name */
    char *name_a;
    int system;             /* built-in (BUTTON, EDIT, #32770, ...) */
    int windows;            /* live windows of this class */
    BYTE *extra;
};
struct wclass *class_find(LPCWSTR name, HINSTANCE hinst);
/* Global atoms (class names, window messages, properties): 0xC000+. */
ATOM win_atom_add(LPCWSTR name);
ATOM win_atom_find(LPCWSTR name);
LPCWSTR win_atom_name(ATOM a);
void class_init(void);
/* Native procs of built-in classes, for the A/W layer. */
int class_is_builtin_proc(WNDPROC proc);
/* The dialog class (#32770) */
#define DIALOG_CLASS_ATOM 0x8002
LRESULT CALLBACK dlg_default_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

/* Records which character set a window procedure expects, so that
 * CallWindowProcA/W can convert text messages for it. */
void winproc_set_unicode(WNDPROC proc, int unicode);
int winproc_is_unicode(WNDPROC proc, int dflt);

/* ==================================================================== */
/* Windows (user32_window.c)                                             */
/* ==================================================================== */

struct wprop { struct wprop *next; WCHAR *name; ATOM atom; HANDLE data; };

struct win {
    HWND hwnd;
    DWORD tid;
    struct wclass *cls;
    WNDPROC proc;
    int unicode;
    DWORD style, exstyle;
    struct win *parent;         /* the desktop for top-level windows */
    HWND owner;                 /* top-level windows */
    struct win *children;       /* first child, top of the z-order */
    struct win *next, *prev;    /* siblings */
    RECT rect;                  /* window rect, parent client coordinates */
    WCHAR *text;
    HINSTANCE hinst;
    UINT_PTR id;                /* child id, or HMENU of top-level windows */
    LONG_PTR userdata;
    BYTE *extra;
    int extra_size;
    struct wprop *props;
    int refs;                   /* calls in progress */
    int destroyed;              /* DestroyWindow ran (handle freed) */
    int destroying;
    int created;                /* WM_CREATE succeeded */
    int need_size;              /* WM_SIZE/WM_MOVE due at the first show */
    int minimized, maximized;
    RECT normal_rect;
    /* painting */
    RECT update;
    int need_paint;             /* a WM_PAINT is due */
    int need_erase;
    int redraw_off;             /* WM_SETREDRAW FALSE */
    /* dialogs */
    int is_dialog;
    int dlg_unicode;            /* the dialog procedure's character set */
    int dlg_modal;
    int dlg_defid;
    int dlg_ended;
    INT_PTR dlg_result;
    HFONT font;
    /* built-in controls keep their state here */
    void *ctl;
    void (*ctl_free)(struct win *w);
    /* video */
    int is_viewport;
    uint32_t *fb;               /* composited client area for partial blits */
    int fb_w, fb_h;
};

#define WIN_DESKTOP_INDEX 1
struct win *win_get(HWND h);          /* NULL (ERROR_INVALID_WINDOW_HANDLE) if invalid */
struct win *win_get_quiet(HWND h);    /* same, without setting the last error */
struct win *win_desktop(void);
void win_addref(struct win *w);
void win_release(struct win *w);
int win_is_visible(struct win *w);    /* the window and all its ancestors */
void win_client_to_screen(struct win *w, POINT *pt);
void win_screen_to_client(struct win *w, POINT *pt);
void win_client_size(struct win *w, int *cx, int *cy);
struct win *win_toplevel(struct win *w);
int win_is_child_of(struct win *parent, struct win *w);   /* w is a descendant */
HWND win_create(DWORD exstyle, LPCWSTR cls, LPCWSTR title, DWORD style, int x, int y, int cx, int cy,
                HWND parent, HMENU menu, HINSTANCE hinst, LPVOID param, int unicode);
BOOL win_destroy(HWND hwnd);
LRESULT win_def_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, int unicode);
/* Sets the window's text (WM_SETTEXT default processing). */
void win_set_text(struct win *w, LPCWSTR text);
/* Focus and activation */
HWND win_set_focus(HWND hwnd);
HWND win_get_focus(void);
HWND win_get_active(void);
BOOL win_set_active(HWND hwnd, int mouse);
/* The window shown on the host (the game's viewport). */
struct win *win_video_window(void);
/* Window a host mouse event goes to (capture, or the window under the
 * cursor, or the active window). */
struct win *win_mouse_target(POINT screen_pt);
/* Called when a viewport window changes size or visibility. */
void win_video_update(void);
/* Makes w the shown window if there is no viewport window (a full-size
 * blit to a visible top-level window). */
void win_adopt_video(struct win *w);
/* Host window focus changed (WM_ACTIVATEAPP / WM_NCACTIVATE only). */
void win_host_focus(int gained);
/* Screen size reported to the game. */
void win_screen_size(int *w, int *h);

/* ==================================================================== */
/* Messages (user32_msg.c)                                               */
/* ==================================================================== */

/* Calls a window procedure with the right character set: caller_unicode
 * describes wp/lp as the caller passes them. */
LRESULT win_call_proc(HWND hwnd, WNDPROC proc, int proc_unicode, int caller_unicode,
                      UINT msg, WPARAM wp, LPARAM lp);
/* SendMessage semantics on the calling thread. */
LRESULT win_send(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, int unicode);
BOOL win_post(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
/* Sends to all top-level windows of the calling thread. */
void win_send_toplevels(UINT msg, WPARAM wp, LPARAM lp);
/* Marks the thread's queue as having a paint request (wakes GetMessage). */
void msg_wake_thread(DWORD tid);
/* Removes all queued messages and timers of a window being destroyed. */
void msg_purge_window(HWND hwnd);
/* Mouse capture and cursor shape */
HWND msg_get_capture(void);
HWND msg_set_capture(HWND hwnd);
HCURSOR msg_set_cursor(HCURSOR cursor);
/* Cursor */
void msg_get_cursor_pos(POINT *pt);
int msg_cursor_count(void);
/* Keyboard state (synchronous, as of the last retrieved message) */
SHORT msg_key_state(int vk);
/* Called by ShowWindow/DestroyWindow so input goes somewhere sensible. */
void msg_window_gone(HWND hwnd);

/* ==================================================================== */
/* Painting and window DCs (user32_paint.c)                              */
/* ==================================================================== */

void paint_invalidate(struct win *w, const RECT *r, int erase, int children);
HDC paint_begin(HWND hwnd, PAINTSTRUCT *ps);
void paint_end(HWND hwnd, const PAINTSTRUCT *ps);
void paint_validate(struct win *w, const RECT *r);
/* Finds a window of thread tid that needs a WM_PAINT and clears its
 * request. Returns the window handle or NULL. */
HWND paint_take_request(DWORD tid, HWND filter);

/* ==================================================================== */
/* GDI (gdi32.c)                                                         */
/* ==================================================================== */

enum { DC_MEMORY, DC_WINDOW, DC_SCREEN };
/* A DC for a window (GetDC/BeginPaint) or the screen (hwnd NULL). */
HDC gdi_window_dc(HWND hwnd);
/* Frees a window or screen DC; 0 for memory DCs (ReleaseDC fails). */
int gdi_release_dc(HDC hdc);
/* Default GUI font, for WM_GETFONT. */
HFONT gdi_default_font(void);
HGDIOBJ gdi_stock_object(int index);
/* Text metrics of the fixed 8x16 cell font every DC uses. */
#define GDI_CHAR_W 8
#define GDI_CHAR_H 16
/* Creates a 32 bpp DIB from a BITMAPINFO + bits (resource bitmaps). */
HBITMAP gdi_create_dib_from_packed(const BITMAPINFO *bmi, DWORD size);

/* ==================================================================== */
/* Menus, resources, misc (user32_misc.c)                               */
/* ==================================================================== */

BOOL menu_destroy(HMENU h);
int menu_is_valid(HMENU h);

/* ==================================================================== */
/* Dialogs (user32_dialog.c)                                             */
/* ==================================================================== */

/* GetDlgItem's lookup without side effects. */
struct win *dlg_find_item(struct win *dlg, int id);

/* ==================================================================== */
/* Host video extras (video.c)                                           */
/* ==================================================================== */

/* Relative mouse mode (cursor hidden and confined) on or off. video.c only
 * enables it when the window is fullscreen or RL_RELMOUSE=1. */
void rl_video_set_relative_mouse(int on);
/* 1 once rl_video_init has succeeded. */
int rl_video_ready(void);
/* The Windows cursor as the game should see it over the shown window:
 * shown or not, position in client (game) pixels. video.c draws it over
 * software frames when the host shows no pointer (RL_SOFTCURSOR). */
void rl_video_set_soft_cursor(int shown, int x, int y);
/* Size the window will have before it exists (RL_WINDOW or 640x480). */
void rl_video_default_size(int *w, int *h);
