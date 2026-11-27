/* wsock32 / ws2_32: Winsock 1.1 on host BSD sockets.
 *
 * IpDrv.dll imports wsock32 by ordinal: accept, bind, closesocket,
 * connect, getsockname, getsockopt, htonl, htons, inet_addr, ioctlsocket,
 * listen, ntohl, ntohs, recv, recvfrom, select, send, sendto, setsockopt,
 * shutdown, socket, gethostbyname, gethostname, WSAGetLastError and
 * WSAStartup(0x101). It runs its sockets non-blocking (FIONBIO), sets
 * SO_REUSEADDR, SO_BROADCAST, SO_LINGER, SO_RCVBUF/SO_SNDBUF and reads the
 * buffer sizes back, polls with select(nfds = socket + 1, ...), loops on
 * recvfrom until WSAEWOULDBLOCK (10035), resolves its own host name for
 * the address it advertises, and retries gethostbyname in its resolver
 * thread unless the error is WSAHOST_NOT_FOUND or WSANO_DATA. It reads
 * hostent->h_addrtype as a 16-bit field at offset 8, and WSADATA's
 * iMaxSockets/iMaxUdpDg at offsets 390/392.
 *
 * Windows differences handled here: SOCKETs are not fds (and select takes
 * arrays of them, not bitmaps; it is done with poll so any fd value
 * works), option levels and numbers differ (and IPPROTO_IP options differ
 * between wsock32 and ws2_32), struct linger has 16-bit fields, hostent
 * has 16-bit fields, accepted sockets inherit non-blocking mode, send
 * never raises SIGPIPE, a non-blocking connect reports WSAEWOULDBLOCK,
 * oversized datagrams fail with WSAEMSGSIZE instead of being silently
 * truncated, UDP port-unreachable reports WSAECONNRESET, Linux reports
 * doubled socket buffer sizes, and the local host name resolves to the
 * machine's interface addresses (as Windows does) rather than to whatever
 * /etc/hosts says. Errors set the thread's last error, which is what
 * WSAGetLastError reads. Error mapping follows Wine's ws2_32. */
#define _GNU_SOURCE
#include "rl.h"
#include "misc_win.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Every Winsock export exists in both DLLs with the same ordinal. */
#define WS_EXPORT(ord, name, fn)                  \
    RL_EXPORT_ORD("wsock32.dll", ord, name, fn);  \
    RL_EXPORT_ORD("ws2_32.dll", ord, name, fn)

#define LOBYTE_(w) ((BYTE)((w) & 0xff))
#define HIBYTE_(w) ((BYTE)(((w) >> 8) & 0xff))

static int wsa_started;

static void set_wsa_error(DWORD e)
{
    rl_set_last_error(e);
}

static DWORD errno_to_wsa(int e)
{
    switch (e) {
    case 0: return 0;
    case EINTR: return WSAEINTR;
    case EBADF: return WSAENOTSOCK;
    case EACCES: case EPERM: return WSAEACCES;
    case EFAULT: return WSAEFAULT;
    case EINVAL: return WSAEINVAL;
    case EMFILE: case ENFILE: return WSAEMFILE;
    case EAGAIN: return WSAEWOULDBLOCK;
    case EINPROGRESS: return WSAEINPROGRESS;
    case EALREADY: return WSAEALREADY;
    case ENOTSOCK: return WSAENOTSOCK;
    case EDESTADDRREQ: return WSAEDESTADDRREQ;
    case EMSGSIZE: return WSAEMSGSIZE;
    case EPROTOTYPE: return WSAEPROTOTYPE;
    case ENOPROTOOPT: return WSAENOPROTOOPT;
    case EPROTONOSUPPORT: return WSAEPROTONOSUPPORT;
    case ESOCKTNOSUPPORT: return WSAESOCKTNOSUPPORT;
    case EOPNOTSUPP: return WSAEOPNOTSUPP;
    case EPFNOSUPPORT: return WSAEPFNOSUPPORT;
    case EAFNOSUPPORT: return WSAEAFNOSUPPORT;
    case EADDRINUSE: return WSAEADDRINUSE;
    case EADDRNOTAVAIL: return WSAEADDRNOTAVAIL;
    case ENETDOWN: return WSAENETDOWN;
    case ENETUNREACH: return WSAENETUNREACH;
    case ENETRESET: return WSAENETRESET;
    case ECONNABORTED: return WSAECONNABORTED;
    case ECONNRESET: return WSAECONNRESET;
    case EPIPE: case ESHUTDOWN: return WSAESHUTDOWN;
    case ENOBUFS: case ENOMEM: return WSAENOBUFS;
    case EISCONN: return WSAEISCONN;
    case ENOTCONN: return WSAENOTCONN;
    case ETOOMANYREFS: return WSAETOOMANYREFS;
    case ETIMEDOUT: return WSAETIMEDOUT;
    case ECONNREFUSED: return WSAECONNREFUSED;
    case ELOOP: return WSAELOOP;
    case ENAMETOOLONG: return WSAENAMETOOLONG;
    case EHOSTDOWN: return WSAEHOSTDOWN;
    case EHOSTUNREACH: return WSAEHOSTUNREACH;
    case ENOTEMPTY: return WSAENOTEMPTY;
    case EUSERS: return WSAEUSERS;
    case EDQUOT: return WSAEDQUOT;
    case ESTALE: return WSAESTALE;
    case EREMOTE: return WSAEREMOTE;
    default:
        WARN("winsock: unmapped errno %d (%s)", e, strerror(e));
        return WSAEINVAL;
    }
}

static int fail_errno(void)
{
    set_wsa_error(errno_to_wsa(errno));
    return SOCKET_ERROR;
}

static int check_init(void)
{
    if (wsa_started <= 0) {
        set_wsa_error(WSANOTINITIALISED);
        return -1;
    }
    return 0;
}

/* ---- SOCKET values ----
 * SOCKET = 0x10000 + fd * 4: handle-like, never 0 or INVALID_SOCKET, and
 * decodable without a table. The socket type of fds we created is kept
 * for the datagram-specific behaviour of recv. */

#define SOCK_BASE 0x10000u
#define MAX_TRACKED 4096
static signed char sock_types[MAX_TRACKED];

static SOCKET fd_to_sock(int fd)
{
    return SOCK_BASE + (SOCKET)fd * 4;
}

static void track(int fd, int type)
{
    if (fd >= 0 && fd < MAX_TRACKED)
        sock_types[fd] = (signed char)type;
}

