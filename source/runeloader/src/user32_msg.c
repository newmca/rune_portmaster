/* user32 messages: per-thread queues, Post/Peek/Get/Send/Dispatch,
 * TranslateMessage, timers, host input turned into keyboard and mouse
 * messages, key state, the virtual cursor, capture and cursor clipping,
 * and the ANSI/Unicode conversion of text messages between callers and
 * window procedures.
 *
 * Retrieval order (as in Wine): posted messages, WM_QUIT, input
 * (hardware) messages, WM_PAINT, WM_TIMER. Input messages have their own
 * list, so a WM_CHAR posted by TranslateMessage is retrieved before the
 * next key's WM_KEYDOWN, and consecutive WM_MOUSEMOVEs are coalesced as
 * Windows does (WinDrv sums every pending mouse move relative to the
 * client centre, which only works if there is at most one).
 *
 * GetKeyState is the synchronous state: it changes when a keyboard or
 * mouse-button message is removed from the queue, which is what WinDrv's
 * UpdateInput expects. GetAsyncKeyState is the state of the host input
 * already seen. Host input is pumped (rl_video_poll) by PeekMessage and
 * GetMessage on the main thread.
 *
 * The virtual cursor: while the game hides the cursor (ShowCursor count
 * < 0, mouse look), host motion is applied relative to the virtual cursor
 * so SetCursorPos-recentring keeps working; otherwise the cursor follows
 * the host pointer over the shown window. It is clamped to the
 * ClipCursor rectangle, or to the screen plus the shown window. */
#include "user32_private.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

void rl_video_wake(void);

static DWORD cur_tid(void)
{
    if (rl_thread_has_teb())
        return rl_teb()->UniqueThread;
    return (DWORD)syscall(SYS_gettid);
}

static int is_video_thread(void)
{
    return (pid_t)syscall(SYS_gettid) == getpid();
}

/* ==================================================================== */
/* A/W conversion of text messages                                       */
/* ==================================================================== */

enum { CV_NONE, CV_STR_IN, CV_GETTEXT, CV_LISTTEXT, CV_GETLINE, CV_CREATE, CV_CHAR };

static int list_strings(HWND hwnd, int combo)
{
    struct win *w = win_get_quiet(hwnd);
    if (!w)
        return 1;
    DWORD hs = combo ? 0x200 : 0x40;
    return !(w->style & 0x30) || (w->style & hs);
}

static int classify(HWND hwnd, UINT msg)
{
    switch (msg) {
    case WM_NCCREATE: case WM_CREATE: return CV_CREATE;
    case WM_SETTEXT: case WM_SETTINGCHANGE: case EM_REPLACESEL: case 0x001B /* WM_DEVMODECHANGE */:
        return CV_STR_IN;
    case WM_GETTEXT: return CV_GETTEXT;
    case EM_GETLINE: return CV_GETLINE;
    case WM_CHAR: case WM_DEADCHAR: case WM_SYSCHAR: case WM_SYSDEADCHAR: case 0x0286 /* WM_IME_CHAR */:
        return CV_CHAR;
    case CB_ADDSTRING: case CB_INSERTSTRING: case CB_FINDSTRING: case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING: case 0x0145 /* CB_DIR */:
        return list_strings(hwnd, 1) ? CV_STR_IN : CV_NONE;
    case LB_ADDSTRING: case LB_INSERTSTRING: case LB_FINDSTRING: case LB_FINDSTRINGEXACT:
    case LB_SELECTSTRING: case 0x018D /* LB_DIR */: case 0x0196 /* LB_ADDFILE */:
        return list_strings(hwnd, 0) ? CV_STR_IN : CV_NONE;
    case CB_GETLBTEXT: return list_strings(hwnd, 1) ? CV_LISTTEXT : CV_NONE;
    case LB_GETTEXT: return list_strings(hwnd, 0) ? CV_LISTTEXT : CV_NONE;
    }
    return CV_NONE;
}

static LRESULT call_a_proc_from_w(WNDPROC proc, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT r;
    switch (classify(hwnd, msg)) {
    case CV_CREATE: {
        CREATESTRUCTW *w = (CREATESTRUCTW *)lp;
        if (!w)
            break;
        CREATESTRUCTA a;
        memcpy(&a, w, sizeof a);
        a.lpszName = win_w2a_dup(w->lpszName);
        a.lpszClass = win_w2a_dup(w->lpszClass);
        r = proc(hwnd, msg, wp, (LPARAM)&a);
        if (!IS_INTRESOURCE(a.lpszName))
            free((char *)a.lpszName);
        if (!IS_INTRESOURCE(a.lpszClass))
            free((char *)a.lpszClass);
        return r;
    }
    case CV_STR_IN: {
        if (!lp)
            break;
        char *a = win_w2a_dup((LPCWSTR)lp);
        r = proc(hwnd, msg, wp, (LPARAM)a);
        free(a);
        return r;
    }
    case CV_GETTEXT: {
        if (!lp || !wp)
            break;
        char *a = calloc(wp * 2 + 2, 1);
        r = proc(hwnd, msg, wp * 2, (LPARAM)a);
        size_t n = rl_a2w(a, -1, (WCHAR *)lp, wp);
        free(a);
        return (LRESULT)n;
    }
    case CV_LISTTEXT: {
        UINT lenmsg = msg == LB_GETTEXT ? LB_GETTEXTLEN : CB_GETLBTEXTLEN;
        LRESULT len = proc(hwnd, lenmsg, wp, 0);
        if (len < 0 || !lp)
            break;
        char *a = calloc((size_t)len + 2, 1);
        r = proc(hwnd, msg, wp, (LPARAM)a);
        if (r >= 0)
            r = (LRESULT)rl_a2w(a, (int)r, (WCHAR *)lp, (size_t)r + 1);
        free(a);
        return r;
    }
    case CV_GETLINE: {
        if (!lp)
            break;
        WORD n = *(WORD *)lp;
        char *a = calloc((size_t)n + 2, 1);
        *(WORD *)a = n;
        r = proc(hwnd, msg, wp, (LPARAM)a);
        for (LRESULT i = 0; i < r && i < n; i++)
            ((WCHAR *)lp)[i] = rl_cp1252_to_wc((unsigned char)a[i]);
        free(a);
        return r;
    }
    case CV_CHAR: {
        int c = rl_wc_to_cp1252((WCHAR)wp);
        return proc(hwnd, msg, (wp & ~0xffffu) | (WPARAM)(c < 0 ? '?' : c), lp);
    }
    }
    return proc(hwnd, msg, wp, lp);
}

static LRESULT call_w_proc_from_a(WNDPROC proc, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT r;
    switch (classify(hwnd, msg)) {
    case CV_CREATE: {
        CREATESTRUCTA *a = (CREATESTRUCTA *)lp;
        if (!a)
            break;
        CREATESTRUCTW w;
        memcpy(&w, a, sizeof w);
        w.lpszName = win_a2w_dup(a->lpszName);
        w.lpszClass = win_a2w_dup(a->lpszClass);
        r = proc(hwnd, msg, wp, (LPARAM)&w);
        if (!IS_INTRESOURCE(w.lpszName))
            free((WCHAR *)w.lpszName);
        if (!IS_INTRESOURCE(w.lpszClass))
            free((WCHAR *)w.lpszClass);
        return r;
    }
    case CV_STR_IN: {
        if (!lp)
            break;
        WCHAR *w = win_a2w_dup((LPCSTR)lp);
        r = proc(hwnd, msg, wp, (LPARAM)w);
        free(w);
        return r;
    }
    case CV_GETTEXT: {
        if (!lp || !wp)
            break;
        WCHAR *w = calloc(wp + 1, sizeof(WCHAR));
        r = proc(hwnd, msg, wp, (LPARAM)w);
        size_t n = rl_w2a(w, -1, (char *)lp, wp);
        free(w);
        return (LRESULT)n;
    }
    case CV_LISTTEXT: {
        UINT lenmsg = msg == LB_GETTEXT ? LB_GETTEXTLEN : CB_GETLBTEXTLEN;
        LRESULT len = proc(hwnd, lenmsg, wp, 0);
        if (len < 0 || !lp)
            break;
        WCHAR *w = calloc((size_t)len + 2, sizeof(WCHAR));
        r = proc(hwnd, msg, wp, (LPARAM)w);
        if (r >= 0)
            r = (LRESULT)rl_w2a(w, (int)r, (char *)lp, (size_t)r * 2 + 1);
        free(w);
        return r;
    }
    case CV_GETLINE: {
        if (!lp)
            break;
        WORD n = *(WORD *)lp;
        WCHAR *w = calloc((size_t)n + 2, sizeof(WCHAR));
        *(WORD *)w = n;
        r = proc(hwnd, msg, wp, (LPARAM)w);
        for (LRESULT i = 0; i < r && i < n; i++) {
            int c = rl_wc_to_cp1252(w[i]);
            ((char *)lp)[i] = c < 0 ? '?' : (char)c;
        }
        free(w);
        return r;
    }
    case CV_CHAR:
        return proc(hwnd, msg, (wp & ~0xffffu) | rl_cp1252_to_wc((unsigned char)wp), lp);
    }
    return proc(hwnd, msg, wp, lp);
}

