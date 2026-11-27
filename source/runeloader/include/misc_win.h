/* Windows ABI definitions for the misc package (advapi32, shell32, ole32,
 * winmm, wsock32/ws2_32, openal32, steam_api), shared by the
 * implementations and their unit tests. */
#pragma once

#include "win32.h"

/* ---- advapi32: registry ---- */

#define HKEY_CLASSES_ROOT     ((HKEY)(uintptr_t)0x80000000u)
#define HKEY_CURRENT_USER     ((HKEY)(uintptr_t)0x80000001u)
#define HKEY_LOCAL_MACHINE    ((HKEY)(uintptr_t)0x80000002u)
#define HKEY_USERS            ((HKEY)(uintptr_t)0x80000003u)
#define HKEY_PERFORMANCE_DATA ((HKEY)(uintptr_t)0x80000004u)
#define HKEY_CURRENT_CONFIG   ((HKEY)(uintptr_t)0x80000005u)

#define REG_NONE                0
#define REG_SZ                  1
#define REG_EXPAND_SZ           2
#define REG_BINARY              3
#define REG_DWORD               4
#define REG_DWORD_BIG_ENDIAN    5
#define REG_LINK                6
#define REG_MULTI_SZ            7
#define REG_QWORD               11

#define KEY_QUERY_VALUE         0x0001
#define KEY_SET_VALUE           0x0002
#define KEY_CREATE_SUB_KEY      0x0004
#define KEY_ENUMERATE_SUB_KEYS  0x0008
#define KEY_READ                0x20019
#define KEY_WRITE               0x20006
#define KEY_ALL_ACCESS          0xF003F

#define REG_OPTION_NON_VOLATILE 0
#define REG_OPTION_VOLATILE     1
#define REG_CREATED_NEW_KEY     1
#define REG_OPENED_EXISTING_KEY 2

#define ERROR_BAD_PATHNAME      161
#define ERROR_NOACCESS          998
#define ERROR_BADKEY            1010
#define ERROR_KEY_DELETED       1018

/* ---- shell32 ---- */

#define CSIDL_DESKTOP           0x0000
#define CSIDL_PERSONAL          0x0005
#define CSIDL_FAVORITES         0x0006
#define CSIDL_MYMUSIC           0x000d
#define CSIDL_MYVIDEO           0x000e
#define CSIDL_DESKTOPDIRECTORY  0x0010
#define CSIDL_FONTS             0x0014
#define CSIDL_TEMPLATES         0x0015
#define CSIDL_APPDATA           0x001a
#define CSIDL_LOCAL_APPDATA     0x001c
#define CSIDL_INTERNET_CACHE    0x0020
#define CSIDL_COMMON_APPDATA    0x0023
#define CSIDL_WINDOWS           0x0024
#define CSIDL_SYSTEM            0x0025
#define CSIDL_PROGRAM_FILES     0x0026
#define CSIDL_MYPICTURES        0x0027
#define CSIDL_PROFILE           0x0028
#define CSIDL_COMMON_DOCUMENTS  0x002e
#define CSIDL_FLAG_CREATE       0x8000
#define CSIDL_FLAG_MASK         0xff00

/* The writable folder that stands in for the user's profile. */
#define MISC_HOME_WIN_A "C:\\Rune\\System\\.home"

/* ---- ole32 ---- */

#define COINIT_APARTMENTTHREADED 0x2
#define COINIT_MULTITHREADED     0x0
#define RPC_E_CHANGED_MODE       ((HRESULT)0x80010106)
#define CO_E_NOTINITIALIZED      ((HRESULT)0x800401F0)
#define CO_E_CLASSSTRING         ((HRESULT)0x800401F3)
#define REGDB_E_CLASSNOTREG      ((HRESULT)0x80040154)
#define CLASS_E_NOAGGREGATION    ((HRESULT)0x80040110)

/* ---- winmm ---- */

typedef UINT MMRESULT;
#define MMSYSERR_NOERROR      0
#define MMSYSERR_ERROR        1
#define MMSYSERR_BADDEVICEID  2
#define MMSYSERR_INVALHANDLE  5
#define MMSYSERR_NODRIVER     6
#define MMSYSERR_INVALPARAM   11
#define TIMERR_NOERROR        0
#define TIMERR_NOCANDO        97
#define JOYERR_PARMS          165
#define JOYERR_UNPLUGGED      167

#define TIME_ONESHOT                0x0000
#define TIME_PERIODIC               0x0001
#define TIME_CALLBACK_FUNCTION      0x0000
#define TIME_CALLBACK_EVENT_SET     0x0010
#define TIME_CALLBACK_EVENT_PULSE   0x0020
#define TIME_KILL_SYNCHRONOUS       0x0100