/* The host fd of a SOCKET, or -1 with WSAENOTSOCK. */
static int sock_fd(SOCKET s)
{
    if (s < SOCK_BASE || (s & 3) || s == INVALID_SOCKET)
        goto bad;
    int fd = (int)((s - SOCK_BASE) / 4);
    if (fd < MAX_TRACKED) {
        if (sock_types[fd])
            return fd;
        goto bad;
    }
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISSOCK(st.st_mode))
        return fd;
bad:
    set_wsa_error(WSAENOTSOCK);
    return -1;
}

static int sock_type(int fd)
{
    if (fd < MAX_TRACKED && sock_types[fd])
        return sock_types[fd];
    int type = 0;
    socklen_t len = sizeof type;
    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len);
    return type;
}

/* ---- Addresses ----
 * sockaddr_in and sockaddr_in6 have the Windows layout on Linux; only
 * AF_INET6 has another number (23 vs 10). */

static int addr_from_win(const void *wa, int wlen, struct sockaddr_storage *ss, socklen_t *len)
{
    if (!wa || wlen < (int)sizeof(USHORT) || (size_t)wlen > sizeof *ss) {
        set_wsa_error(WSAEFAULT);
        return -1;
    }
    memset(ss, 0, sizeof *ss);
    memcpy(ss, wa, (size_t)wlen);
    USHORT fam;
    memcpy(&fam, wa, sizeof fam);
    if (fam == WS_AF_INET6)
        ss->ss_family = AF_INET6;
    *len = (socklen_t)wlen;
    return 0;
}

static int addr_to_win(const struct sockaddr_storage *ss, socklen_t len, void *wa, int *wlen)
{
    if (!wa || !wlen)
        return 0;
    if (*wlen < 0 || (socklen_t)*wlen < len) {
        set_wsa_error(WSAEFAULT);
        return -1;
    }
    memcpy(wa, ss, len);
    if (ss->ss_family == AF_INET6) {
        USHORT fam = WS_AF_INET6;
        memcpy(wa, &fam, sizeof fam);
    }
    *wlen = (int)len;
    return 0;
}

static int host_family(int af)
{
    if (af == WS_AF_INET6)
        return AF_INET6;
    if (af == WS_AF_UNSPEC)
        return AF_INET;
    return af;
}

/* ---- Startup ---- */

static int WINAPI ws_WSAStartup(WORD version, LPWSADATA data)
{
    TRACE("WSAStartup(%04x)", version);
    if (data) {
        /* Like Wine: the version asked for (capped at 2.2), 2.2 as the
         * highest, and the 1.x limits a 1.x caller looks at. */
        WORD v = version;
        if (LOBYTE_(v) > 2 || (LOBYTE_(v) == 2 && HIBYTE_(v) > 2))
            v = 0x0202;
        memset(data, 0, sizeof *data);
        data->wVersion = v;
        data->wHighVersion = 0x0202;
        strcpy(data->szDescription, "WinSock 2.0");
        strcpy(data->szSystemStatus, "Running");
        data->iMaxSockets = LOBYTE_(version) == 1 ? 32767 : 0;
        data->iMaxUdpDg = LOBYTE_(version) == 1 ? 65467 : 0;
    }
    if (!LOBYTE_(version))
        return WSAVERNOTSUPPORTED;
    if (!data)
        return WSAEFAULT;
    __atomic_add_fetch(&wsa_started, 1, __ATOMIC_SEQ_CST);
    return 0;
}

static int WINAPI ws_WSACleanup(void)
{
    if (check_init())
        return SOCKET_ERROR;
    __atomic_sub_fetch(&wsa_started, 1, __ATOMIC_SEQ_CST);
    return 0;
}

static int WINAPI ws_WSAGetLastError(void)
{
    return (int)rl_get_last_error();
}

static void WINAPI ws_WSASetLastError(int e)
{
    rl_set_last_error((DWORD)e);
}

/* ---- Sockets ---- */

static SOCKET WINAPI ws_socket(int af, int type, int protocol)
{
    if (check_init())
        return INVALID_SOCKET;
    int fd = socket(host_family(af), type | SOCK_CLOEXEC, protocol);
    if (fd < 0) {
        fail_errno();
        return INVALID_SOCKET;
    }
    track(fd, type);
    TRACE("socket(%d, %d, %d) = fd %d", af, type, protocol, fd);
    return fd_to_sock(fd);
}

static int WINAPI ws_closesocket(SOCKET s)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (fd < MAX_TRACKED)
        sock_types[fd] = 0;
    if (close(fd) && errno != EINTR)
        return fail_errno();
    return 0;
}

static int WINAPI ws_bind(SOCKET s, const void *name, int namelen)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    struct sockaddr_storage ss;
    socklen_t len;
    if (fd < 0 || addr_from_win(name, namelen, &ss, &len))
        return SOCKET_ERROR;
    if (bind(fd, (struct sockaddr *)&ss, len))
        return fail_errno();
    return 0;
}

static int WINAPI ws_connect(SOCKET s, const void *name, int namelen)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    struct sockaddr_storage ss;
    socklen_t len;
    if (fd < 0 || addr_from_win(name, namelen, &ss, &len))
        return SOCKET_ERROR;
    int r;
    do
        r = connect(fd, (struct sockaddr *)&ss, len);
    while (r && errno == EINTR);
    if (r) {
        if (errno == EINPROGRESS) {
            set_wsa_error(WSAEWOULDBLOCK);   /* Windows' answer for a non-blocking connect */
            return SOCKET_ERROR;
        }
        return fail_errno();
    }
    return 0;
}

static int WINAPI ws_listen(SOCKET s, int backlog)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (listen(fd, backlog < 0 ? SOMAXCONN : backlog))
        return fail_errno();
    return 0;
}

static SOCKET WINAPI ws_accept(SOCKET s, void *addr, int *addrlen)
{
    if (check_init())
        return INVALID_SOCKET;
    int fd = sock_fd(s);
    if (fd < 0)
        return INVALID_SOCKET;
    if (addr && addrlen && *addrlen < (int)sizeof(WS_sockaddr_in)) {
        set_wsa_error(WSAEFAULT);
        return INVALID_SOCKET;
    }
    struct sockaddr_storage ss;
    socklen_t len = sizeof ss;
    int nfd;
    do
        nfd = accept4(fd, (struct sockaddr *)&ss, &len, SOCK_CLOEXEC);
    while (nfd < 0 && errno == EINTR);
    if (nfd < 0) {
        fail_errno();
        return INVALID_SOCKET;
    }
    /* Windows: the new socket has the listening socket's properties. */
    int fl = fcntl(fd, F_GETFL);
    if (fl >= 0 && (fl & O_NONBLOCK))
        fcntl(nfd, F_SETFL, fcntl(nfd, F_GETFL) | O_NONBLOCK);
    track(nfd, sock_type(fd));
    if (addr && addrlen && addr_to_win(&ss, len, addr, addrlen)) {
        close(nfd);
        if (nfd < MAX_TRACKED)
            sock_types[nfd] = 0;
        return INVALID_SOCKET;
    }
    return fd_to_sock(nfd);
}