LRESULT win_call_proc(HWND hwnd, WNDPROC proc, int proc_unicode, int caller_unicode, UINT msg, WPARAM wp,
                      LPARAM lp)
{
    if (!proc)
        return 0;
    if (class_is_builtin_proc(proc))
        proc_unicode = 1;
    struct win *w = win_get_quiet(hwnd);
    if (w)
        win_addref(w);
    LRESULT r;
    if (proc_unicode == caller_unicode)
        r = proc(hwnd, msg, wp, lp);
    else if (caller_unicode)
        r = call_a_proc_from_w(proc, hwnd, msg, wp, lp);
    else
        r = call_w_proc_from_a(proc, hwnd, msg, wp, lp);
    if (w)
        win_release(w);
    return r;
}

LRESULT win_send(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, int unicode)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return 0;
    if (w->tid && w->tid != cur_tid())
        FIXME("SendMessage %#x to a window of another thread is called directly", msg);
    return win_call_proc(hwnd, w->proc, w->unicode, unicode, msg, wp, lp);
}

static LRESULT WINAPI u_CallWindowProcW(WNDPROC proc, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return win_call_proc(hwnd, proc, winproc_is_unicode(proc, 1), 1, msg, wp, lp);
}
RL_EXPORT("user32.dll", "CallWindowProcW", u_CallWindowProcW);

static LRESULT WINAPI u_CallWindowProcA(WNDPROC proc, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return win_call_proc(hwnd, proc, winproc_is_unicode(proc, 0), 0, msg, wp, lp);
}
RL_EXPORT("user32.dll", "CallWindowProcA", u_CallWindowProcA);

/* ==================================================================== */
/* Queues                                                                */
/* ==================================================================== */

struct qmsg { struct qmsg *next; MSG msg; };
struct queue {
    struct queue *next;
    DWORD tid;
    struct qmsg *post, *post_tail, *hw, *hw_tail;
    int quit;
    WPARAM quit_code;
    DWORD msg_time;
    POINT msg_pt;
    pthread_cond_t cond;
};
static struct queue *queues;

struct timer {
    struct timer *next;
    DWORD tid;
    HWND hwnd;
    UINT_PTR id;
    UINT elapse;
    void *proc;
    DWORD due;
};
static struct timer *timers;
static UINT_PTR next_timer_id = 0x7ffe;

static POINT cursor;
static RECT clip;
static int clip_set, show_count;
static HCURSOR cur_cursor;
static HWND capture;
static BYTE key_state[256];      /* synchronous: 0x80 down, 0x01 toggled */
static BYTE async_state[256];

static struct queue *get_queue(DWORD tid)
{
    struct queue *q;
    for (q = queues; q; q = q->next)
        if (q->tid == tid)
            return q;
    q = calloc(1, sizeof *q);
    q->tid = tid;
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&q->cond, &ca);
    pthread_condattr_destroy(&ca);
    q->next = queues;
    queues = q;
    return q;
}

/* Waits for posted messages pair this mutex with the queue's condition,
 * so a post between the waiter's check and its wait is not lost. */
static pthread_mutex_t wait_mx = PTHREAD_MUTEX_INITIALIZER;

static void wake(struct queue *q)
{
    pthread_mutex_lock(&wait_mx);
    pthread_cond_broadcast(&q->cond);
    pthread_mutex_unlock(&wait_mx);
    if (q->tid == (DWORD)getpid() && !is_video_thread())
        rl_video_wake();
}

void msg_wake_thread(DWORD tid)
{
    win_lock();
    struct queue *q = get_queue(tid ? tid : cur_tid());
    win_unlock();
    wake(q);
}

static void append(struct qmsg **head, struct qmsg **tail, struct qmsg *m)
{
    m->next = NULL;
    if (*tail)
        (*tail)->next = m;
    else
        *head = m;
    *tail = m;
}

static void post_to(DWORD tid, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, int hardware)
{
    win_lock();
    struct queue *q = get_queue(tid);
    if (hardware && msg == WM_MOUSEMOVE && q->hw_tail && q->hw_tail->msg.message == WM_MOUSEMOVE &&
        q->hw_tail->msg.hwnd == hwnd && q->hw_tail->msg.wParam == wp) {
        q->hw_tail->msg.lParam = lp;
        q->hw_tail->msg.time = win_ticks();
        q->hw_tail->msg.pt = cursor;
        win_unlock();
        return;
    }
    struct qmsg *m = malloc(sizeof *m);
    m->msg = (MSG){ hwnd, msg, wp, lp, win_ticks(), cursor };
    if (hardware)
        append(&q->hw, &q->hw_tail, m);
    else
        append(&q->post, &q->post_tail, m);
    win_unlock();
    wake(q);
}

BOOL win_post(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (hwnd == HWND_BROADCAST) {
        struct win *d = win_desktop();
        for (struct win *c = d->children; c; c = c->next)
            post_to(c->tid, c->hwnd, msg, wp, lp, 0);
        return TRUE;
    }
    if (!hwnd) {
        post_to(cur_tid(), NULL, msg, wp, lp, 0);
        return TRUE;
    }
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    post_to(w->tid ? w->tid : cur_tid(), hwnd, msg, wp, lp, 0);
    return TRUE;
}

static BOOL WINAPI u_PostMessageW(HWND h, UINT m, WPARAM w, LPARAM l) { return win_post(h, m, w, l); }
RL_EXPORT("user32.dll", "PostMessageW", u_PostMessageW);

static BOOL WINAPI u_PostMessageA(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CHAR || m == WM_SYSCHAR || m == WM_DEADCHAR || m == WM_SYSDEADCHAR)
        w = (w & ~0xffffu) | rl_cp1252_to_wc((unsigned char)w);
    return win_post(h, m, w, l);
}
RL_EXPORT("user32.dll", "PostMessageA", u_PostMessageA);

static BOOL WINAPI u_PostThreadMessageW(DWORD tid, UINT m, WPARAM w, LPARAM l)
{
    if (!tid) {
        rl_set_last_error(1444 /* ERROR_INVALID_THREAD_ID */);
        return FALSE;
    }
    post_to(tid, NULL, m, w, l, 0);
    return TRUE;
}
RL_EXPORT("user32.dll", "PostThreadMessageW", u_PostThreadMessageW);
RL_EXPORT("user32.dll", "PostThreadMessageA", u_PostThreadMessageW);

static void WINAPI u_PostQuitMessage(int code)
{
    win_lock();
    struct queue *q = get_queue(cur_tid());
    q->quit = 1;
    q->quit_code = (WPARAM)code;
    win_unlock();
    wake(q);
}
RL_EXPORT("user32.dll", "PostQuitMessage", u_PostQuitMessage);