typedef void (CALLBACK *LPTIMECALLBACK)(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2);

typedef struct { UINT wPeriodMin, wPeriodMax; } TIMECAPS, *LPTIMECAPS;

#define TIME_MS 0x0001
typedef struct {
    UINT wType;
    union {
        DWORD ms, sample, cb, ticks;
        struct { BYTE hour, min, sec, frame, fps, dummy, pad[2]; } smpte;
        struct { DWORD songptrpos; } midi;
    } u;
} MMTIME, *LPMMTIME;

_Static_assert(sizeof(TIMECAPS) == 8, "TIMECAPS");
_Static_assert(sizeof(MMTIME) == 12, "MMTIME");

/* ---- wsock32 / ws2_32 ---- */

typedef UINT_PTR SOCKET;
#define INVALID_SOCKET ((SOCKET)~0u)
#define SOCKET_ERROR   (-1)

#define WS_AF_UNSPEC   0
#define WS_AF_INET     2
#define WS_AF_INET6    23

#define WS_SOL_SOCKET  0xffff
#define WS_IPPROTO_IP  0
#define WS_IPPROTO_TCP 6
#define WS_IPPROTO_UDP 17

#define WS_SO_DEBUG         0x0001
#define WS_SO_ACCEPTCONN    0x0002
#define WS_SO_REUSEADDR     0x0004
#define WS_SO_KEEPALIVE     0x0008
#define WS_SO_DONTROUTE     0x0010
#define WS_SO_BROADCAST     0x0020
#define WS_SO_USELOOPBACK   0x0040
#define WS_SO_LINGER        0x0080
#define WS_SO_OOBINLINE     0x0100
#define WS_SO_DONTLINGER    ((int)~WS_SO_LINGER)
#define WS_SO_EXCLUSIVEADDRUSE ((int)~WS_SO_REUSEADDR)
#define WS_SO_SNDBUF        0x1001
#define WS_SO_RCVBUF        0x1002
#define WS_SO_SNDLOWAT      0x1003
#define WS_SO_RCVLOWAT      0x1004
#define WS_SO_SNDTIMEO      0x1005
#define WS_SO_RCVTIMEO      0x1006
#define WS_SO_ERROR         0x1007
#define WS_SO_TYPE          0x1008
#define WS_TCP_NODELAY      0x0001

/* IPPROTO_IP options: Winsock 1.1 (wsock32.dll) numbering ... */
#define WS1_IP_OPTIONS          1
#define WS1_IP_MULTICAST_IF     2
#define WS1_IP_MULTICAST_TTL    3
#define WS1_IP_MULTICAST_LOOP   4
#define WS1_IP_ADD_MEMBERSHIP   5
#define WS1_IP_DROP_MEMBERSHIP  6
#define WS1_IP_TTL              7
#define WS1_IP_TOS              8
#define WS1_IP_DONTFRAGMENT     9
/* ... and Winsock 2 (ws2_32.dll) numbering. */
#define WS2_IP_OPTIONS          1
#define WS2_IP_HDRINCL          2
#define WS2_IP_TOS              3
#define WS2_IP_TTL              4
#define WS2_IP_MULTICAST_IF     9
#define WS2_IP_MULTICAST_TTL    10
#define WS2_IP_MULTICAST_LOOP   11
#define WS2_IP_ADD_MEMBERSHIP   12
#define WS2_IP_DROP_MEMBERSHIP  13
#define WS2_IP_DONTFRAGMENT     14

#define WS_FIONREAD   0x4004667f
#define WS_FIONBIO    0x8004667e
#define WS_SIOCATMARK 0x40047307

#define WS_MSG_OOB       0x1
#define WS_MSG_PEEK      0x2
#define WS_MSG_DONTROUTE 0x4
#define WS_MSG_PARTIAL   0x8000