static int WINAPI ws_shutdown(SOCKET s, int how)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (how < 0 || how > 2) {
        set_wsa_error(WSAEINVAL);
        return SOCKET_ERROR;
    }
    if (shutdown(fd, how))   /* SD_RECEIVE/SD_SEND/SD_BOTH = SHUT_RD/WR/RDWR */
        return fail_errno();
    return 0;
}

static int sockname(SOCKET s, void *name, int *namelen, int peer)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (!name || !namelen) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    struct sockaddr_storage ss;
    socklen_t len = sizeof ss;
    if ((peer ? getpeername : getsockname)(fd, (struct sockaddr *)&ss, &len)) {
        /* An unbound socket: Windows says WSAEINVAL, Linux reports 0.0.0.0:0. */
        return fail_errno();
    }
    if (!peer && ss.ss_family == AF_INET && ((struct sockaddr_in *)&ss)->sin_port == 0 &&
        ((struct sockaddr_in *)&ss)->sin_addr.s_addr == 0) {
        set_wsa_error(WSAEINVAL);
        return SOCKET_ERROR;
    }
    return addr_to_win(&ss, len, name, namelen) ? SOCKET_ERROR : 0;
}

static int WINAPI ws_getsockname(SOCKET s, void *name, int *namelen)
{
    return sockname(s, name, namelen, 0);
}

static int WINAPI ws_getpeername(SOCKET s, void *name, int *namelen)
{
    return sockname(s, name, namelen, 1);
}

static int WINAPI ws_ioctlsocket(SOCKET s, LONG cmd, ULONG *argp)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (!argp) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    int v;
    switch ((DWORD)cmd) {
    case WS_FIONBIO: {
        int fl = fcntl(fd, F_GETFL);
        if (fl < 0 || fcntl(fd, F_SETFL, *argp ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK)))
            return fail_errno();
        return 0;
    }
    case WS_FIONREAD: {
        /* Under box64's 32-bit mode ioctl(FIONREAD) succeeds without
         * writing its result, so the value is checked against a peek:
         * the next datagram's size, or what a stream has buffered (up to
         * the peek buffer). */
        v = -1;
        if (ioctl(fd, FIONREAD, &v))
            return fail_errno();
        if (v < 0) {
            static char peek[65536];   /* contents never read */
            ssize_t n = recv(fd, peek, sizeof peek, MSG_PEEK | MSG_DONTWAIT | MSG_TRUNC);
            v = n > 0 ? (int)n : 0;
        }
        *argp = (ULONG)v;
        return 0;
    }
    case WS_SIOCATMARK:
        if (ioctl(fd, SIOCATMARK, &v))
            return fail_errno();
        *argp = v ? TRUE : FALSE;
        return 0;
    default:
        FIXME("ioctlsocket: command 0x%08x not supported", (unsigned)cmd);
        set_wsa_error(WSAEINVAL);
        return SOCKET_ERROR;
    }
}

/* ---- Socket options ---- */

enum { OPT_INT, OPT_BUF, OPT_LINGER, OPT_DONTLINGER, OPT_TIMEO, OPT_ERROR, OPT_IGNORE,
       OPT_DONTFRAG, OPT_RAW };

struct opt_map { int level, opt, hlevel, hopt, kind; };

static const struct opt_map sol_opts[] = {
    { WS_SOL_SOCKET, WS_SO_DEBUG, SOL_SOCKET, SO_DEBUG, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_ACCEPTCONN, SOL_SOCKET, SO_ACCEPTCONN, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_REUSEADDR, SOL_SOCKET, SO_REUSEADDR, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_KEEPALIVE, SOL_SOCKET, SO_KEEPALIVE, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_DONTROUTE, SOL_SOCKET, SO_DONTROUTE, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_BROADCAST, SOL_SOCKET, SO_BROADCAST, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_USELOOPBACK, 0, 0, OPT_IGNORE },
    { WS_SOL_SOCKET, WS_SO_LINGER, SOL_SOCKET, SO_LINGER, OPT_LINGER },
    { WS_SOL_SOCKET, WS_SO_DONTLINGER, SOL_SOCKET, SO_LINGER, OPT_DONTLINGER },
    { WS_SOL_SOCKET, WS_SO_OOBINLINE, SOL_SOCKET, SO_OOBINLINE, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_EXCLUSIVEADDRUSE, 0, 0, OPT_IGNORE },
    { WS_SOL_SOCKET, WS_SO_SNDBUF, SOL_SOCKET, SO_SNDBUF, OPT_BUF },
    { WS_SOL_SOCKET, WS_SO_RCVBUF, SOL_SOCKET, SO_RCVBUF, OPT_BUF },
    { WS_SOL_SOCKET, WS_SO_SNDLOWAT, SOL_SOCKET, SO_SNDLOWAT, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_RCVLOWAT, SOL_SOCKET, SO_RCVLOWAT, OPT_INT },
    { WS_SOL_SOCKET, WS_SO_SNDTIMEO, SOL_SOCKET, SO_SNDTIMEO, OPT_TIMEO },
    { WS_SOL_SOCKET, WS_SO_RCVTIMEO, SOL_SOCKET, SO_RCVTIMEO, OPT_TIMEO },
    { WS_SOL_SOCKET, WS_SO_ERROR, SOL_SOCKET, SO_ERROR, OPT_ERROR },
    { WS_SOL_SOCKET, WS_SO_TYPE, SOL_SOCKET, SO_TYPE, OPT_INT },
    { WS_IPPROTO_TCP, WS_TCP_NODELAY, IPPROTO_TCP, TCP_NODELAY, OPT_INT },
};