void msg_purge_window(HWND hwnd)
{
    win_lock();
    for (struct queue *q = queues; q; q = q->next) {
        for (int list = 0; list < 2; list++) {
            struct qmsg **head = list ? &q->hw : &q->post, **tail = list ? &q->hw_tail : &q->post_tail;
            struct qmsg *prev = NULL;
            for (struct qmsg *m = *head, *n; m; m = n) {
                n = m->next;
                if (m->msg.hwnd == hwnd) {
                    if (prev)
                        prev->next = n;
                    else
                        *head = n;
                    if (*tail == m)
                        *tail = prev;
                    free(m);
                } else {
                    prev = m;
                }
            }
        }
    }
    for (struct timer **pp = &timers; *pp;) {
        if ((*pp)->hwnd == hwnd) {
            struct timer *t = *pp;
            *pp = t->next;
            free(t);
        } else {
            pp = &(*pp)->next;
        }
    }
    win_unlock();
}

/* ==================================================================== */
/* Key state                                                             */
/* ==================================================================== */

/* PC set-1 scan codes of the virtual keys (0xE0xx: extended). */
static const WORD vk_scan[256] = {
    [VK_ESCAPE] = 0x01, ['1'] = 0x02, ['2'] = 0x03, ['3'] = 0x04, ['4'] = 0x05, ['5'] = 0x06, ['6'] = 0x07,
    ['7'] = 0x08, ['8'] = 0x09, ['9'] = 0x0A, ['0'] = 0x0B, [VK_OEM_MINUS] = 0x0C, [VK_OEM_PLUS] = 0x0D,
    [VK_BACK] = 0x0E, [VK_TAB] = 0x0F, ['Q'] = 0x10, ['W'] = 0x11, ['E'] = 0x12, ['R'] = 0x13, ['T'] = 0x14,
    ['Y'] = 0x15, ['U'] = 0x16, ['I'] = 0x17, ['O'] = 0x18, ['P'] = 0x19, [VK_OEM_4] = 0x1A, [VK_OEM_6] = 0x1B,
    [VK_RETURN] = 0x1C, [VK_CONTROL] = 0x1D, [VK_LCONTROL] = 0x1D, ['A'] = 0x1E, ['S'] = 0x1F, ['D'] = 0x20,
    ['F'] = 0x21, ['G'] = 0x22, ['H'] = 0x23, ['J'] = 0x24, ['K'] = 0x25, ['L'] = 0x26, [VK_OEM_1] = 0x27,
    [VK_OEM_7] = 0x28, [VK_OEM_3] = 0x29, [VK_SHIFT] = 0x2A, [VK_LSHIFT] = 0x2A, [VK_OEM_5] = 0x2B,
    ['Z'] = 0x2C, ['X'] = 0x2D, ['C'] = 0x2E, ['V'] = 0x2F, ['B'] = 0x30, ['N'] = 0x31, ['M'] = 0x32,
    [VK_OEM_COMMA] = 0x33, [VK_OEM_PERIOD] = 0x34, [VK_OEM_2] = 0x35, [VK_RSHIFT] = 0x36,
    [VK_MULTIPLY] = 0x37, [VK_MENU] = 0x38, [VK_LMENU] = 0x38, [VK_SPACE] = 0x39, [VK_CAPITAL] = 0x3A,
    [VK_F1] = 0x3B, [VK_F1 + 1] = 0x3C, [VK_F1 + 2] = 0x3D, [VK_F1 + 3] = 0x3E, [VK_F1 + 4] = 0x3F,
    [VK_F1 + 5] = 0x40, [VK_F1 + 6] = 0x41, [VK_F1 + 7] = 0x42, [VK_F1 + 8] = 0x43, [VK_F1 + 9] = 0x44,
    [VK_NUMLOCK] = 0x45, [VK_SCROLL] = 0x46, [VK_NUMPAD0 + 7] = 0x47, [VK_NUMPAD0 + 8] = 0x48,
    [VK_NUMPAD0 + 9] = 0x49, [VK_SUBTRACT] = 0x4A, [VK_NUMPAD0 + 4] = 0x4B, [VK_NUMPAD0 + 5] = 0x4C,
    [VK_NUMPAD0 + 6] = 0x4D, [VK_ADD] = 0x4E, [VK_NUMPAD0 + 1] = 0x4F, [VK_NUMPAD0 + 2] = 0x50,
    [VK_NUMPAD0 + 3] = 0x51, [VK_NUMPAD0] = 0x52, [VK_DECIMAL] = 0x53, [VK_OEM_102] = 0x56,
    [VK_F1 + 10] = 0x57, [VK_F1 + 11] = 0x58, [VK_PAUSE] = 0x45, [VK_CLEAR] = 0x4C,
    [VK_HOME] = 0xE047, [VK_UP] = 0xE048, [VK_PRIOR] = 0xE049, [VK_LEFT] = 0xE04B, [VK_RIGHT] = 0xE04D,
    [VK_END] = 0xE04F, [VK_DOWN] = 0xE050, [VK_NEXT] = 0xE051, [VK_INSERT] = 0xE052, [VK_DELETE] = 0xE053,
    [VK_RCONTROL] = 0xE01D, [VK_RMENU] = 0xE038, [VK_DIVIDE] = 0xE035, [VK_LWIN] = 0xE05B,
    [VK_RWIN] = 0xE05C, [VK_APPS] = 0xE05D, [VK_SNAPSHOT] = 0xE037,
};

static void set_key(BYTE *state, int vk, int down)
{
    if (down) {
        if (!(state[vk] & 0x80))
            state[vk] ^= 0x01;
        state[vk] |= 0x80;
    } else {
        state[vk] &= (BYTE)~0x80;
    }
}

/* The generic modifier VKs and their left/right forms. */
static void set_key_lr(BYTE *state, int vk, int scan, int down)
{
    int ext = (scan & 0xff00) == 0xe000 || (scan & 0x100);
    int lr = 0;
    switch (vk) {
    case VK_SHIFT: lr = (scan & 0xff) == 0x36 ? VK_RSHIFT : VK_LSHIFT; break;
    case VK_CONTROL: lr = ext ? VK_RCONTROL : VK_LCONTROL; break;
    case VK_MENU: lr = ext ? VK_RMENU : VK_LMENU; break;
    case VK_LSHIFT: case VK_RSHIFT: lr = vk; vk = VK_SHIFT; break;
    case VK_LCONTROL: case VK_RCONTROL: lr = vk; vk = VK_CONTROL; break;
    case VK_LMENU: case VK_RMENU: lr = vk; vk = VK_MENU; break;
    }
    if (lr) {
        set_key(state, lr, down);
        int other = lr ^ 1;
        set_key(state, vk, down || (state[other] & 0x80));
    } else {
        set_key(state, vk, down);
    }
}

/* Updates the synchronous state from a message being retrieved. */
static void sync_state(const MSG *m)
{
    switch (m->message) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        set_key_lr(key_state, (int)(m->wParam & 0xff), (int)((m->lParam >> 16) & 0x1ff), 1);
        break;
    case WM_KEYUP: case WM_SYSKEYUP:
        set_key_lr(key_state, (int)(m->wParam & 0xff), (int)((m->lParam >> 16) & 0x1ff), 0);
        break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: set_key(key_state, VK_LBUTTON, 1); break;
    case WM_LBUTTONUP: set_key(key_state, VK_LBUTTON, 0); break;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: set_key(key_state, VK_RBUTTON, 1); break;
    case WM_RBUTTONUP: set_key(key_state, VK_RBUTTON, 0); break;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: set_key(key_state, VK_MBUTTON, 1); break;
    case WM_MBUTTONUP: set_key(key_state, VK_MBUTTON, 0); break;
    }
}

SHORT msg_key_state(int vk)
{
    vk &= 0xff;
    return (SHORT)(((key_state[vk] & 0x80) ? 0x8000 : 0) | (key_state[vk] & 1));
}

static SHORT WINAPI u_GetKeyState(int vk) { return msg_key_state(vk); }
RL_EXPORT("user32.dll", "GetKeyState", u_GetKeyState);

static SHORT WINAPI u_GetAsyncKeyState(int vk)
{
    vk &= 0xff;
    int down = (async_state[vk] & 0x80) || (rl_video_ready() && rl_video_key_down(vk));
    return down ? (SHORT)0x8000 : 0;
}
RL_EXPORT("user32.dll", "GetAsyncKeyState", u_GetAsyncKeyState);