#define WSABASEERR            10000
#define WSAEINTR              10004
#define WSAEBADF              10009
#define WSAEACCES             10013
#define WSAEFAULT             10014
#define WSAEINVAL             10022
#define WSAEMFILE             10024
#define WSAEWOULDBLOCK        10035
#define WSAEINPROGRESS        10036
#define WSAEALREADY           10037
#define WSAENOTSOCK           10038
#define WSAEDESTADDRREQ       10039
#define WSAEMSGSIZE           10040
#define WSAEPROTOTYPE         10041
#define WSAENOPROTOOPT        10042
#define WSAEPROTONOSUPPORT    10043
#define WSAESOCKTNOSUPPORT    10044
#define WSAEOPNOTSUPP         10045
#define WSAEPFNOSUPPORT       10046
#define WSAEAFNOSUPPORT       10047
#define WSAEADDRINUSE         10048
#define WSAEADDRNOTAVAIL      10049
#define WSAENETDOWN           10050
#define WSAENETUNREACH        10051
#define WSAENETRESET          10052
#define WSAECONNABORTED       10053
#define WSAECONNRESET         10054
#define WSAENOBUFS            10055
#define WSAEISCONN            10056
#define WSAENOTCONN           10057
#define WSAESHUTDOWN          10058
#define WSAETOOMANYREFS       10059
#define WSAETIMEDOUT          10060
#define WSAECONNREFUSED       10061
#define WSAELOOP              10062
#define WSAENAMETOOLONG       10063
#define WSAEHOSTDOWN          10064
#define WSAEHOSTUNREACH       10065
#define WSAENOTEMPTY          10066
#define WSAEPROCLIM           10067
#define WSAEUSERS             10068
#define WSAEDQUOT             10069
#define WSAESTALE             10070
#define WSAEREMOTE            10071
#define WSASYSNOTREADY        10091
#define WSAVERNOTSUPPORTED    10092
#define WSANOTINITIALISED     10093
#define WSAHOST_NOT_FOUND     11001
#define WSATRY_AGAIN          11002
#define WSANO_RECOVERY        11003
#define WSANO_DATA            11004

#define WSADESCRIPTION_LEN 256
#define WSASYS_STATUS_LEN  128

typedef struct {
    WORD wVersion;
    WORD wHighVersion;
    char szDescription[WSADESCRIPTION_LEN + 1];
    char szSystemStatus[WSASYS_STATUS_LEN + 1];
    unsigned short iMaxSockets;
    unsigned short iMaxUdpDg;
    char *lpVendorInfo;
} WSADATA, *LPWSADATA;

/* fd_count tells how many entries follow; programs may be built with a
 * larger FD_SETSIZE than 64, so the array is only nominally 64 long. */
#define WS_FD_SETSIZE 64
typedef struct {
    UINT fd_count;
    SOCKET fd_array[WS_FD_SETSIZE];
} WS_fd_set;

typedef struct { LONG tv_sec, tv_usec; } WS_timeval;
typedef struct { USHORT l_onoff, l_linger; } WS_linger;

typedef struct {
    char *h_name;
    char **h_aliases;
    SHORT h_addrtype;
    SHORT h_length;
    char **h_addr_list;
} WS_hostent;

typedef struct {
    char *s_name;
    char **s_aliases;
    SHORT s_port;
    char *s_proto;
} WS_servent;

typedef struct {
    char *p_name;
    char **p_aliases;
    SHORT p_proto;
} WS_protoent;

typedef struct {
    USHORT sin_family;
    USHORT sin_port;
    DWORD sin_addr;
    char sin_zero[8];
} WS_sockaddr_in;

_Static_assert(sizeof(WSADATA) == 400, "WSADATA size");
_Static_assert(offsetof(WSADATA, iMaxSockets) == 390, "WSADATA iMaxSockets");
_Static_assert(offsetof(WSADATA, iMaxUdpDg) == 392, "WSADATA iMaxUdpDg");
_Static_assert(offsetof(WSADATA, lpVendorInfo) == 396, "WSADATA lpVendorInfo");
_Static_assert(sizeof(WS_fd_set) == 260, "fd_set size");
_Static_assert(sizeof(WS_hostent) == 16, "hostent size");
_Static_assert(offsetof(WS_hostent, h_addrtype) == 8, "hostent h_addrtype");
_Static_assert(offsetof(WS_hostent, h_addr_list) == 12, "hostent h_addr_list");
_Static_assert(sizeof(WS_servent) == 16 && offsetof(WS_servent, s_proto) == 12, "servent");
_Static_assert(sizeof(WS_protoent) == 12, "protoent");
_Static_assert(sizeof(WS_linger) == 4, "linger");
_Static_assert(sizeof(WS_sockaddr_in) == 16, "sockaddr_in");

/* ---- steam_api ---- */

#define RUNE_STEAM_APPID 210950u

/* CCallbackBase from the Steamworks SDK the game was built with: a
 * vtable, the flags byte steam_api maintains and the callback id. */
typedef struct {
    void **vtbl;
    BYTE m_nCallbackFlags;
    int m_iCallback;
} steam_CCallbackBase;
#define STEAM_CALLBACK_FLAG_REGISTERED 0x01
#define STEAM_CALLBACK_FLAG_GAMESERVER 0x02

_Static_assert(offsetof(steam_CCallbackBase, m_nCallbackFlags) == 4, "CCallbackBase flags");
_Static_assert(offsetof(steam_CCallbackBase, m_iCallback) == 8, "CCallbackBase id");