static const struct opt_map ip_opts_v1[] = {
    { WS_IPPROTO_IP, WS1_IP_OPTIONS, IPPROTO_IP, IP_OPTIONS, OPT_RAW },
    { WS_IPPROTO_IP, WS1_IP_MULTICAST_IF, IPPROTO_IP, IP_MULTICAST_IF, OPT_RAW },
    { WS_IPPROTO_IP, WS1_IP_MULTICAST_TTL, IPPROTO_IP, IP_MULTICAST_TTL, OPT_INT },
    { WS_IPPROTO_IP, WS1_IP_MULTICAST_LOOP, IPPROTO_IP, IP_MULTICAST_LOOP, OPT_INT },
    { WS_IPPROTO_IP, WS1_IP_ADD_MEMBERSHIP, IPPROTO_IP, IP_ADD_MEMBERSHIP, OPT_RAW },
    { WS_IPPROTO_IP, WS1_IP_DROP_MEMBERSHIP, IPPROTO_IP, IP_DROP_MEMBERSHIP, OPT_RAW },
    { WS_IPPROTO_IP, WS1_IP_TTL, IPPROTO_IP, IP_TTL, OPT_INT },
    { WS_IPPROTO_IP, WS1_IP_TOS, IPPROTO_IP, IP_TOS, OPT_INT },
    { WS_IPPROTO_IP, WS1_IP_DONTFRAGMENT, IPPROTO_IP, IP_MTU_DISCOVER, OPT_DONTFRAG },
};

static const struct opt_map ip_opts_v2[] = {
    { WS_IPPROTO_IP, WS2_IP_OPTIONS, IPPROTO_IP, IP_OPTIONS, OPT_RAW },
    { WS_IPPROTO_IP, WS2_IP_HDRINCL, IPPROTO_IP, IP_HDRINCL, OPT_INT },
    { WS_IPPROTO_IP, WS2_IP_TOS, IPPROTO_IP, IP_TOS, OPT_INT },
    { WS_IPPROTO_IP, WS2_IP_TTL, IPPROTO_IP, IP_TTL, OPT_INT },
    { WS_IPPROTO_IP, WS2_IP_MULTICAST_IF, IPPROTO_IP, IP_MULTICAST_IF, OPT_RAW },
    { WS_IPPROTO_IP, WS2_IP_MULTICAST_TTL, IPPROTO_IP, IP_MULTICAST_TTL, OPT_INT },
    { WS_IPPROTO_IP, WS2_IP_MULTICAST_LOOP, IPPROTO_IP, IP_MULTICAST_LOOP, OPT_INT },
    { WS_IPPROTO_IP, WS2_IP_ADD_MEMBERSHIP, IPPROTO_IP, IP_ADD_MEMBERSHIP, OPT_RAW },
    { WS_IPPROTO_IP, WS2_IP_DROP_MEMBERSHIP, IPPROTO_IP, IP_DROP_MEMBERSHIP, OPT_RAW },
    { WS_IPPROTO_IP, WS2_IP_DONTFRAGMENT, IPPROTO_IP, IP_MTU_DISCOVER, OPT_DONTFRAG },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const struct opt_map *find_opt(int level, int opt, int v2)
{
    const struct opt_map *t;
    size_t n;
    if (level == WS_IPPROTO_IP) {
        t = v2 ? ip_opts_v2 : ip_opts_v1;
        n = v2 ? COUNT(ip_opts_v2) : COUNT(ip_opts_v1);
    } else if (level == WS_SOL_SOCKET || level == WS_IPPROTO_TCP) {
        t = sol_opts;
        n = COUNT(sol_opts);
    } else {
        set_wsa_error(WSAEINVAL);
        return NULL;
    }
    for (size_t i = 0; i < n; i++)
        if (t[i].level == level && t[i].opt == opt)
            return &t[i];
    FIXME("winsock: socket option level 0x%x option 0x%x not supported", level, opt);
    set_wsa_error(WSAENOPROTOOPT);
    return NULL;
}

/* A BOOL or int option value; Windows also takes shorter values. */
static int read_int_opt(const char *val, int len, int *out)
{
    if (len >= 4) {
        memcpy(out, val, 4);
    } else if (len >= 1) {
        *out = (unsigned char)val[0];
    } else {
        set_wsa_error(WSAEFAULT);
        return -1;
    }
    return 0;
}

static int set_opt(SOCKET s, int level, int opt, const char *val, int len, int v2)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (!val && len) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    const struct opt_map *m = find_opt(level, opt, v2);
    if (!m)
        return SOCKET_ERROR;
    int iv, r;
    struct linger lg;
    struct timeval tv;
    switch (m->kind) {
    case OPT_IGNORE:
        return 0;
    case OPT_INT:
    case OPT_BUF:
    case OPT_ERROR:
        if (read_int_opt(val, len, &iv))
            return SOCKET_ERROR;
        r = setsockopt(fd, m->hlevel, m->hopt, &iv, sizeof iv);
        break;
    case OPT_LINGER: {
        WS_linger wl;
        if (len < (int)sizeof wl) {
            set_wsa_error(WSAEFAULT);
            return SOCKET_ERROR;
        }
        memcpy(&wl, val, sizeof wl);
        lg.l_onoff = wl.l_onoff;
        lg.l_linger = wl.l_linger;
        r = setsockopt(fd, m->hlevel, m->hopt, &lg, sizeof lg);
        break;
    }
    case OPT_DONTLINGER:
        if (read_int_opt(val, len, &iv))
            return SOCKET_ERROR;
        lg.l_onoff = iv ? 0 : 1;
        lg.l_linger = 0;
        r = setsockopt(fd, m->hlevel, m->hopt, &lg, sizeof lg);
        break;
    case OPT_TIMEO:
        if (read_int_opt(val, len, &iv))
            return SOCKET_ERROR;
        tv.tv_sec = (DWORD)iv / 1000;
        tv.tv_usec = ((DWORD)iv % 1000) * 1000;
        r = setsockopt(fd, m->hlevel, m->hopt, &tv, sizeof tv);
        break;
    case OPT_DONTFRAG:
        if (read_int_opt(val, len, &iv))
            return SOCKET_ERROR;
        iv = iv ? IP_PMTUDISC_DO : IP_PMTUDISC_DONT;
        r = setsockopt(fd, m->hlevel, m->hopt, &iv, sizeof iv);
        break;
    default:
        r = setsockopt(fd, m->hlevel, m->hopt, val, (socklen_t)len);
        break;
    }
    if (r)
        return fail_errno();
    return 0;
}