static BOOL WINAPI u_GetKeyboardState(BYTE *state)
{
    if (!state)
        return FALSE;
    memcpy(state, key_state, 256);
    return TRUE;
}
RL_EXPORT("user32.dll", "GetKeyboardState", u_GetKeyboardState);

static BOOL WINAPI u_SetKeyboardState(BYTE *state)
{
    if (!state)
        return FALSE;
    memcpy(key_state, state, 256);
    return TRUE;
}
RL_EXPORT("user32.dll", "SetKeyboardState", u_SetKeyboardState);

/* US keyboard layout. */
static WCHAR vk_char(int vk, int shift, int caps, int ctrl, int alt)
{
    static const char shifted_digits[] = ")!@#$%^&*(";
    static const struct { BYTE vk; char plain, shifted, control; } oem[] = {
        { VK_OEM_1, ';', ':', 0 }, { VK_OEM_PLUS, '=', '+', 0 }, { VK_OEM_COMMA, ',', '<', 0 },
        { VK_OEM_MINUS, '-', '_', 0x1f }, { VK_OEM_PERIOD, '.', '>', 0 }, { VK_OEM_2, '/', '?', 0 },
        { VK_OEM_3, '`', '~', 0 }, { VK_OEM_4, '[', '{', 0x1b }, { VK_OEM_5, '\\', '|', 0x1c },
        { VK_OEM_6, ']', '}', 0x1d }, { VK_OEM_7, '\'', '"', 0 }, { VK_OEM_102, '\\', '|', 0x1c },
    };
    if (ctrl && alt)
        return 0;
    if (vk >= 'A' && vk <= 'Z') {
        if (ctrl)
            return (WCHAR)(vk - 'A' + 1);
        return (WCHAR)((shift ^ caps) ? vk : vk + 32);
    }
    if (vk >= '0' && vk <= '9') {
        if (ctrl)
            return vk == '2' && shift ? 0 : vk == '6' && shift ? 0x1e : 0;
        return (WCHAR)(shift ? shifted_digits[vk - '0'] : vk);
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD0 + 9)
        return ctrl ? 0 : (WCHAR)('0' + vk - VK_NUMPAD0);
    switch (vk) {
    case VK_SPACE: return ' ';
    case VK_RETURN: return ctrl ? 10 : 13;
    case VK_BACK: return ctrl ? 127 : 8;
    case VK_TAB: return ctrl ? 0 : 9;
    case VK_ESCAPE: return 27;
    case VK_MULTIPLY: return '*';
    case VK_ADD: return '+';
    case VK_SUBTRACT: return '-';
    case VK_DECIMAL: return '.';
    case VK_DIVIDE: return '/';
    }
    for (size_t i = 0; i < sizeof oem / sizeof oem[0]; i++)
        if (oem[i].vk == vk) {
            if (ctrl)
                return (WCHAR)(vk == VK_OEM_MINUS ? (shift ? 0x1f : 0) : oem[i].control);
            return (WCHAR)(shift ? oem[i].shifted : oem[i].plain);
        }
    return 0;
}

static WCHAR state_char(int vk, const BYTE *state)
{
    return vk_char(vk, (state[VK_SHIFT] & 0x80) != 0, (state[VK_CAPITAL] & 1) != 0, (state[VK_CONTROL] & 0x80) != 0,
                   (state[VK_MENU] & 0x80) != 0);
}

static BOOL WINAPI u_TranslateMessage(const MSG *m)
{
    if (!m)
        return FALSE;
    switch (m->message) {
    case WM_KEYUP: case WM_SYSKEYUP:
        return TRUE;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        WCHAR ch = state_char((int)(m->wParam & 0xff), key_state);
        if (ch) {
            int sys = m->message == WM_SYSKEYDOWN && (key_state[VK_MENU] & 0x80);
            win_post(m->hwnd, sys ? WM_SYSCHAR : WM_CHAR, ch, m->lParam);
        }
        return TRUE;
    }
    }
    return FALSE;
}
RL_EXPORT("user32.dll", "TranslateMessage", u_TranslateMessage);

static int WINAPI u_ToUnicode(UINT vk, UINT scan, const BYTE *state, LPWSTR buf, int size, UINT flags)
{
    if (!buf || size < 1 || (scan & 0x8000))
        return 0;
    WCHAR ch = state_char((int)(vk & 0xff), state ? state : key_state);
    if (!ch)
        return 0;
    buf[0] = ch;
    if (size > 1)
        buf[1] = 0;
    return 1;
}
RL_EXPORT("user32.dll", "ToUnicode", u_ToUnicode);

static int WINAPI u_ToUnicodeEx(UINT vk, UINT scan, const BYTE *state, LPWSTR buf, int size, UINT flags, HANDLE hkl)
{
    return u_ToUnicode(vk, scan, state, buf, size, flags);
}
RL_EXPORT("user32.dll", "ToUnicodeEx", u_ToUnicodeEx);

static int WINAPI u_ToAscii(UINT vk, UINT scan, const BYTE *state, LPWORD buf, UINT flags)
{
    WCHAR w[2];
    if (!buf || !u_ToUnicode(vk, scan, state, w, 2, flags))
        return 0;
    int c = rl_wc_to_cp1252(w[0]);
    *buf = (WORD)(c < 0 ? '?' : c);
    return 1;
}
RL_EXPORT("user32.dll", "ToAscii", u_ToAscii);

static int WINAPI u_ToAsciiEx(UINT vk, UINT scan, const BYTE *state, LPWORD buf, UINT flags, HANDLE hkl)
{
    return u_ToAscii(vk, scan, state, buf, flags);
}
RL_EXPORT("user32.dll", "ToAsciiEx", u_ToAsciiEx);

#define MAPVK_VK_TO_VSC 0
#define MAPVK_VSC_TO_VK 1
#define MAPVK_VK_TO_CHAR 2
#define MAPVK_VSC_TO_VK_EX 3

static UINT WINAPI u_MapVirtualKeyW(UINT code, UINT type)
{
    switch (type) {
    case MAPVK_VK_TO_VSC:
        return code < 256 ? (vk_scan[code] & 0xff) : 0;
    case MAPVK_VSC_TO_VK: case MAPVK_VSC_TO_VK_EX: {
        int ext = (code & 0xff00) == 0xe000;
        for (int vk = 1; vk < 256; vk++) {
            if (!vk_scan[vk] || (vk_scan[vk] & 0xff) != (code & 0xff) || ((vk_scan[vk] & 0xff00) == 0xe000) != ext)
                continue;
            if (type == MAPVK_VSC_TO_VK) {
                if (vk == VK_LSHIFT || vk == VK_RSHIFT) return VK_SHIFT;
                if (vk == VK_LCONTROL || vk == VK_RCONTROL) return VK_CONTROL;
                if (vk == VK_LMENU || vk == VK_RMENU) return VK_MENU;
                if (vk == VK_PAUSE || vk == VK_CLEAR)
                    continue;
                return (UINT)vk;
            }
            if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_PAUSE || vk == VK_CLEAR)
                continue;
            return (UINT)vk;
        }
        return 0;
    }
    case MAPVK_VK_TO_CHAR: {
        if (code >= 'A' && code <= 'Z')
            return code;
        WCHAR ch = vk_char((int)(code & 0xff), 0, 0, 0, 0);
        return ch;
    }
    }
    return 0;
}
RL_EXPORT("user32.dll", "MapVirtualKeyW", u_MapVirtualKeyW);
RL_EXPORT("user32.dll", "MapVirtualKeyA", u_MapVirtualKeyW);

static UINT WINAPI u_MapVirtualKeyExW(UINT code, UINT type, HANDLE hkl) { return u_MapVirtualKeyW(code, type); }
RL_EXPORT("user32.dll", "MapVirtualKeyExW", u_MapVirtualKeyExW);
RL_EXPORT("user32.dll", "MapVirtualKeyExA", u_MapVirtualKeyExW);

