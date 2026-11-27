/* Types and constants private to the kernel32 NLS/info package
 * (src/k32_nls.c, src/k32_info.c) that win32.h does not provide. */
#pragma once

#include "win32.h"

#define ERROR_MR_MID_NOT_FOUND          317
#define ERROR_BUFFER_OVERFLOW           111
#define ERROR_NO_UNICODE_TRANSLATION    1113
#define ERROR_RESOURCE_TYPE_NOT_FOUND   1813

#define MAX_COMPUTERNAME_LENGTH 15

#define VER_PLATFORM_WIN32_NT   2
#define VER_NT_WORKSTATION      1
#define VER_SUITE_SINGLEUSERTS  0x100

/* The Windows XP SP3 identity reported to the game. */
#define RL_WIN_MAJOR  5
#define RL_WIN_MINOR  1
#define RL_WIN_BUILD  2600
#define RL_WIN_SP     3

typedef struct {
    DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber, dwPlatformId;
    CHAR szCSDVersion[128];
    WORD wServicePackMajor, wServicePackMinor, wSuiteMask;
    BYTE wProductType, wReserved;
} OSVERSIONINFOEXA;

typedef struct {
    DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber, dwPlatformId;
    WCHAR szCSDVersion[128];
    WORD wServicePackMajor, wServicePackMinor, wSuiteMask;
    BYTE wProductType, wReserved;
} OSVERSIONINFOEXW;

typedef struct {
    DWORD dwLength, dwMemoryLoad;
    ULONGLONG ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile,
              ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
} MEMORYSTATUSEX;

typedef struct {
    UINT NumDigits, LeadingZero, Grouping;
    LPSTR lpDecimalSep, lpThousandSep;
    UINT NegativeOrder;
} NUMBERFMTA;

typedef struct {
    UINT NumDigits, LeadingZero, Grouping;
    LPWSTR lpDecimalSep, lpThousandSep;
    UINT NegativeOrder;
} NUMBERFMTW;

typedef struct {
    UINT NumDigits, LeadingZero, Grouping;
    LPSTR lpDecimalSep, lpThousandSep;
    UINT NegativeOrder, PositiveOrder;
    LPSTR lpCurrencySymbol;
} CURRENCYFMTA;

typedef struct {
    UINT NumDigits, LeadingZero, Grouping;
    LPWSTR lpDecimalSep, lpThousandSep;
    UINT NegativeOrder, PositiveOrder;
    LPWSTR lpCurrencySymbol;
} CURRENCYFMTW;

_Static_assert(sizeof(OSVERSIONINFOA) == 148, "OSVERSIONINFOA size");
_Static_assert(sizeof(OSVERSIONINFOW) == 276, "OSVERSIONINFOW size");
_Static_assert(sizeof(OSVERSIONINFOEXA) == 156, "OSVERSIONINFOEXA size");
_Static_assert(sizeof(OSVERSIONINFOEXW) == 284, "OSVERSIONINFOEXW size");
_Static_assert(sizeof(MEMORYSTATUS) == 32, "MEMORYSTATUS size");
_Static_assert(sizeof(MEMORYSTATUSEX) == 64, "MEMORYSTATUSEX size");
_Static_assert(sizeof(STARTUPINFOA) == 68 && sizeof(STARTUPINFOW) == 68, "STARTUPINFO size");
_Static_assert(sizeof(CPINFO) == 20, "CPINFO size");
_Static_assert(sizeof(NUMBERFMTA) == 24 && sizeof(NUMBERFMTW) == 24, "NUMBERFMT size");
_Static_assert(sizeof(CURRENCYFMTA) == 32 && sizeof(CURRENCYFMTW) == 32, "CURRENCYFMT size");