static int get_opt(SOCKET s, int level, int opt, char *val, int *len, int v2)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (!val || !len) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    const struct opt_map *m = find_opt(level, opt, v2);
    if (!m)
        return SOCKET_ERROR;
    if (m->kind != OPT_RAW && *len < (m->kind == OPT_LINGER ? (int)sizeof(WS_linger) : 4)) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    int iv = 0;
    socklen_t hl = sizeof iv;
    struct linger lg;
    struct timeval tv;
    switch (m->kind) {
    case OPT_IGNORE:
        break;
    case OPT_INT:
    case OPT_BUF:
    case OPT_ERROR:
    case OPT_DONTFRAG:
        if (getsockopt(fd, m->hlevel, m->hopt, &iv, &hl))
            return fail_errno();
        if (m->kind == OPT_BUF)
            iv /= 2;   /* Linux reports twice what was set, for its bookkeeping */
        else if (m->kind == OPT_ERROR)
            iv = (int)errno_to_wsa(iv);
        else if (m->kind == OPT_DONTFRAG)
            iv = iv == IP_PMTUDISC_DO;
        break;
    case OPT_LINGER:
    case OPT_DONTLINGER:
        hl = sizeof lg;
        if (getsockopt(fd, m->hlevel, m->hopt, &lg, &hl))
            return fail_errno();
        if (m->kind == OPT_LINGER) {
            WS_linger wl = { (USHORT)lg.l_onoff, (USHORT)lg.l_linger };
            memcpy(val, &wl, sizeof wl);
            *len = sizeof wl;
            return 0;
        }
        iv = !lg.l_onoff;
        break;
    case OPT_TIMEO:
        hl = sizeof tv;
        if (getsockopt(fd, m->hlevel, m->hopt, &tv, &hl))
            return fail_errno();
        iv = (int)(tv.tv_sec * 1000 + tv.tv_usec / 1000);
        break;
    default: {
        socklen_t rl = (socklen_t)*len;
        if (getsockopt(fd, m->hlevel, m->hopt, val, &rl))
            return fail_errno();
        *len = (int)rl;
        return 0;
    }
    }
    memcpy(val, &iv, 4);
    *len = 4;
    return 0;
}

static int WINAPI ws1_setsockopt(SOCKET s, int level, int opt, const char *val, int len)
{
    return set_opt(s, level, opt, val, len, 0);
}

static int WINAPI ws2_setsockopt(SOCKET s, int level, int opt, const char *val, int len)
{
    return set_opt(s, level, opt, val, len, 1);
}

static int WINAPI ws1_getsockopt(SOCKET s, int level, int opt, char *val, int *len)
{
    return get_opt(s, level, opt, val, len, 0);
}

static int WINAPI ws2_getsockopt(SOCKET s, int level, int opt, char *val, int *len)
{
    return get_opt(s, level, opt, val, len, 1);
}

/* ---- Data ---- */

static int map_msg_flags(int flags)
{
    int h = 0;
    if (flags & WS_MSG_OOB) h |= MSG_OOB;
    if (flags & WS_MSG_PEEK) h |= MSG_PEEK;
    if (flags & WS_MSG_DONTROUTE) h |= MSG_DONTROUTE;
    return h;
}

/* The receive path shared by recv and recvfrom. MSG_TRUNC makes Linux
 * report a datagram's real length, so oversized ones fail as on Windows
 * (with the truncated data in the buffer). */
static int do_recv(SOCKET s, char *buf, int len, int flags, void *from, int *fromlen)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (len < 0 || (!buf && len)) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    int dgram = sock_type(fd) == SOCK_DGRAM;
    int hflags = map_msg_flags(flags) | (dgram ? MSG_TRUNC : 0);
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    ssize_t n;
    do
        n = recvfrom(fd, buf, (size_t)len, hflags, from ? (struct sockaddr *)&ss : NULL, from ? &sl : NULL);
    while (n < 0 && errno == EINTR);
    if (n < 0) {
        if (dgram && errno == ECONNREFUSED) {
            set_wsa_error(WSAECONNRESET);
            return SOCKET_ERROR;
        }
        return fail_errno();
    }
    if (from && fromlen && addr_to_win(&ss, sl, from, fromlen))
        return SOCKET_ERROR;
    if (dgram && n > len) {
        set_wsa_error(WSAEMSGSIZE);
        return SOCKET_ERROR;
    }
    return (int)n;
}

static int WINAPI ws_recv(SOCKET s, char *buf, int len, int flags)
{
    return do_recv(s, buf, len, flags, NULL, NULL);
}

static int WINAPI ws_recvfrom(SOCKET s, char *buf, int len, int flags, void *from, int *fromlen)
{
    return do_recv(s, buf, len, flags, from, fromlen);
}

static int do_send(SOCKET s, const char *buf, int len, int flags, const void *to, int tolen)
{
    if (check_init())
        return SOCKET_ERROR;
    int fd = sock_fd(s);
    if (fd < 0)
        return SOCKET_ERROR;
    if (len < 0 || (!buf && len)) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    if (to && addr_from_win(to, tolen, &ss, &sl))
        return SOCKET_ERROR;
    ssize_t n;
    do
        n = sendto(fd, buf, (size_t)len, map_msg_flags(flags) | MSG_NOSIGNAL,
                   to ? (struct sockaddr *)&ss : NULL, sl);
    while (n < 0 && errno == EINTR);
    if (n < 0)
        return fail_errno();
    return (int)n;
}

static int WINAPI ws_send(SOCKET s, const char *buf, int len, int flags)
{
    return do_send(s, buf, len, flags, NULL, 0);
}

static int WINAPI ws_sendto(SOCKET s, const char *buf, int len, int flags, const void *to, int tolen)
{
    return do_send(s, buf, len, flags, to, tolen);
}

/* ---- select ---- */

/* A failed non-blocking connect: Linux flags it writable with an error,
 * Windows reports it only in exceptfds. */
static int connect_failed(int fd, short revents)
{
    if (!(revents & POLLERR) || sock_type(fd) != SOCK_STREAM)
        return 0;
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    return getpeername(fd, (struct sockaddr *)&ss, &sl) && errno == ENOTCONN;
}