static SHORT WINAPI u_VkKeyScanW(WCHAR ch)
{
    for (int vk = 1; vk < 256; vk++) {
        for (int shift = 0; shift < 2; shift++)
            if (vk_char(vk, shift, 0, 0, 0) == ch && !(vk >= VK_NUMPAD0 && vk <= VK_DIVIDE))
                return (SHORT)(vk | (shift << 8));
        if (vk_char(vk, 0, 0, 1, 0) == ch && ch < 32 && vk != VK_RETURN && vk != VK_BACK && vk != VK_ESCAPE &&
            vk != VK_TAB)
            return (SHORT)(vk | 0x200);
    }
    return -1;
}
RL_EXPORT("user32.dll", "VkKeyScanW", u_VkKeyScanW);

static SHORT WINAPI u_VkKeyScanA(CHAR ch) { return u_VkKeyScanW(rl_cp1252_to_wc((unsigned char)ch)); }
RL_EXPORT("user32.dll", "VkKeyScanA", u_VkKeyScanA);

static HANDLE WINAPI u_GetKeyboardLayout(DWORD tid) { return (HANDLE)(uintptr_t)0x04090409; }
RL_EXPORT("user32.dll", "GetKeyboardLayout", u_GetKeyboardLayout);
static HANDLE WINAPI u_ActivateKeyboardLayout(HANDLE hkl, UINT flags) { return (HANDLE)(uintptr_t)0x04090409; }
RL_EXPORT("user32.dll", "ActivateKeyboardLayout", u_ActivateKeyboardLayout);
static int WINAPI u_GetKeyboardType(int what) { return what == 0 ? 4 : what == 1 ? 0 : what == 2 ? 12 : 0; }
RL_EXPORT("user32.dll", "GetKeyboardType", u_GetKeyboardType);

/* ==================================================================== */
/* Cursor, capture, clipping                                             */
/* ==================================================================== */

static void cursor_box(RECT *r)
{
    if (clip_set) {
        *r = clip;
        return;
    }
    int sw, sh;
    win_screen_size(&sw, &sh);
    *r = (RECT){ 0, 0, sw, sh };
    struct win *v = win_video_window();
    if (v) {
        POINT o = { 0, 0 };
        win_client_to_screen(v, &o);
        int cx, cy;
        win_client_size(v, &cx, &cy);
        if (o.x < r->left) r->left = o.x;
        if (o.y < r->top) r->top = o.y;
        if (o.x + cx > r->right) r->right = o.x + cx;
        if (o.y + cy > r->bottom) r->bottom = o.y + cy;
    }
}

static void clamp_cursor(void)
{
    RECT r;
    cursor_box(&r);
    if (cursor.x >= r.right) cursor.x = r.right - 1;
    if (cursor.y >= r.bottom) cursor.y = r.bottom - 1;
    if (cursor.x < r.left) cursor.x = r.left;
    if (cursor.y < r.top) cursor.y = r.top;
}

/* Tells the video layer where the Windows cursor is and whether the game
 * shows it, for the software cursor (see video.c). Until the first
 * SetCursor the shape is the default arrow, as on Windows. */
static int cursor_ever_set;

static void soft_cursor_update(void)
{
    int shown = 0, x = 0, y = 0;
    struct win *v = win_video_window();
    if (v && show_count >= 0 && (cur_cursor || !cursor_ever_set)) {
        POINT c = cursor;
        win_screen_to_client(v, &c);
        int cx, cy;
        win_client_size(v, &cx, &cy);
        if (c.x >= 0 && c.y >= 0 && c.x < cx && c.y < cy) {
            shown = 1;
            x = c.x;
            y = c.y;
        }
    }
    rl_video_set_soft_cursor(shown, x, y);
}

void msg_get_cursor_pos(POINT *pt) { *pt = cursor; }
int msg_cursor_count(void) { return show_count; }

static BOOL WINAPI u_GetCursorPos(LPPOINT pt)
{
    if (!pt) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *pt = cursor;
    return TRUE;
}
RL_EXPORT("user32.dll", "GetCursorPos", u_GetCursorPos);

static BOOL WINAPI u_SetCursorPos(int x, int y)
{
    TRACE("SetCursorPos(%d, %d)", x, y);
    cursor.x = x;
    cursor.y = y;
    clamp_cursor();
    soft_cursor_update();
    return TRUE;
}
RL_EXPORT("user32.dll", "SetCursorPos", u_SetCursorPos);

static BOOL WINAPI u_GetPhysicalCursorPos(LPPOINT pt) { return u_GetCursorPos(pt); }
RL_EXPORT("user32.dll", "GetPhysicalCursorPos", u_GetPhysicalCursorPos);

static BOOL WINAPI u_ClipCursor(const RECT *r)
{
    if (r)
        TRACE("ClipCursor(%d,%d-%d,%d)", (int)r->left, (int)r->top, (int)r->right, (int)r->bottom);
    else
        TRACE("ClipCursor(NULL)");
    if (!r) {
        clip_set = 0;
    } else {
        clip = *r;
        if (clip.right <= clip.left) clip.right = clip.left + 1;
        if (clip.bottom <= clip.top) clip.bottom = clip.top + 1;
        clip_set = 1;
        clamp_cursor();
        soft_cursor_update();
    }
    return TRUE;
}
RL_EXPORT("user32.dll", "ClipCursor", u_ClipCursor);

static BOOL WINAPI u_GetClipCursor(LPRECT r)
{
    if (!r)
        return FALSE;
    if (clip_set) {
        *r = clip;
    } else {
        int sw, sh;
        win_screen_size(&sw, &sh);
        *r = (RECT){ 0, 0, sw, sh };
    }
    return TRUE;
}
RL_EXPORT("user32.dll", "GetClipCursor", u_GetClipCursor);

static int WINAPI u_ShowCursor(BOOL show)
{
    show_count += show ? 1 : -1;
    TRACE("ShowCursor(%d) -> %d", show, show_count);
    rl_video_set_relative_mouse(show_count < 0);
    soft_cursor_update();
    return show_count;
}
RL_EXPORT("user32.dll", "ShowCursor", u_ShowCursor);

HCURSOR msg_set_cursor(HCURSOR c)
{
    HCURSOR old = cur_cursor;
    cur_cursor = c;
    if (!cursor_ever_set || !old != !c) {
        cursor_ever_set = 1;
        soft_cursor_update();
    }
    return old;
}

static HCURSOR WINAPI u_SetCursor(HCURSOR c) { return msg_set_cursor(c); }
RL_EXPORT("user32.dll", "SetCursor", u_SetCursor);
static HCURSOR WINAPI u_GetCursor(void) { return cur_cursor; }
RL_EXPORT("user32.dll", "GetCursor", u_GetCursor);

HWND msg_get_capture(void) { return win_get_quiet(capture) ? capture : NULL; }

HWND msg_set_capture(HWND hwnd)
{
    HWND old = msg_get_capture();
    TRACE("SetCapture(%p), was %p", hwnd, old);
    if (hwnd && !win_get(hwnd))
        return NULL;
    capture = hwnd;
    if (old && old != hwnd)
        win_send(old, WM_CAPTURECHANGED, 0, (LPARAM)hwnd, 1);
    return old;
}

static HWND WINAPI u_SetCapture(HWND hwnd) { return msg_set_capture(hwnd); }
RL_EXPORT("user32.dll", "SetCapture", u_SetCapture);

static BOOL WINAPI u_ReleaseCapture(void)
{
    msg_set_capture(NULL);
    return TRUE;
}
RL_EXPORT("user32.dll", "ReleaseCapture", u_ReleaseCapture);

static HWND WINAPI u_GetCapture(void) { return msg_get_capture(); }
RL_EXPORT("user32.dll", "GetCapture", u_GetCapture);

void msg_window_gone(HWND hwnd)
{
    if (capture == hwnd) {
        capture = NULL;
        if (win_get_quiet(hwnd))
            win_send(hwnd, WM_CAPTURECHANGED, 0, 0, 1);
    }
}