static int WINAPI ws_select(int nfds, WS_fd_set *rd, WS_fd_set *wr, WS_fd_set *ex, const WS_timeval *timeout)
{
    if (check_init())
        return SOCKET_ERROR;
    UINT nr = rd ? rd->fd_count : 0, nw = wr ? wr->fd_count : 0, nx = ex ? ex->fd_count : 0;
    UINT total = nr + nw + nx;
    if (!total) {
        set_wsa_error(WSAEINVAL);   /* Windows does not sleep in an empty select */
        return SOCKET_ERROR;
    }
    struct pollfd stackfds[64];
    struct pollfd *pfd = total <= 64 ? stackfds : malloc(total * sizeof *pfd);
    if (!pfd) {
        set_wsa_error(WSAENOBUFS);
        return SOCKET_ERROR;
    }
    WS_fd_set *sets[3] = { rd, wr, ex };
    UINT counts[3] = { nr, nw, nx };
    static const short events[3] = { POLLIN, POLLOUT, POLLPRI };
    UINT k = 0;
    for (int s = 0; s < 3; s++) {
        for (UINT i = 0; i < counts[s]; i++, k++) {
            int fd = sock_fd(sets[s]->fd_array[i]);
            if (fd < 0) {
                if (pfd != stackfds)
                    free(pfd);
                return SOCKET_ERROR;
            }
            pfd[k].fd = fd;
            pfd[k].events = events[s];
            pfd[k].revents = 0;
        }
    }

    int ms = -1;
    struct timespec deadline;
    if (timeout) {
        long sec = timeout->tv_sec < 0 ? 0 : timeout->tv_sec;
        long usec = timeout->tv_usec < 0 ? 0 : timeout->tv_usec;
        int64_t total_ms = (int64_t)sec * 1000 + (usec + 999) / 1000;
        ms = total_ms > 0x7fffffff ? 0x7fffffff : (int)total_ms;
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        deadline.tv_sec += ms / 1000;
        deadline.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000L;
        }
    }
    int n;
    for (;;) {
        n = poll(pfd, total, ms);
        if (n >= 0 || errno != EINTR)
            break;
        if (timeout) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            int64_t left = (int64_t)(deadline.tv_sec - now.tv_sec) * 1000 +
                           (deadline.tv_nsec - now.tv_nsec) / 1000000;
            ms = left < 0 ? 0 : (int)left;
        }
    }
    if (n < 0) {
        int e = errno;
        if (pfd != stackfds)
            free(pfd);
        errno = e;
        return fail_errno();
    }

    int ready = 0;
    k = 0;
    for (int s = 0; s < 3; s++) {
        UINT out = 0;
        for (UINT i = 0; i < counts[s]; i++, k++) {
            short re = pfd[k].revents;
            int hit;
            if (s == 0)
                hit = (re & (POLLIN | POLLHUP | POLLERR)) != 0;
            else if (s == 1)
                hit = (re & POLLOUT) && !connect_failed(pfd[k].fd, re);
            else
                hit = (re & POLLPRI) || connect_failed(pfd[k].fd, re);
            if (hit)
                sets[s]->fd_array[out++] = sets[s]->fd_array[i];
        }
        if (sets[s])
            sets[s]->fd_count = out;
        ready += (int)out;
    }
    if (pfd != stackfds)
        free(pfd);
    return ready;
}

static int WINAPI ws___WSAFDIsSet(SOCKET s, WS_fd_set *set)
{
    for (UINT i = 0; set && i < set->fd_count; i++)
        if (set->fd_array[i] == s)
            return 1;
    return 0;
}

/* ---- Byte order and addresses ---- */

static DWORD WINAPI ws_htonl(DWORD v) { return __builtin_bswap32(v); }
static USHORT WINAPI ws_htons(USHORT v) { return __builtin_bswap16(v); }

static DWORD WINAPI ws_inet_addr(const char *cp)
{
    if (!cp)
        return INADDR_NONE;
    return inet_addr(cp);
}

/* ---- Database functions ----
 * Results live in per-thread storage, valid until the thread's next call,
 * as on Windows. */

struct db_tls {
    union {
        WS_hostent he;
        WS_servent se;
        WS_protoent pe;
    } u;
    char *list1[33];
    char *list2[33];
    char buf[4096];
    char ntoa[16];
};

/* One buffer per thread (Winsock's results are per thread too). A plain
 * __thread pointer, not a pthread key: box64's 32-bit mode crashes in
 * pthread_key_create. The buffer of a thread that exits is not freed;
 * the game's network threads live as long as the game. */
static __thread struct db_tls *db_tls_ptr;

static struct db_tls *db_tls(void)
{
    if (!db_tls_ptr)
        db_tls_ptr = calloc(1, sizeof *db_tls_ptr);
    return db_tls_ptr;
}

/* Appends len bytes to the thread buffer; NULL when full. */
static char *db_put(struct db_tls *t, size_t *used, const void *data, size_t len)
{
    if (*used + len > sizeof t->buf)
        return NULL;
    char *p = t->buf + *used;
    memcpy(p, data, len);
    *used += len;
    return p;
}

static char **db_strlist(struct db_tls *t, size_t *used, char **list, char *const *src)
{
    int n = 0;
    for (; src && src[n] && n < 32; n++)
        if (!(list[n] = db_put(t, used, src[n], strlen(src[n]) + 1)))
            break;
    list[n] = NULL;
    return list;
}

static WS_hostent *make_hostent(const char *name, char *const *aliases, int af, int addrlen,
                                char *const *addrs)
{
    struct db_tls *t = db_tls();
    if (!t) {
        set_wsa_error(WSAENOBUFS);
        return NULL;
    }
    size_t used = 0;
    WS_hostent *he = &t->u.he;
    he->h_name = db_put(t, &used, name ? name : "", strlen(name ? name : "") + 1);
    he->h_aliases = db_strlist(t, &used, t->list1, aliases);
    he->h_addrtype = (SHORT)(af == AF_INET6 ? WS_AF_INET6 : af);
    he->h_length = (SHORT)addrlen;
    int n = 0;
    for (; addrs && addrs[n] && n < 32; n++) {
        used = (used + 3) & ~(size_t)3;
        if (!(t->list2[n] = db_put(t, &used, addrs[n], (size_t)addrlen)))
            break;
    }
    t->list2[n] = NULL;
    he->h_addr_list = t->list2;
    return he;
}

static DWORD herrno_to_wsa(int h)
{
    switch (h) {
    case HOST_NOT_FOUND: return WSAHOST_NOT_FOUND;
    case TRY_AGAIN: return WSATRY_AGAIN;
    case NO_DATA: return WSANO_DATA;
    default: return WSANO_RECOVERY;
    }
}

/* Windows resolves its own name to its interface addresses: non-loopback
 * IPv4 ones first, loopback if there is nothing else. */
static WS_hostent *local_hostent(const char *name)
{
    struct ifaddrs *ifa = NULL;
    struct in_addr addrs[32];
    int n = 0;
    if (getifaddrs(&ifa) == 0) {
        for (int pass = 0; pass < 2 && !n; pass++) {
            for (struct ifaddrs *i = ifa; i && n < 32; i = i->ifa_next) {
                if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP))
                    continue;
                int loop = (i->ifa_flags & IFF_LOOPBACK) != 0;
                if (loop != pass)
                    continue;
                addrs[n++] = ((struct sockaddr_in *)i->ifa_addr)->sin_addr;
            }
        }
        freeifaddrs(ifa);
    }
    if (!n)
        addrs[n++].s_addr = htonl(INADDR_LOOPBACK);
    char *ptrs[33];
    for (int i = 0; i < n; i++)
        ptrs[i] = (char *)&addrs[i];
    ptrs[n] = NULL;
    return make_hostent(name, NULL, AF_INET, 4, ptrs);
}

static WS_hostent *WINAPI ws_gethostbyname(const char *name)
{
    if (check_init())
        return NULL;
    char self[256] = "";
    gethostname(self, sizeof self - 1);
    if (!name || !*name || !strcasecmp(name, self)) {
        TRACE("gethostbyname(%s): local addresses", name ? name : "(null)");
        return local_hostent(self);
    }
    struct hostent he, *res = NULL;
    size_t size = 8192;
    char *buf = NULL;
    int herr = 0, r;
    do {
        free(buf);
        buf = malloc(size);
        if (!buf)
            break;
        r = gethostbyname_r(name, &he, buf, size, &res, &herr);
        size *= 2;
    } while (r == ERANGE && size <= 1 << 20);
    WS_hostent *out = NULL;
    if (res)
        out = make_hostent(res->h_name, res->h_aliases, res->h_addrtype, res->h_length, res->h_addr_list);
    else
        set_wsa_error(herrno_to_wsa(herr));
    free(buf);
    TRACE("gethostbyname(%s) = %p", name, (void *)out);
    return out;
}

static WS_hostent *WINAPI ws_gethostbyaddr(const char *addr, int len, int type)
{
    if (check_init())
        return NULL;
    if (!addr) {
        set_wsa_error(WSAEFAULT);
        return NULL;
    }
    struct hostent he, *res = NULL;
    size_t size = 8192;
    char *buf = NULL;
    int herr = 0, r;
    do {
        free(buf);
        buf = malloc(size);
        if (!buf)
            break;
        r = gethostbyaddr_r(addr, (socklen_t)len, host_family(type), &he, buf, size, &res, &herr);
        size *= 2;
    } while (r == ERANGE && size <= 1 << 20);
    WS_hostent *out = NULL;
    if (res)
        out = make_hostent(res->h_name, res->h_aliases, res->h_addrtype, res->h_length, res->h_addr_list);
    else
        set_wsa_error(herrno_to_wsa(herr));
    free(buf);
    return out;
}

static int WINAPI ws_gethostname(char *name, int namelen)
{
    if (check_init())
        return SOCKET_ERROR;
    char host[256];
    if (gethostname(host, sizeof host))
        return fail_errno();
    host[sizeof host - 1] = 0;
    if (!name || namelen < 0 || strlen(host) + 1 > (size_t)namelen) {
        set_wsa_error(WSAEFAULT);
        return SOCKET_ERROR;
    }
    strcpy(name, host);
    return 0;
}

static WS_protoent *make_protoent(const struct protoent *p)
{
    struct db_tls *t = db_tls();
    size_t used = 0;
    t->u.pe.p_name = db_put(t, &used, p->p_name, strlen(p->p_name) + 1);
    t->u.pe.p_aliases = db_strlist(t, &used, t->list1, p->p_aliases);
    t->u.pe.p_proto = (SHORT)p->p_proto;
    return &t->u.pe;
}

static WS_protoent *WINAPI ws_getprotobyname(const char *name)
{
    if (check_init())
        return NULL;
    struct protoent pe, *res = NULL;
    char buf[4096];
    if (!name || getprotobyname_r(name, &pe, buf, sizeof buf, &res) || !res) {
        set_wsa_error(WSANO_DATA);
        return NULL;
    }
    return make_protoent(res);
}

static WS_protoent *WINAPI ws_getprotobynumber(int number)
{
    if (check_init())
        return NULL;
    struct protoent pe, *res = NULL;
    char buf[4096];
    if (getprotobynumber_r(number, &pe, buf, sizeof buf, &res) || !res) {
        set_wsa_error(WSANO_DATA);
        return NULL;
    }
    return make_protoent(res);
}

static WS_servent *make_servent(const struct servent *s)
{
    struct db_tls *t = db_tls();
    size_t used = 0;
    t->u.se.s_name = db_put(t, &used, s->s_name, strlen(s->s_name) + 1);
    t->u.se.s_aliases = db_strlist(t, &used, t->list1, s->s_aliases);
    t->u.se.s_port = (SHORT)s->s_port;   /* network order, as both keep it */
    t->u.se.s_proto = db_put(t, &used, s->s_proto, strlen(s->s_proto) + 1);
    return &t->u.se;
}

/* box64's 32-bit mode forwards getservbyname but not the _r variants or
 * getservbyport, so lookups go through getservbyname under a lock, and
 * ports through a table of the services UE1 networking could ask for. */
static pthread_mutex_t serv_lock = PTHREAD_MUTEX_INITIALIZER;

static WS_servent *WINAPI ws_getservbyname(const char *name, const char *proto)
{
    if (check_init())
        return NULL;
    WS_servent *r = NULL;
    pthread_mutex_lock(&serv_lock);
    struct servent *res = name ? getservbyname(name, proto) : NULL;
    if (res)
        r = make_servent(res);
    pthread_mutex_unlock(&serv_lock);
    if (!r)
        set_wsa_error(WSANO_DATA);
    return r;
}

static WS_servent *WINAPI ws_getservbyport(int port, const char *proto)
{
    static const struct { int port; const char *name, *proto; } known[] = {
        { 21, "ftp", "tcp" }, { 23, "telnet", "tcp" }, { 25, "smtp", "tcp" },
        { 53, "domain", "udp" }, { 80, "http", "tcp" }, { 123, "ntp", "udp" },
        { 443, "https", "tcp" },
    };
    if (check_init())
        return NULL;
    int host_port = ntohs((uint16_t)port);
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (known[i].port != host_port || (proto && strcmp(proto, known[i].proto)))
            continue;
        char *aliases[] = { NULL };
        struct servent se = { (char *)known[i].name, aliases, port, (char *)known[i].proto };
        return make_servent(&se);
    }
    set_wsa_error(WSANO_DATA);
    return NULL;
}