static BOOL WINAPI u_TrackMouseEvent(TRACKMOUSEEVENT *t)
{
    if (!t || t->cbSize != sizeof *t) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (t->dwFlags & 0x40000000 /* TME_QUERY */) {
        t->dwFlags = 0;
        t->hwndTrack = NULL;
        return TRUE;
    }
    FIXME("TrackMouseEvent(%#x): no WM_MOUSELEAVE/WM_MOUSEHOVER", t->dwFlags);
    return TRUE;
}
RL_EXPORT("user32.dll", "TrackMouseEvent", u_TrackMouseEvent);
RL_EXPORT("comctl32.dll", "_TrackMouseEvent", u_TrackMouseEvent);

static UINT double_click_time = 500;
static UINT WINAPI u_GetDoubleClickTime(void) { return double_click_time; }
RL_EXPORT("user32.dll", "GetDoubleClickTime", u_GetDoubleClickTime);
static BOOL WINAPI u_SetDoubleClickTime(UINT t) { double_click_time = t ? t : 500; return TRUE; }
RL_EXPORT("user32.dll", "SetDoubleClickTime", u_SetDoubleClickTime);

/* ==================================================================== */
/* Host input                                                            */
/* ==================================================================== */

static struct win *kbd_target(void)
{
    struct win *f = win_get_quiet(win_get_focus()), *v = win_video_window();
    if (v && f && (f == v || win_is_child_of(v, f)))
        return f;
    if (v)
        return v;
    if (f)
        return f;
    return win_get_quiet(win_get_active());
}

static WPARAM mouse_keys(void)
{
    WPARAM k = 0;
    if (async_state[VK_LBUTTON] & 0x80) k |= MK_LBUTTON;
    if (async_state[VK_RBUTTON] & 0x80) k |= MK_RBUTTON;
    if (async_state[VK_MBUTTON] & 0x80) k |= MK_MBUTTON;
    if (async_state[VK_SHIFT] & 0x80) k |= MK_SHIFT;
    if (async_state[VK_CONTROL] & 0x80) k |= MK_CONTROL;
    return k;
}

static void post_key(struct win *t, int vk, int scan, int down, int repeat)
{
    int alt_before = (async_state[VK_MENU] & 0x80) != 0;
    int was_down = (async_state[vk] & 0x80) != 0;
    set_key_lr(async_state, vk, scan, down);
    int alt_now = (async_state[VK_MENU] & 0x80) != 0;
    int ctrl = (async_state[VK_CONTROL] & 0x80) != 0;
    if (!t)
        return;
    int sys = (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_F10 || ((alt_before || alt_now) && !ctrl));
    UINT msg = down ? (sys ? WM_SYSKEYDOWN : WM_KEYDOWN) : (sys ? WM_SYSKEYUP : WM_KEYUP);
    int ext = (scan & 0xff00) == 0xe000;
    LPARAM lp = 1 | ((LPARAM)(scan & 0xff) << 16) | ((LPARAM)ext << 24) | ((LPARAM)(alt_now && !ctrl) << 29) |
                ((LPARAM)(down ? (repeat || was_down) : 1) << 30) | ((LPARAM)!down << 31);
    TRACE("key %#x vk %#x lp %08x to %p", msg, vk, (unsigned)lp, t->hwnd);
    post_to(t->tid, t->hwnd, msg, (WPARAM)vk, lp, 1);
}

static void mouse_button(int button, int down);

/* The host window lost focus: whatever is held is released, so the game
 * does not keep running or firing. */
static void release_all_keys(void)
{
    struct win *t = kbd_target();
    for (int vk = 1; vk < 256; vk++) {
        if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_LSHIFT || vk == VK_RSHIFT ||
            vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU)
            continue;
        if (async_state[vk] & 0x80)
            post_key(t, vk, vk_scan[vk], 0, 0);
    }
    static const int buttons[3] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON };
    for (int b = 0; b < 3; b++)
        if (async_state[buttons[b]] & 0x80)
            mouse_button(b, 0);
}

static void post_mouse(UINT msg, WPARAM extra)
{
    struct win *t = win_mouse_target(cursor);
    if (!t)
        return;
    POINT c = cursor;
    win_screen_to_client(t, &c);
    WPARAM wp = mouse_keys() | extra;
    TRACE("mouse %#x to %p at %d,%d (screen %d,%d)", msg, t->hwnd, (int)c.x, (int)c.y, (int)cursor.x, (int)cursor.y);
    post_to(t->tid, t->hwnd, msg, wp, MAKELPARAM(c.x, c.y), 1);
}

static void mouse_button(int button, int down)
{
    static const int vks[3] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON };
    static const UINT downs[3] = { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN };
    static DWORD last_time[3];
    static POINT last_pt[3];
    if (button < 0 || button > 2)
        return;
    set_key(async_state, vks[button], down);
    UINT msg = downs[button] + (down ? 0 : 1);
    if (down) {
        DWORD now = win_ticks();
        struct win *t = win_mouse_target(cursor);
        if (t && (t->cls->style & CS_DBLCLKS) && now - last_time[button] <= double_click_time &&
            abs(cursor.x - last_pt[button].x) <= 4 && abs(cursor.y - last_pt[button].y) <= 4) {
            msg = downs[button] + 2;
            last_time[button] = 0;
        } else {
            last_time[button] = now;
            last_pt[button] = cursor;
        }
    }
    post_mouse(msg, 0);
}

static void handle_input(const struct rl_input_event *ev)
{
    switch (ev->type) {
    case RL_IN_KEY:
        if (ev->vk > 0 && ev->vk < 256)
            post_key(kbd_target(), ev->vk, ev->scancode ? ev->scancode : vk_scan[ev->vk], ev->down, ev->repeat);
        break;
    case RL_IN_CHAR: {
        struct win *t = kbd_target();
        if (t)
            post_to(t->tid, t->hwnd, WM_CHAR, ev->ch, 1, 1);
        break;
    }
    case RL_IN_MOUSE_MOVE: {
        struct win *v = win_video_window();
        if (show_count < 0 || !v) {
            cursor.x += ev->dx;
            cursor.y += ev->dy;
        } else {
            POINT o = { 0, 0 };
            win_client_to_screen(v, &o);
            cursor.x = o.x + ev->x;
            cursor.y = o.y + ev->y;
        }
        clamp_cursor();
        soft_cursor_update();
        post_mouse(WM_MOUSEMOVE, 0);
        break;
    }
    case RL_IN_MOUSE_BUTTON:
        mouse_button(ev->button, ev->down);
        break;
    case RL_IN_MOUSE_WHEEL: {
        struct win *t = kbd_target();
        if (t && ev->wheel)
            post_to(t->tid, t->hwnd, WM_MOUSEWHEEL, MAKEWPARAM(mouse_keys(), (WORD)(SHORT)(ev->wheel * WHEEL_DELTA)),
                    MAKELPARAM(cursor.x, cursor.y), 1);
        break;
    }
    case RL_IN_QUIT: {
        struct win *t = win_video_window();
        if (!t)
            t = win_get_quiet(win_get_active());
        if (!t) {
            for (struct win *c = win_desktop()->children; c; c = c->next)
                if (!t || win_is_visible(c))
                    t = c;
        }
        INFO("host quit: closing window %p", t ? t->hwnd : NULL);
        if (t) {
            post_to(t->tid, t->hwnd, WM_CLOSE, 0, 0, 0);
        } else {
            win_lock();
            struct queue *q = get_queue((DWORD)getpid());
            q->quit = 1;
            win_unlock();
        }
        break;
    }
    case RL_IN_FOCUS:
        if (!ev->down)
            release_all_keys();
        win_host_focus(ev->down);
        break;
    }
}

static void pump_host(void)
{
    if (!rl_video_ready() || !is_video_thread())
        return;
    struct rl_input_event ev;
    while (rl_video_poll(&ev))
        handle_input(&ev);
}

/* ==================================================================== */
/* Retrieval                                                             */
/* ==================================================================== */

static int range_ok(UINT msg, UINT first, UINT last)
{
    if (!first && !last)
        return 1;
    return msg >= first && msg <= last;
}

static int hwnd_ok(HWND msg_hwnd, HWND filter)
{
    if (!filter)
        return 1;
    if (filter == (HWND)(intptr_t)-1 || filter == (HWND)1)
        return !msg_hwnd;
    if (msg_hwnd == filter)
        return 1;
    struct win *f = win_get_quiet(filter), *m = win_get_quiet(msg_hwnd);
    return f && m && win_is_child_of(f, m);
}

static struct qmsg *take(struct qmsg **head, struct qmsg **tail, HWND filter, UINT first, UINT last, int remove)
{
    struct qmsg *prev = NULL;
    for (struct qmsg *m = *head; m; prev = m, m = m->next) {
        if (!range_ok(m->msg.message, first, last) || !hwnd_ok(m->msg.hwnd, filter))
            continue;
        if (remove) {
            if (prev)
                prev->next = m->next;
            else
                *head = m->next;
            if (*tail == m)
                *tail = prev;
        }
        return m;
    }
    return NULL;
}

/* Returns 1 with *out filled if a message is available. */
static int peek_once(MSG *out, HWND filter, UINT first, UINT last, UINT flags)
{
    int remove = flags & PM_REMOVE;
    DWORD tid = cur_tid();
    win_lock();
    struct queue *q = get_queue(tid);
    struct qmsg *m = take(&q->post, &q->post_tail, filter, first, last, remove);
    int hardware = 0;
    if (!m && q->quit && (!filter || filter == (HWND)(intptr_t)-1) && range_ok(WM_QUIT, first, last)) {
        *out = (MSG){ NULL, WM_QUIT, q->quit_code, 0, win_ticks(), cursor };
        if (remove)
            q->quit = 0;
        win_unlock();
        return 1;
    }
    if (!m) {
        m = take(&q->hw, &q->hw_tail, filter, first, last, remove);
        hardware = 1;
    }
    if (m) {
        *out = m->msg;
        if (remove) {
            free(m);
            q->msg_time = out->time;
            q->msg_pt = out->pt;
        }
        win_unlock();
        if (remove && hardware) {
            sync_state(out);
            /* The system sends WM_SETCURSOR for mouse input it delivers. */
            if (out->message >= WM_MOUSEFIRST && out->message <= WM_MBUTTONDBLCLK && !msg_get_capture() && out->hwnd)
                win_send(out->hwnd, WM_SETCURSOR, (WPARAM)out->hwnd, MAKELPARAM(HTCLIENT, out->message), 1);
        }
        return 1;
    }
    win_unlock();

    if (range_ok(WM_PAINT, first, last) && filter != (HWND)(intptr_t)-1 && filter != (HWND)1) {
        HWND h = paint_take_request(tid, filter);
        if (h) {
            if (!remove) {
                /* PM_NOREMOVE: report it but keep the request. */
                struct win *w = win_get_quiet(h);
                if (w)
                    w->need_paint = 1;
            }
            *out = (MSG){ h, WM_PAINT, 0, 0, win_ticks(), cursor };
            return 1;
        }
    }

    if (range_ok(WM_TIMER, first, last)) {
        DWORD now = win_ticks();
        win_lock();
        for (struct timer *t = timers; t; t = t->next) {
            if (t->tid != tid || (int)(now - t->due) < 0 || !hwnd_ok(t->hwnd, filter))
                continue;
            *out = (MSG){ t->hwnd, WM_TIMER, t->id, (LPARAM)(uintptr_t)t->proc, now, cursor };
            if (remove)
                t->due = now + t->elapse;
            win_unlock();
            return 1;
        }
        win_unlock();
    }
    return 0;
}

/* Milliseconds until the next timer of this thread, or -1. */
static int next_timeout(void)
{
    DWORD tid = cur_tid(), now = win_ticks();
    int best = -1;
    win_lock();
    for (struct timer *t = timers; t; t = t->next) {
        if (t->tid != tid)
            continue;
        int d = (int)(t->due - now);
        if (d < 0)
            d = 0;
        if (best < 0 || d < best)
            best = d;
    }
    win_unlock();
    return best;
}

static void wait_for_input(int timeout)
{
    if (rl_video_ready() && is_video_thread()) {
        struct rl_input_event ev;
        if (rl_video_wait(&ev, timeout < 0 ? 1000 : timeout))
            handle_input(&ev);
        return;
    }
    pthread_mutex_lock(&wait_mx);
    win_lock();
    struct queue *q = get_queue(cur_tid());
    int empty = !q->post && !q->hw && !q->quit;
    win_unlock();
    if (empty) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        /* Wake up now and then anyway: windows may need painting. */
        int ms = timeout < 0 || timeout > 100 ? 100 : timeout;
        ts.tv_nsec += (long)ms * 1000000L;
        ts.tv_sec += ts.tv_nsec / 1000000000L;
        ts.tv_nsec %= 1000000000L;
        pthread_cond_timedwait(&q->cond, &wait_mx, &ts);
    }
    pthread_mutex_unlock(&wait_mx);
}

static BOOL peek_message(MSG *m, HWND hwnd, UINT first, UINT last, UINT flags)
{
    if (!m) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (hwnd && hwnd != (HWND)(intptr_t)-1 && hwnd != (HWND)1 && !win_get(hwnd))
        return FALSE;
    pump_host();
    return peek_once(m, hwnd, first, last, flags);
}

static BOOL WINAPI u_PeekMessageW(MSG *m, HWND hwnd, UINT first, UINT last, UINT flags)
{
    return peek_message(m, hwnd, first, last, flags);
}
RL_EXPORT("user32.dll", "PeekMessageW", u_PeekMessageW);

static BOOL WINAPI u_PeekMessageA(MSG *m, HWND hwnd, UINT first, UINT last, UINT flags)
{
    BOOL r = peek_message(m, hwnd, first, last, flags);
    if (r && (m->message == WM_CHAR || m->message == WM_SYSCHAR || m->message == WM_DEADCHAR)) {
        int c = rl_wc_to_cp1252((WCHAR)m->wParam);
        m->wParam = (WPARAM)(c < 0 ? '?' : c);
    }
    return r;
}
RL_EXPORT("user32.dll", "PeekMessageA", u_PeekMessageA);

static BOOL get_message(MSG *m, HWND hwnd, UINT first, UINT last)
{
    if (!m) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return -1;
    }
    if (hwnd && hwnd != (HWND)(intptr_t)-1 && hwnd != (HWND)1 && !win_get(hwnd))
        return -1;
    for (;;) {
        pump_host();
        if (peek_once(m, hwnd, first, last, PM_REMOVE))
            return m->message != WM_QUIT;
        wait_for_input(next_timeout());
    }
}

static BOOL WINAPI u_GetMessageW(MSG *m, HWND hwnd, UINT first, UINT last)
{
    return get_message(m, hwnd, first, last);
}
RL_EXPORT("user32.dll", "GetMessageW", u_GetMessageW);

static BOOL WINAPI u_GetMessageA(MSG *m, HWND hwnd, UINT first, UINT last)
{
    BOOL r = get_message(m, hwnd, first, last);
    if (r > 0 && (m->message == WM_CHAR || m->message == WM_SYSCHAR || m->message == WM_DEADCHAR)) {
        int c = rl_wc_to_cp1252((WCHAR)m->wParam);
        m->wParam = (WPARAM)(c < 0 ? '?' : c);
    }
    return r;
}
RL_EXPORT("user32.dll", "GetMessageA", u_GetMessageA);

static BOOL WINAPI u_WaitMessage(void)
{
    MSG m;
    for (;;) {
        pump_host();
        if (peek_once(&m, NULL, 0, 0, PM_NOREMOVE))
            return TRUE;
        wait_for_input(next_timeout());
    }
}
RL_EXPORT("user32.dll", "WaitMessage", u_WaitMessage);

#define QS_KEY 0x1
#define QS_MOUSEMOVE 0x2
#define QS_MOUSEBUTTON 0x4
#define QS_POSTMESSAGE 0x8
#define QS_TIMER 0x10
#define QS_PAINT 0x20

static DWORD WINAPI u_GetQueueStatus(UINT flags)
{
    pump_host();
    DWORD st = 0;
    win_lock();
    struct queue *q = get_queue(cur_tid());
    if (q->post || q->quit)
        st |= QS_POSTMESSAGE;
    for (struct qmsg *m = q->hw; m; m = m->next)
        st |= m->msg.message == WM_MOUSEMOVE ? QS_MOUSEMOVE
              : m->msg.message >= WM_MOUSEFIRST && m->msg.message <= WM_MOUSELAST ? QS_MOUSEBUTTON : QS_KEY;
    win_unlock();
    st &= flags;
    return (st << 16) | st;
}
RL_EXPORT("user32.dll", "GetQueueStatus", u_GetQueueStatus);