/* in_addr arrives by value: four bytes on the stack. */
static char *WINAPI ws_inet_ntoa(DWORD addr)
{
    struct db_tls *t = db_tls();
    const BYTE *b = (const BYTE *)&addr;
    snprintf(t->ntoa, sizeof t->ntoa, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return t->ntoa;
}

/* ---- Asynchronous and blocking-hook API: not provided ----
 * IpDrv does not import these; callers get a clean failure. */

static int WINAPI ws_WSAAsyncSelect(SOCKET s, HWND hwnd, UINT msg, LONG events)
{
    FIXME("WSAAsyncSelect not supported");
    set_wsa_error(WSAEINVAL);
    return SOCKET_ERROR;
}

static HANDLE async_fail(const char *what)
{
    FIXME("%s not supported", what);
    set_wsa_error(WSAENOBUFS);
    return NULL;
}

static HANDLE WINAPI ws_WSAAsyncGetHostByAddr(HWND hwnd, UINT msg, const char *addr, int len, int type,
                                              char *buf, int buflen)
{
    return async_fail("WSAAsyncGetHostByAddr");
}

static HANDLE WINAPI ws_WSAAsyncGetHostByName(HWND hwnd, UINT msg, const char *name, char *buf, int buflen)
{
    return async_fail("WSAAsyncGetHostByName");
}

static HANDLE WINAPI ws_WSAAsyncGetProtoByNumber(HWND hwnd, UINT msg, int number, char *buf, int buflen)
{
    return async_fail("WSAAsyncGetProtoByNumber");
}

static HANDLE WINAPI ws_WSAAsyncGetProtoByName(HWND hwnd, UINT msg, const char *name, char *buf, int buflen)
{
    return async_fail("WSAAsyncGetProtoByName");
}

static HANDLE WINAPI ws_WSAAsyncGetServByPort(HWND hwnd, UINT msg, int port, const char *proto, char *buf,
                                              int buflen)
{
    return async_fail("WSAAsyncGetServByPort");
}

static HANDLE WINAPI ws_WSAAsyncGetServByName(HWND hwnd, UINT msg, const char *name, const char *proto,
                                              char *buf, int buflen)
{
    return async_fail("WSAAsyncGetServByName");
}

static int WINAPI ws_WSACancelAsyncRequest(HANDLE h)
{
    set_wsa_error(WSAEINVAL);
    return SOCKET_ERROR;
}

static void *WINAPI ws_WSASetBlockingHook(void *fn)
{
    set_wsa_error(WSAEOPNOTSUPP);   /* gone in Winsock 2 as well */
    return NULL;
}

static int WINAPI ws_WSAUnhookBlockingHook(void)
{
    return 0;
}

static int WINAPI ws_WSACancelBlockingCall(void)
{
    return 0;
}

static BOOL WINAPI ws_WSAIsBlocking(void)
{
    return FALSE;
}

/* ---- Export table (Winsock 1.1 ordinals, the same in ws2_32) ---- */

WS_EXPORT(1, "accept", ws_accept);
WS_EXPORT(2, "bind", ws_bind);
WS_EXPORT(3, "closesocket", ws_closesocket);
WS_EXPORT(4, "connect", ws_connect);
WS_EXPORT(5, "getpeername", ws_getpeername);
WS_EXPORT(6, "getsockname", ws_getsockname);
RL_EXPORT_ORD("wsock32.dll", 7, "getsockopt", ws1_getsockopt);
RL_EXPORT_ORD("ws2_32.dll", 7, "getsockopt", ws2_getsockopt);
WS_EXPORT(8, "htonl", ws_htonl);
WS_EXPORT(9, "htons", ws_htons);
WS_EXPORT(10, "inet_addr", ws_inet_addr);
WS_EXPORT(11, "inet_ntoa", ws_inet_ntoa);
WS_EXPORT(12, "ioctlsocket", ws_ioctlsocket);
WS_EXPORT(13, "listen", ws_listen);
WS_EXPORT(14, "ntohl", ws_htonl);
WS_EXPORT(15, "ntohs", ws_htons);
WS_EXPORT(16, "recv", ws_recv);
WS_EXPORT(17, "recvfrom", ws_recvfrom);
WS_EXPORT(18, "select", ws_select);
WS_EXPORT(19, "send", ws_send);
WS_EXPORT(20, "sendto", ws_sendto);
RL_EXPORT_ORD("wsock32.dll", 21, "setsockopt", ws1_setsockopt);
RL_EXPORT_ORD("ws2_32.dll", 21, "setsockopt", ws2_setsockopt);
WS_EXPORT(22, "shutdown", ws_shutdown);
WS_EXPORT(23, "socket", ws_socket);
WS_EXPORT(51, "gethostbyaddr", ws_gethostbyaddr);
WS_EXPORT(52, "gethostbyname", ws_gethostbyname);
WS_EXPORT(53, "getprotobyname", ws_getprotobyname);
WS_EXPORT(54, "getprotobynumber", ws_getprotobynumber);
WS_EXPORT(55, "getservbyname", ws_getservbyname);
WS_EXPORT(56, "getservbyport", ws_getservbyport);
WS_EXPORT(57, "gethostname", ws_gethostname);
WS_EXPORT(101, "WSAAsyncSelect", ws_WSAAsyncSelect);
WS_EXPORT(102, "WSAAsyncGetHostByAddr", ws_WSAAsyncGetHostByAddr);
WS_EXPORT(103, "WSAAsyncGetHostByName", ws_WSAAsyncGetHostByName);
WS_EXPORT(104, "WSAAsyncGetProtoByNumber", ws_WSAAsyncGetProtoByNumber);
WS_EXPORT(105, "WSAAsyncGetProtoByName", ws_WSAAsyncGetProtoByName);
WS_EXPORT(106, "WSAAsyncGetServByPort", ws_WSAAsyncGetServByPort);
WS_EXPORT(107, "WSAAsyncGetServByName", ws_WSAAsyncGetServByName);
WS_EXPORT(108, "WSACancelAsyncRequest", ws_WSACancelAsyncRequest);
WS_EXPORT(109, "WSASetBlockingHook", ws_WSASetBlockingHook);
WS_EXPORT(110, "WSAUnhookBlockingHook", ws_WSAUnhookBlockingHook);
WS_EXPORT(111, "WSAGetLastError", ws_WSAGetLastError);
WS_EXPORT(112, "WSASetLastError", ws_WSASetLastError);
WS_EXPORT(113, "WSACancelBlockingCall", ws_WSACancelBlockingCall);
WS_EXPORT(114, "WSAIsBlocking", ws_WSAIsBlocking);
WS_EXPORT(115, "WSAStartup", ws_WSAStartup);
WS_EXPORT(116, "WSACleanup", ws_WSACleanup);
WS_EXPORT(151, "__WSAFDIsSet", ws___WSAFDIsSet);