static BOOL WINAPI u_GetInputState(void)
{
    return (u_GetQueueStatus(QS_KEY | QS_MOUSEBUTTON) & 0xffff) != 0;
}
RL_EXPORT("user32.dll", "GetInputState", u_GetInputState);

static LONG WINAPI u_GetMessageTime(void)
{
    win_lock();
    LONG t = (LONG)get_queue(cur_tid())->msg_time;
    win_unlock();
    return t;
}
RL_EXPORT("user32.dll", "GetMessageTime", u_GetMessageTime);

static DWORD WINAPI u_GetMessagePos(void)
{
    win_lock();
    POINT p = get_queue(cur_tid())->msg_pt;
    win_unlock();
    return (DWORD)MAKELONG(p.x, p.y);
}
RL_EXPORT("user32.dll", "GetMessagePos", u_GetMessagePos);

static LPARAM WINAPI u_GetMessageExtraInfo(void) { return 0; }
RL_EXPORT("user32.dll", "GetMessageExtraInfo", u_GetMessageExtraInfo);
static BOOL WINAPI u_InSendMessage(void) { return FALSE; }
RL_EXPORT("user32.dll", "InSendMessage", u_InSendMessage);
static BOOL WINAPI u_ReplyMessage(LRESULT r) { return FALSE; }
RL_EXPORT("user32.dll", "ReplyMessage", u_ReplyMessage);

/* ==================================================================== */
/* Dispatch and send                                                     */
/* ==================================================================== */

typedef void (CALLBACK *TIMERPROC)(HWND, UINT, UINT_PTR, DWORD);

static LRESULT dispatch(const MSG *m, int unicode)
{
    if (!m) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if ((m->message == WM_TIMER || m->message == 0x0118 /* WM_SYSTIMER */) && m->lParam) {
        ((TIMERPROC)m->lParam)(m->hwnd, m->message, m->wParam, win_ticks());
        return 0;
    }
    if (!m->hwnd)
        return 0;
    struct win *w = win_get(m->hwnd);
    if (!w)
        return 0;
    return win_call_proc(m->hwnd, w->proc, w->unicode, unicode, m->message, m->wParam, m->lParam);
}

static LRESULT WINAPI u_DispatchMessageW(const MSG *m) { return dispatch(m, 1); }
RL_EXPORT("user32.dll", "DispatchMessageW", u_DispatchMessageW);

/* An ANSI loop's WM_CHAR holds a cp1252 byte (PeekMessageA converted it);
 * win_call_proc converts it back for Unicode window procs. */
static LRESULT WINAPI u_DispatchMessageA(const MSG *m) { return dispatch(m, 0); }
RL_EXPORT("user32.dll", "DispatchMessageA", u_DispatchMessageA);

void win_send_toplevels(UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *d = win_desktop();
    int n = 0;
    HWND list[256];
    win_lock();
    for (struct win *c = d->children; c && n < 256; c = c->next)
        list[n++] = c->hwnd;
    win_unlock();
    for (int i = 0; i < n; i++)
        if (win_get_quiet(list[i]))
            win_send(list[i], msg, wp, lp, 1);
}

static LRESULT WINAPI u_SendMessageW(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (h == HWND_BROADCAST) {
        win_send_toplevels(m, w, l);
        return 0;
    }
    return win_send(h, m, w, l, 1);
}
RL_EXPORT("user32.dll", "SendMessageW", u_SendMessageW);

static LRESULT WINAPI u_SendMessageA(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (h == HWND_BROADCAST) {
        win_send_toplevels(m, w, l);
        return 0;
    }
    return win_send(h, m, w, l, 0);
}
RL_EXPORT("user32.dll", "SendMessageA", u_SendMessageA);

static LRESULT send_timeout(HWND h, UINT m, WPARAM w, LPARAM l, UINT flags, UINT timeout, DWORD_PTR *res, int unicode)
{
    if (h == HWND_BROADCAST) {
        win_send_toplevels(m, w, l);
        if (res)
            *res = 0;
        return TRUE;
    }
    if (!win_get(h))
        return 0;
    LRESULT r = win_send(h, m, w, l, unicode);
    if (res)
        *res = (DWORD_PTR)r;
    return TRUE;
}

static LRESULT WINAPI u_SendMessageTimeoutW(HWND h, UINT m, WPARAM w, LPARAM l, UINT f, UINT t, DWORD_PTR *res)
{
    return send_timeout(h, m, w, l, f, t, res, 1);
}
RL_EXPORT("user32.dll", "SendMessageTimeoutW", u_SendMessageTimeoutW);

static LRESULT WINAPI u_SendMessageTimeoutA(HWND h, UINT m, WPARAM w, LPARAM l, UINT f, UINT t, DWORD_PTR *res)
{
    return send_timeout(h, m, w, l, f, t, res, 0);
}
RL_EXPORT("user32.dll", "SendMessageTimeoutA", u_SendMessageTimeoutA);

static BOOL WINAPI u_SendNotifyMessageW(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (h == HWND_BROADCAST)
        win_send_toplevels(m, w, l);
    else if (win_get(h))
        win_send(h, m, w, l, 1);
    else
        return FALSE;
    return TRUE;
}
RL_EXPORT("user32.dll", "SendNotifyMessageW", u_SendNotifyMessageW);
RL_EXPORT("user32.dll", "SendNotifyMessageA", u_SendNotifyMessageW);

/* ==================================================================== */
/* Timers                                                                */
/* ==================================================================== */

static int thread_timer_id_used(const struct timer *self, UINT_PTR id)
{
    for (const struct timer *o = timers; o; o = o->next)
        if (o != self && !o->hwnd && o->id == id)
            return 1;
    return 0;
}

static UINT_PTR WINAPI u_SetTimer(HWND hwnd, UINT_PTR id, UINT elapse, void *proc)
{
    if (hwnd && !win_get(hwnd))
        return 0;
    if (elapse < 10)
        elapse = 10;
    if (elapse > 0x7fffffff)
        elapse = 0x7fffffff;
    win_lock();
    struct timer *t = NULL;
    if (hwnd || id) {
        for (t = timers; t; t = t->next)
            if (t->hwnd == hwnd && t->id == id && (hwnd || t->tid == cur_tid()))
                break;
    }
    if (!t) {
        t = calloc(1, sizeof *t);
        t->next = timers;
        timers = t;
        if (!hwnd) {
            /* Thread timers get a fresh id. */
            while (thread_timer_id_used(t, id = next_timer_id = next_timer_id >= 0xfffe ? 0x7fff : next_timer_id + 1))
                ;
        }
    }
    t->tid = hwnd ? win_get_quiet(hwnd)->tid : cur_tid();
    if (!t->tid)
        t->tid = cur_tid();
    t->hwnd = hwnd;
    t->id = id;
    t->elapse = elapse;
    t->proc = proc;
    t->due = win_ticks() + elapse;
    win_unlock();
    msg_wake_thread(t->tid);
    return hwnd ? (id ? id : 1) : id;
}
RL_EXPORT("user32.dll", "SetTimer", u_SetTimer);

static BOOL WINAPI u_KillTimer(HWND hwnd, UINT_PTR id)
{
    win_lock();
    for (struct timer **pp = &timers; *pp; pp = &(*pp)->next) {
        struct timer *t = *pp;
        if (t->hwnd == hwnd && t->id == id && (hwnd || t->tid == cur_tid())) {
            *pp = t->next;
            free(t);
            win_unlock();
            /* Drop a WM_TIMER already queued: none are, timers are generated
             * at retrieval. */
            return TRUE;
        }
    }
    win_unlock();
    rl_set_last_error(1447 /* ERROR_NO_TIMER */);
    return FALSE;
}
RL_EXPORT("user32.dll", "KillTimer", u_KillTimer);
