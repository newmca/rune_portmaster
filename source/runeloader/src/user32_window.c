/* user32 windows: creation and destruction, the window tree, window longs,
 * properties, show/move/size, coordinates, enumeration, focus and
 * activation, and DefWindowProc.
 *
 * What the game does (disassembly of the Steam build's Window.dll,
 * WinDrv.dll and Engine.dll, with the UT v432 public Window.h as a guide):
 *
 * - Window.dll (WWindow framework). Every WWindow class is registered with
 *   WWindow::StaticWndProc as its proc (RegisterClassExW when GUnicodeOS,
 *   else RegisterClassExA; failures are verify()-fatal). StaticWndProc
 *   finds the C++ object in the static WWindow::_Windows array by HWND; a
 *   window not in it yet gets WM_GETMINMAXINFO passed to DefWindowProc and
 *   is bound on WM_NCCREATE (object = CREATESTRUCT.lpCreateParams, or
 *   MDICREATESTRUCT.lParam when GetWindowLong(GWL_EXSTYLE) has
 *   WS_EX_MDICHILD) or WM_INITDIALOG (object = lParam). It asserts the
 *   object's hWnd is still NULL there, so WM_NCCREATE must come exactly
 *   once and before anything but WM_GETMINMAXINFO. Unhandled messages go
 *   to CallDefaultProc: DefWindowProc, DefMDIChildProc, or for subclassed
 *   controls CallWindowProc(SuperProc), where SuperProc came from
 *   GetClassInfoEx(NULL, "EDIT"/"BUTTON"/...) or, for dialog controls,
 *   from GetWindowLong(GWL_WNDPROC) before SetWindowLong(GWL_WNDPROC,
 *   StaticWndProc). Class names are "<exe name><C++ class>", e.g.
 *   "RuneWWindowsViewportWindow".
 * - Engine.dll's startup checks for another instance with
 *   FindWindowEx(NULL, NULL, "<pkg>WLog", NULL) + GetProp("IsBrowser") +
 *   SendMessageTimeoutW, creates the (hidden) WLog log window, shows a
 *   modal WConfigWizard via DialogBoxParamW only for -safe, -changevideo
 *   or after a crash (Running.ini left behind: "recovery mode"); DoModal
 *   == 0 quits, anything else continues with the current settings. Its
 *   main loop is PeekMessage(PM_REMOVE) / TranslateMessage /
 *   DispatchMessage until empty, setting GIsRequestingExit on WM_QUIT.
 * - WinDrv.dll UWindowsViewport::OpenWindow: AdjustWindowRect, then
 *   CreateWindowEx(WS_EX_APPWINDOW, "", WS_OVERLAPPEDWINDOW (or
 *   WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS with a parent), CW_USEDEFAULT,
 *   CW_USEDEFAULT, w, h) through PerformCreateWindowEx, optionally
 *   SetWindowLong(GWL_STYLE, WS_POPUP|WS_VISIBLE) and SetMenu, then
 *   ShowWindow(SW_SHOWNOACTIVATE), UpdateWindow, and finally
 *   SetActiveWindow. SetTopness uses SetWindowPos(HWND_TOPMOST /
 *   HWND_NOTOPMOST, SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW).
 *   WM_CREATE calls ImmAssociateContext(hwnd, NULL). WM_SIZE (re)creates
 *   the software frame: CreateDIBSection(GetDC(NULL), top-down, 32 bpp
 *   BI_RGB or 16 bpp BI_BITFIELDS 555/565 chosen from
 *   GetDeviceCaps(GetDC(GetDesktopWindow()), BITSPIXEL)) selected into a
 *   memory DC from CreateCompatibleDC(NULL). Unlock (every frame) and
 *   WM_PAINT do GetDC(hwnd), SelectObject(memdc, dib), BitBlt(dc, 0, 0, w,
 *   h, memdc, 0, 0, SRCCOPY), ReleaseDC; WM_PAINT does it between
 *   BeginPaint/EndPaint, or returns 1 without validating when there is no
 *   frame yet. WM_ERASEBKGND returns 0, WM_MOUSEACTIVATE 1.
 * - WinDrv input: WM_KEYDOWN/WM_SYSKEYDOWN -> press of the VK (Alt+Enter,
 *   checked with GetKeyState(VK_MENU) & 0x8000, toggles fullscreen),
 *   WM_KEYUP/WM_SYSKEYUP -> release, WM_CHAR/WM_SYSCHAR -> Input->Key
 *   (13 is dropped). UpdateInput, every frame, compares the engine's key
 *   state with GetKeyState for all 256 VKs and synthesises presses (only
 *   while GetFocus() is the viewport) and releases, so GetKeyState must
 *   match the messages already delivered. Mouse look (fullscreen, or while
 *   captured): WM_MOUSEMOVE lParam minus the client centre is the motion;
 *   further WM_MOUSEMOVEs are pulled with PeekMessage(hwnd, WM_MOUSEMOVE,
 *   WM_MOUSEMOVE, PM_REMOVE) and summed (so pending mouse moves must be
 *   coalesced, as Windows does), then SetCursorPos(ClientToScreen(centre)).
 *   After that it drains PeekMessage(NULL, WM_KEYFIRST, 0x109) with
 *   TranslateMessage/DispatchMessage. Windowed and not captured (the
 *   UWindow menus: WinDrv releases the capture and shows the cursor
 *   there), WM_MOUSEMOVE's client coordinates go to Engine->MousePosition,
 *   the menu cursor follows them, and the game only picks the Windows
 *   cursor shape with SetCursor instead of drawing a cursor itself; hence
 *   video.c's software cursor where the host shows no pointer. Observed
 *   with the Steam build when ddraw is unavailable: D3DDrv fails, SoftDrv
 *   runs windowed at WindowedViewportX/Y with a 32 bpp DIB (the depth
 *   follows GetDeviceCaps BITSPIXEL), the -safe/-changevideo/recovery
 *   wizard (template 104 with page 2017/2020) returns IDCANCEL and the
 *   game starts. Buttons map to IK_LeftMouse etc.,
 *   WM_MOUSEWHEEL's HIWORD(wParam) to IK_MouseW. SetMouseCapture:
 *   SetForegroundWindow, GetCursorPos (saved), SetCursorPos(centre),
 *   SetCapture, SystemParametersInfo(SPI_SETMOUSE), ShowCursor(FALSE),
 *   ClipCursor(client rect in screen coordinates); release does
 *   SetCapture(NULL), SetCursorPos(saved) and ShowCursor(TRUE) until the
 *   count is >= 0. WM_KILLFOCUS while fullscreen ends fullscreen and
 *   minimises the window, so host focus changes do not send it (below).
 * - Window.dll's WDialog::OnInitDialog binds every WControl with
 *   GetDlgItem(dialog, id) (asserted non-NULL), then subclasses it; it
 *   localises captions through EnumChildWindows + WM_GETTEXT/WM_SETTEXT.
 *
 * Model: every HWND is an object in the shared handle table. There is no
 * non-client area (client rect = window rect, AdjustWindowRect is the
 * identity). Exactly one window is shown on the host: the visible window
 * whose class name ends in "WWindowsViewportWindow", or failing that the
 * first visible top-level window that receives a full-size blit. Host
 * keyboard input goes to the focus window when it is inside that window
 * (or there is none), else to that window, so hidden log or dialog windows
 * cannot take the game's input. Dialog creation does not move the focus.
 * Host focus changes deliver WM_ACTIVATEAPP and WM_NCACTIVATE only. */
#include "user32_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

static struct win *desktop, *msg_root;
static HWND focus_hwnd, active_hwnd, foreground_hwnd;

static DWORD cur_tid(void)
{
    if (rl_thread_has_teb())
        return rl_teb()->UniqueThread;
    return (DWORD)syscall(SYS_gettid);
}

/* ==================================================================== */
/* Basics                                                                */
/* ==================================================================== */

void win_screen_size(int *w, int *h)
{
    if (rl_video_ready())
        rl_video_size(w, h);
    else
        rl_video_default_size(w, h);
    if (*w <= 0 || *h <= 0) {
        *w = 640;
        *h = 480;
    }
}

static struct win *alloc_window(struct wclass *cls)
{
    struct win *w = calloc(1, sizeof *w);
    w->cls = cls;
    w->proc = cls->proc;
    w->unicode = cls->unicode;
    w->extra_size = cls->wnd_extra;
    if (w->extra_size)
        w->extra = calloc(1, (size_t)w->extra_size);
    w->hwnd = wh_alloc(w, WH_WINDOW);
    w->tid = cur_tid();
    w->refs = 1;
    win_lock();
    cls->windows++;
    win_unlock();
    return w;
}

static void user_init(void)
{
    static int done;
    if (done)
        return;
    win_lock();
    if (!done) {
        class_init();
        struct wclass *dc = class_find(WIN_RES(0x8001), NULL);
        desktop = alloc_window(dc);
        desktop->style = WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
        desktop->tid = 0;
        int sw, sh;
        win_screen_size(&sw, &sh);
        desktop->rect = (RECT){ 0, 0, sw, sh };
        msg_root = alloc_window(dc);
        msg_root->style = WS_POPUP;
        msg_root->tid = 0;
        done = 1;
    }
    win_unlock();
}

struct win *win_desktop(void)
{
    user_init();
    int sw, sh;
    win_screen_size(&sw, &sh);
    desktop->rect = (RECT){ 0, 0, sw, sh };
    return desktop;
}

struct win *win_get_quiet(HWND h)
{
    user_init();
    if (!h)
        return NULL;
    return wh_get(h, WH_WINDOW);
}

struct win *win_get(HWND h)
{
    struct win *w = win_get_quiet(h);
    if (!w)
        rl_set_last_error(ERROR_INVALID_WINDOW_HANDLE);
    return w;
}

void win_addref(struct win *w)
{
    win_lock();
    w->refs++;
    win_unlock();
}

void win_release(struct win *w)
{
    win_lock();
    int last = --w->refs == 0 && w->destroyed;
    win_unlock();
    if (last) {
        free(w->fb);
        free(w);
    }
}

static int is_toplevel(struct win *w)
{
    return w->parent == desktop || w->parent == msg_root;
}

struct win *win_toplevel(struct win *w)
{
    while (w && w->parent && !is_toplevel(w))
        w = w->parent;
    return w;
}

int win_is_child_of(struct win *parent, struct win *w)
{
    for (struct win *p = w ? w->parent : NULL; p; p = p->parent)
        if (p == parent)
            return 1;
    return 0;
}

int win_is_visible(struct win *w)
{
    for (; w && w != desktop; w = w->parent) {
        if (!(w->style & WS_VISIBLE))
            return 0;
        if (w == msg_root)
            return 0;
    }
    return w == desktop;
}

void win_client_to_screen(struct win *w, POINT *pt)
{
    for (; w && w != desktop && w != msg_root; w = w->parent) {
        pt->x += w->rect.left;
        pt->y += w->rect.top;
    }
}

void win_screen_to_client(struct win *w, POINT *pt)
{
    POINT o = { 0, 0 };
    win_client_to_screen(w, &o);
    pt->x -= o.x;
    pt->y -= o.y;
}

void win_client_size(struct win *w, int *cx, int *cy)
{
    *cx = w->rect.right - w->rect.left;
    *cy = w->rect.bottom - w->rect.top;
}

static void screen_rect(struct win *w, RECT *r)
{
    POINT o = { 0, 0 };
    if (w->parent)
        win_client_to_screen(w->parent, &o);
    r->left = w->rect.left + o.x;
    r->top = w->rect.top + o.y;
    r->right = w->rect.right + o.x;
    r->bottom = w->rect.bottom + o.y;
}

/* ---- Tree ---- */

static void unlink_window(struct win *w)
{
    win_lock();
    struct win *p = w->parent;
    if (p) {
        if (w->prev)
            w->prev->next = w->next;
        else
            p->children = w->next;
        if (w->next)
            w->next->prev = w->prev;
    }
    w->next = w->prev = NULL;
    w->parent = NULL;
    win_unlock();
}

/* after: HWND_TOP, HWND_BOTTOM or a sibling to insert after. */
static void link_window(struct win *parent, struct win *w, HWND after)
{
    win_lock();
    w->parent = parent;
    struct win *a = NULL;
    if (after == HWND_BOTTOM) {
        for (a = parent->children; a && a->next; a = a->next)
            ;
    } else if (after != HWND_TOP && after != HWND_TOPMOST && after != HWND_NOTOPMOST) {
        a = wh_get(after, WH_WINDOW);
        if (a && a->parent != parent)
            a = NULL;
    }
    if (!a) {
        w->prev = NULL;
        w->next = parent->children;
        if (parent->children)
            parent->children->prev = w;
        parent->children = w;
    } else {
        w->prev = a;
        w->next = a->next;
        if (a->next)
            a->next->prev = w;
        a->next = w;
    }
    win_unlock();
}

/* Snapshot of child handles (z-order), so callbacks may change the tree.
 * Returns a malloc'd NULL-terminated array. */
static HWND *list_children(struct win *parent, int recurse)
{
    int n = 0, cap = 16;
    HWND *list = malloc((size_t)cap * sizeof(HWND));
    struct win *stack[256];
    int sp = 0;
    win_lock();
    struct win *c = parent->children;
    for (;;) {
        while (c) {
            if (n + 1 >= cap) {
                cap *= 2;
                list = realloc(list, (size_t)cap * sizeof(HWND));
            }
            list[n++] = c->hwnd;
            if (recurse && c->children && sp < 256) {
                stack[sp++] = c->next;
                c = c->children;
            } else {
                c = c->next;
            }
        }
        if (!sp)
            break;
        c = stack[--sp];
    }
    win_unlock();
    list[n] = NULL;
    return list;
}

/* ==================================================================== */
/* The window shown on the host                                          */
/* ==================================================================== */

static int class_is_viewport(struct wclass *c)
{
    static const char suffix[] = "wwindowsviewportwindow";
    size_t n = rl_wcslen(c->name), m = sizeof suffix - 1;
    if (n < m)
        return 0;
    for (size_t i = 0; i < m; i++)
        if (rl_towlower(c->name[n - m + i]) != (WCHAR)suffix[i])
            return 0;
    return 1;
}

/* Viewport windows, oldest first. This is looked up for every mouse event,
 * SetCursorPos and frame, so it is a short list rather than a table scan. */
#define MAX_VIEWPORTS 16
static HWND viewports[MAX_VIEWPORTS];
static int nviewports;

static void viewport_add(struct win *w)
{
    win_lock();
    w->is_viewport = 1;
    if (nviewports == MAX_VIEWPORTS) {
        memmove(viewports, viewports + 1, sizeof viewports - sizeof viewports[0]);
        nviewports--;
    }
    viewports[nviewports++] = w->hwnd;
    win_unlock();
}

static void viewport_remove(HWND hwnd)
{
    win_lock();
    for (int i = 0; i < nviewports; i++)
        if (viewports[i] == hwnd) {
            memmove(viewports + i, viewports + i + 1, (size_t)(nviewports - i - 1) * sizeof viewports[0]);
            nviewports--;
            break;
        }
    win_unlock();
}

struct win *win_video_window(void)
{
    struct win *best = NULL;
    win_lock();
    /* The most recently created visible one wins. */
    for (int i = nviewports - 1; i >= 0 && !best; i--) {
        struct win *w = wh_get(viewports[i], WH_WINDOW);
        if (w && !w->destroyed && win_is_visible(w))
            best = w;
    }
    win_unlock();
    return best;
}

void win_adopt_video(struct win *w)
{
    if (win_video_window() || !is_toplevel(w) || w->is_dialog)
        return;
    INFO("showing window %p (no viewport class) on the host", w->hwnd);
    viewport_add(w);
    win_video_update();
}

void win_video_update(void)
{
    struct win *v = win_video_window();
    if (!v)
        return;
    if (!rl_video_ready()) {
        if (rl_video_init())
            return;
        win_desktop();
    }
    int cx, cy;
    win_client_size(v, &cx, &cy);
    if (cx > 0 && cy > 0)
        rl_video_set_cursor_space(cx, cy);
}

struct win *win_mouse_target(POINT pt)
{
    HWND cap = msg_get_capture();
    struct win *w = win_get_quiet(cap);
    if (w)
        return w;
    struct win *v = win_video_window();
    if (!v)
        return win_get_quiet(active_hwnd);
    /* The deepest visible, enabled child of the viewport under the point. */
    struct win *t = v;
    for (;;) {
        POINT p = pt;
        win_screen_to_client(t, &p);
        struct win *hit = NULL;
        for (struct win *c = t->children; c; c = c->next) {
            if ((c->style & WS_VISIBLE) && !(c->style & WS_DISABLED) && p.x >= c->rect.left &&
                p.x < c->rect.right && p.y >= c->rect.top && p.y < c->rect.bottom) {
                hit = c;
                break;
            }
        }
        if (!hit)
            return t;
        t = hit;
    }
}

/* ==================================================================== */
/* Focus and activation                                                  */
/* ==================================================================== */

HWND win_get_focus(void) { return win_get_quiet(focus_hwnd) ? focus_hwnd : NULL; }
HWND win_get_active(void) { return win_get_quiet(active_hwnd) ? active_hwnd : NULL; }

static HWND set_focus_window(HWND hwnd)
{
    HWND prev = win_get_focus();
    if (prev == hwnd)
        return prev;
    focus_hwnd = hwnd;
    if (prev) {
        win_send(prev, WM_KILLFOCUS, (WPARAM)hwnd, 0, 1);
        if (focus_hwnd != hwnd)
            return prev;   /* changed by the callback */
    }
    if (hwnd && win_get_quiet(hwnd))
        win_send(hwnd, WM_SETFOCUS, (WPARAM)prev, 0, 1);
    return prev;
}

static int is_minimized(HWND h)
{
    struct win *w = win_get_quiet(h);
    return w && (w->style & WS_MINIMIZE);
}

static BOOL set_active_window(HWND hwnd, int mouse)
{
    HWND prev = win_get_active();
    if (prev == hwnd)
        return TRUE;
    struct win *pw = win_get_quiet(prev), *nw = win_get_quiet(hwnd);
    if (prev) {
        win_send(prev, WM_NCACTIVATE, FALSE, (LPARAM)hwnd, 1);
        win_send(prev, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, is_minimized(prev)), (LPARAM)hwnd, 1);
    }
    active_hwnd = hwnd;
    if (hwnd)
        foreground_hwnd = hwnd;
    DWORD old_tid = pw ? pw->tid : 0, new_tid = nw ? nw->tid : 0;
    if (old_tid != new_tid) {
        /* The application gains or loses activation. */
        HWND *list = list_children(desktop, 0);
        for (int pass = 0; pass < 2; pass++) {
            DWORD tid = pass ? new_tid : old_tid;
            if (!tid)
                continue;
            for (HWND *p = list; *p; p++) {
                struct win *t = win_get_quiet(*p);
                if (t && t->tid == tid)
                    win_send(*p, WM_ACTIVATEAPP, pass, pass ? old_tid : new_tid, 1);
            }
        }
        free(list);
    }
    if (hwnd && win_get_quiet(hwnd)) {
        win_send(hwnd, WM_NCACTIVATE, TRUE, (LPARAM)prev, 1);
        win_send(hwnd, WM_ACTIVATE, MAKEWPARAM(mouse ? WA_CLICKACTIVE : WA_ACTIVE, is_minimized(hwnd)), (LPARAM)prev, 1);
        if (active_hwnd == hwnd) {
            struct win *f = win_get_quiet(win_get_focus());
            struct win *a = win_get_quiet(hwnd);
            if (a && (!f || (f != a && !win_is_child_of(a, f))))
                set_focus_window(hwnd);
        }
    }
    return TRUE;
}

BOOL win_set_active(HWND hwnd, int mouse)
{
    return set_active_window(hwnd, mouse);
}

/* Activates another top-level window when w goes away. */
static void activate_other(struct win *w)
{
    if (win_get_active() != w->hwnd)
        return;
    struct win *o = win_get_quiet(w->owner);
    if (!o || !win_is_visible(o) || (o->style & WS_DISABLED)) {
        o = NULL;
        for (struct win *c = desktop->children; c; c = c->next)
            if (c != w && win_is_visible(c) && !(c->style & WS_DISABLED)) {
                o = c;
                break;
            }
    }
    set_active_window(o ? o->hwnd : NULL, 0);
}

/* Moves the focus out of w (being hidden or destroyed). */
static void revert_focus(struct win *w)
{
    struct win *f = win_get_quiet(win_get_focus());
    if (!f || (f != w && !win_is_child_of(w, f)))
        return;
    struct win *p = is_toplevel(w) ? NULL : w->parent;
    set_focus_window(p ? p->hwnd : NULL);
}

HWND win_set_focus(HWND hwnd)
{
    if (!hwnd)
        return set_focus_window(NULL);
    struct win *w = win_get(hwnd);
    if (!w)
        return NULL;
    if (hwnd == win_get_focus())
        return hwnd;
    struct win *top = w;
    for (;;) {
        if (top->style & (WS_MINIMIZE | WS_DISABLED))
            return NULL;
        if (is_toplevel(top) || !top->parent)
            break;
        top = top->parent;
    }
    if (top->hwnd != win_get_active()) {
        set_active_window(top->hwnd, 0);
        if (!win_get_quiet(hwnd) || top->hwnd != win_get_active())
            return NULL;
        if (win_get_focus() == hwnd)
            return NULL;
    }
    return set_focus_window(hwnd);
}

static HWND WINAPI u_SetFocus(HWND hwnd) { return win_set_focus(hwnd); }
RL_EXPORT("user32.dll", "SetFocus", u_SetFocus);

static HWND WINAPI u_GetFocus(void) { return win_get_focus(); }
RL_EXPORT("user32.dll", "GetFocus", u_GetFocus);

static HWND WINAPI u_SetActiveWindow(HWND hwnd)
{
    HWND prev = win_get_active();
    if (hwnd) {
        struct win *w = win_get(hwnd);
        if (!w)
            return NULL;
        if (!is_toplevel(w))
            w = win_toplevel(w);
        if ((w->style & WS_DISABLED))
            return NULL;
        hwnd = w->hwnd;
    }
    set_active_window(hwnd, 0);
    return prev;
}
RL_EXPORT("user32.dll", "SetActiveWindow", u_SetActiveWindow);

static HWND WINAPI u_GetActiveWindow(void)
{
    HWND a = win_get_active();
    struct win *w = win_get_quiet(a);
    return w && w->tid == cur_tid() ? a : NULL;
}
RL_EXPORT("user32.dll", "GetActiveWindow", u_GetActiveWindow);

static BOOL WINAPI u_SetForegroundWindow(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    w = win_toplevel(w);
    foreground_hwnd = w->hwnd;
    set_active_window(w->hwnd, 0);
    return TRUE;
}
RL_EXPORT("user32.dll", "SetForegroundWindow", u_SetForegroundWindow);

static HWND WINAPI u_GetForegroundWindow(void)
{
    return win_get_quiet(foreground_hwnd) ? foreground_hwnd : win_get_active();
}
RL_EXPORT("user32.dll", "GetForegroundWindow", u_GetForegroundWindow);

static BOOL WINAPI u_LockSetForegroundWindow(UINT code) { return TRUE; }
RL_EXPORT("user32.dll", "LockSetForegroundWindow", u_LockSetForegroundWindow);
static BOOL WINAPI u_AllowSetForegroundWindow(DWORD pid) { return TRUE; }
RL_EXPORT("user32.dll", "AllowSetForegroundWindow", u_AllowSetForegroundWindow);

/* Host focus: tell the application it lost or regained activation without
 * moving focus or activation (WM_KILLFOCUS would make the viewport leave
 * fullscreen and minimise itself). */
void win_host_focus(int gained)
{
    HWND a = win_get_active();
    if (!a)
        return;
    struct win *w = win_get_quiet(a);
    HWND *list = list_children(desktop, 0);
    for (HWND *p = list; *p; p++) {
        struct win *t = win_get_quiet(*p);
        if (t && t->tid == w->tid)
            win_send(*p, WM_ACTIVATEAPP, gained, 0, 1);
    }
    free(list);
    if (win_get_quiet(a))
        win_send(a, WM_NCACTIVATE, gained, 0, 1);
}

/* ==================================================================== */
/* Window positions                                                      */
/* ==================================================================== */

static void send_size_move(struct win *w)
{
    int cx, cy;
    win_client_size(w, &cx, &cy);
    WPARAM type = (w->style & WS_MINIMIZE) ? SIZE_MINIMIZED : (w->style & WS_MAXIMIZE) ? SIZE_MAXIMIZED : SIZE_RESTORED;
    win_send(w->hwnd, WM_SIZE, type, MAKELPARAM(cx, cy), 1);
    if (win_get_quiet(w->hwnd))
        win_send(w->hwnd, WM_MOVE, 0, MAKELPARAM(w->rect.left, w->rect.top), 1);
}

static BOOL set_window_pos(struct win *w, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    if (w == desktop || w == msg_root) {
        rl_set_last_error(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    RECT old = w->rect;
    int ocx = old.right - old.left, ocy = old.bottom - old.top;
    if (flags & SWP_NOMOVE) { x = old.left; y = old.top; }
    if (flags & SWP_NOSIZE) { cx = ocx; cy = ocy; }
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (x == old.left && y == old.top) flags |= SWP_NOMOVE;
    if (cx == ocx && cy == ocy) flags |= SWP_NOSIZE;
    int visible = (w->style & WS_VISIBLE) != 0;
    if (visible) flags &= ~SWP_SHOWWINDOW;
    else flags &= ~SWP_HIDEWINDOW;
    if ((flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)) == (SWP_SHOWWINDOW | SWP_HIDEWINDOW))
        flags &= ~(SWP_SHOWWINDOW | SWP_HIDEWINDOW);
    if (!is_toplevel(w) || w->hwnd == win_get_active())
        flags |= SWP_NOACTIVATE;
    if (after == w->hwnd)
        flags |= SWP_NOZORDER;

    WINDOWPOS wp = { w->hwnd, after, x, y, cx, cy, flags };
    win_addref(w);
    if (!(flags & SWP_NOSENDCHANGING)) {
        win_send(w->hwnd, WM_WINDOWPOSCHANGING, 0, (LPARAM)&wp, 1);
        if (w->destroyed) {
            win_release(w);
            return FALSE;
        }
        if (!(wp.flags & SWP_NOMOVE)) { x = wp.x; y = wp.y; }
        if (!(wp.flags & SWP_NOSIZE)) { cx = wp.cx < 0 ? 0 : wp.cx; cy = wp.cy < 0 ? 0 : wp.cy; }
        flags = wp.flags | (flags & SWP_STATECHANGED);
        after = wp.hwndInsertAfter;
    }
    w->rect = (RECT){ x, y, x + cx, y + cy };
    if (!(flags & SWP_NOZORDER) && w->parent) {
        if (after == HWND_TOPMOST)
            w->exstyle |= WS_EX_TOPMOST;
        else if (after == HWND_NOTOPMOST)
            w->exstyle &= ~WS_EX_TOPMOST;
        struct win *p = w->parent;
        unlink_window(w);
        link_window(p, w, after);
    }
    if (flags & SWP_SHOWWINDOW) {
        w->style |= WS_VISIBLE;
        paint_invalidate(w, NULL, 1, 1);
    } else if (flags & SWP_HIDEWINDOW) {
        w->style &= ~WS_VISIBLE;
        paint_validate(w, NULL);
        revert_focus(w);
        if (is_toplevel(w))
            activate_other(w);
        msg_window_gone(w->hwnd);
    } else if (!(flags & SWP_NOSIZE) && !(flags & SWP_NOREDRAW)) {
        paint_invalidate(w, NULL, 1, 1);
    }
    if (!(flags & SWP_NOACTIVATE) && win_is_visible(w))
        set_active_window(w->hwnd, 0);
    int changed = (flags & (SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER)) != (SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER) ||
                  (flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW | SWP_FRAMECHANGED | SWP_STATECHANGED));
    if (changed && !w->destroyed) {
        wp = (WINDOWPOS){ w->hwnd, after, x, y, cx, cy, flags };
        win_send(w->hwnd, WM_WINDOWPOSCHANGED, 0, (LPARAM)&wp, 1);
    }
    if (w->is_viewport)
        win_video_update();
    win_release(w);
    return TRUE;
}

static BOOL WINAPI u_SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    TRACE("SetWindowPos(%p, %p, %d, %d, %d, %d, %#x)", hwnd, after, x, y, cx, cy, flags);
    return set_window_pos(w, after, x, y, cx, cy, flags & ~SWP_STATECHANGED);
}
RL_EXPORT("user32.dll", "SetWindowPos", u_SetWindowPos);

static BOOL WINAPI u_MoveWindow(HWND hwnd, int x, int y, int cx, int cy, BOOL repaint)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    return set_window_pos(w, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE | (repaint ? 0 : SWP_NOREDRAW));
}
RL_EXPORT("user32.dll", "MoveWindow", u_MoveWindow);

static BOOL WINAPI u_BringWindowToTop(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    return set_window_pos(w, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
}
RL_EXPORT("user32.dll", "BringWindowToTop", u_BringWindowToTop);

/* Begin/End/DeferWindowPos apply each change at once. */
static HANDLE WINAPI u_BeginDeferWindowPos(int n) { return (HANDLE)(uintptr_t)0x0D0F0000; }
RL_EXPORT("user32.dll", "BeginDeferWindowPos", u_BeginDeferWindowPos);
static HANDLE WINAPI u_DeferWindowPos(HANDLE h, HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT f)
{
    return u_SetWindowPos(hwnd, after, x, y, cx, cy, f) ? h : NULL;
}
RL_EXPORT("user32.dll", "DeferWindowPos", u_DeferWindowPos);
static BOOL WINAPI u_EndDeferWindowPos(HANDLE h) { return TRUE; }
RL_EXPORT("user32.dll", "EndDeferWindowPos", u_EndDeferWindowPos);

static void maximized_rect(struct win *w, RECT *r)
{
    if (is_toplevel(w)) {
        int sw, sh;
        win_screen_size(&sw, &sh);
        *r = (RECT){ 0, 0, sw, sh };
    } else {
        int cx, cy;
        win_client_size(w->parent, &cx, &cy);
        *r = (RECT){ 0, 0, cx, cy };
    }
}

static BOOL show_window(struct win *w, int cmd)
{
    HWND hwnd = w->hwnd;
    int was_visible = (w->style & WS_VISIBLE) != 0;
    int show = 1;
    UINT swp = 0;
    RECT nr = w->rect;
    int child = (w->style & WS_CHILD) && !is_toplevel(w);

    switch (cmd) {
    case SW_HIDE:
        if (!was_visible)
            return FALSE;
        show = 0;
        swp |= SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE;
        if (hwnd != win_get_active())
            swp |= SWP_NOACTIVATE | SWP_NOZORDER;
        break;
    case SW_SHOWMINNOACTIVE: case SW_MINIMIZE: case SW_FORCEMINIMIZE:
        swp |= SWP_NOACTIVATE | SWP_NOZORDER;
        /* fall through */
    case SW_SHOWMINIMIZED:
        swp |= SWP_SHOWWINDOW | SWP_FRAMECHANGED | SWP_NOSIZE | SWP_NOMOVE;
        if (!(w->style & WS_MINIMIZE)) {
            if (!(w->style & WS_MAXIMIZE))
                w->normal_rect = w->rect;
            w->style |= WS_MINIMIZE;
            w->style &= ~WS_MAXIMIZE;
            swp |= SWP_STATECHANGED;
        }
        break;
    case SW_SHOWMAXIMIZED:
        swp |= SWP_SHOWWINDOW | SWP_FRAMECHANGED;
        if (!(w->style & WS_MAXIMIZE)) {
            if (!(w->style & WS_MINIMIZE))
                w->normal_rect = w->rect;
            w->style |= WS_MAXIMIZE;
            w->style &= ~WS_MINIMIZE;
            swp |= SWP_STATECHANGED;
            maximized_rect(w, &nr);
        } else {
            swp |= SWP_NOSIZE | SWP_NOMOVE;
        }
        break;
    case SW_SHOWNA:
        swp |= SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOMOVE;
        if (child)
            swp |= SWP_NOZORDER;
        break;
    case SW_SHOW:
        if (was_visible)
            return TRUE;
        swp |= SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOMOVE;
        if (child)
            swp |= SWP_NOACTIVATE | SWP_NOZORDER;
        break;
    case SW_SHOWNOACTIVATE:
        swp |= SWP_NOACTIVATE | SWP_NOZORDER;
        /* fall through */
    case SW_RESTORE: case SW_SHOWNORMAL: case SW_SHOWDEFAULT:
    default:
        swp |= SWP_SHOWWINDOW;
        if (w->style & (WS_MINIMIZE | WS_MAXIMIZE)) {
            int was_max = (w->style & WS_MAXIMIZE) != 0;
            w->style &= ~(WS_MINIMIZE | WS_MAXIMIZE);
            swp |= SWP_FRAMECHANGED | SWP_STATECHANGED;
            if (was_max || w->normal_rect.right > w->normal_rect.left)
                nr = w->normal_rect;
            if (nr.left == w->rect.left && nr.top == w->rect.top)
                swp |= SWP_NOMOVE;
        } else {
            if (was_visible)
                return TRUE;
            swp |= SWP_NOSIZE | SWP_NOMOVE;
        }
        if (child)
            swp |= SWP_NOACTIVATE | SWP_NOZORDER;
        break;
    }

    win_addref(w);
    if (show != was_visible || cmd == SW_SHOWNA) {
        win_send(hwnd, WM_SHOWWINDOW, show, 0, 1);
        if (w->destroyed) {
            win_release(w);
            return was_visible;
        }
    }
    set_window_pos(w, HWND_TOP, nr.left, nr.top, nr.right - nr.left, nr.bottom - nr.top, swp);
    if (!w->destroyed && w->need_size && show) {
        w->need_size = 0;
        send_size_move(w);
    }
    win_release(w);
    return was_visible;
}

static BOOL WINAPI u_ShowWindow(HWND hwnd, int cmd)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    TRACE("ShowWindow(%p, %d)", hwnd, cmd);
    return show_window(w, cmd);
}
RL_EXPORT("user32.dll", "ShowWindow", u_ShowWindow);
RL_EXPORT("user32.dll", "ShowWindowAsync", u_ShowWindow);

static BOOL WINAPI u_GetWindowRect(HWND hwnd, LPRECT r)
{
    struct win *w = win_get(hwnd);
    if (!w || !r)
        return FALSE;
    if (w == desktop)
        win_desktop();
    screen_rect(w, r);
    return TRUE;
}
RL_EXPORT("user32.dll", "GetWindowRect", u_GetWindowRect);

static BOOL WINAPI u_GetClientRect(HWND hwnd, LPRECT r)
{
    struct win *w = win_get(hwnd);
    if (!w || !r)
        return FALSE;
    if (w == desktop)
        win_desktop();
    int cx, cy;
    win_client_size(w, &cx, &cy);
    *r = (RECT){ 0, 0, cx, cy };
    return TRUE;
}
RL_EXPORT("user32.dll", "GetClientRect", u_GetClientRect);

/* No non-client area: window and client rectangles are the same. */
static BOOL WINAPI u_AdjustWindowRect(LPRECT r, DWORD style, BOOL menu) { return r != NULL; }
RL_EXPORT("user32.dll", "AdjustWindowRect", u_AdjustWindowRect);
static BOOL WINAPI u_AdjustWindowRectEx(LPRECT r, DWORD style, BOOL menu, DWORD ex) { return r != NULL; }
RL_EXPORT("user32.dll", "AdjustWindowRectEx", u_AdjustWindowRectEx);

static int map_origin(HWND h, POINT *o)
{
    o->x = o->y = 0;
    if (!h)
        return 1;
    struct win *w = win_get(h);
    if (!w)
        return 0;
    win_client_to_screen(w, o);
    return 1;
}

static int WINAPI u_MapWindowPoints(HWND from, HWND to, LPPOINT pts, UINT n)
{
    POINT a, b;
    if (!map_origin(from, &a) || !map_origin(to, &b))
        return 0;
    int dx = a.x - b.x, dy = a.y - b.y;
    for (UINT i = 0; i < n; i++) {
        pts[i].x += dx;
        pts[i].y += dy;
    }
    rl_set_last_error(ERROR_SUCCESS);
    return MAKELONG((WORD)dx, (WORD)dy);
}
RL_EXPORT("user32.dll", "MapWindowPoints", u_MapWindowPoints);

static BOOL WINAPI u_ClientToScreen(HWND hwnd, LPPOINT pt)
{
    struct win *w = win_get(hwnd);
    if (!w || !pt)
        return FALSE;
    win_client_to_screen(w, pt);
    return TRUE;
}
RL_EXPORT("user32.dll", "ClientToScreen", u_ClientToScreen);

static BOOL WINAPI u_ScreenToClient(HWND hwnd, LPPOINT pt)
{
    struct win *w = win_get(hwnd);
    if (!w || !pt)
        return FALSE;
    win_screen_to_client(w, pt);
    return TRUE;
}
RL_EXPORT("user32.dll", "ScreenToClient", u_ScreenToClient);

static struct win *child_from_point(struct win *parent, POINT pt, int skip_hidden)
{
    for (struct win *c = parent->children; c; c = c->next) {
        if (skip_hidden && (!(c->style & WS_VISIBLE)))
            continue;
        if (pt.x >= c->rect.left && pt.x < c->rect.right && pt.y >= c->rect.top && pt.y < c->rect.bottom)
            return c;
    }
    return NULL;
}

static HWND WINAPI u_WindowFromPoint(POINT pt)
{
    struct win *t = win_desktop();
    for (;;) {
        POINT p = pt;
        win_screen_to_client(t, &p);
        struct win *c = child_from_point(t, p, 1);
        if (!c || (c->style & WS_DISABLED))
            break;
        t = c;
    }
    return t->hwnd;
}
RL_EXPORT("user32.dll", "WindowFromPoint", u_WindowFromPoint);

static HWND WINAPI u_ChildWindowFromPoint(HWND parent, POINT pt)
{
    struct win *w = win_get(parent);
    if (!w)
        return NULL;
    int cx, cy;
    win_client_size(w, &cx, &cy);
    if (pt.x < 0 || pt.y < 0 || pt.x >= cx || pt.y >= cy)
        return NULL;
    struct win *c = child_from_point(w, pt, 0);
    return c ? c->hwnd : parent;
}
RL_EXPORT("user32.dll", "ChildWindowFromPoint", u_ChildWindowFromPoint);

static BOOL WINAPI u_GetWindowPlacement(HWND hwnd, WINDOWPLACEMENT *wp)
{
    struct win *w = win_get(hwnd);
    if (!w || !wp)
        return FALSE;
    wp->length = sizeof *wp;
    wp->flags = 0;
    wp->showCmd = (w->style & WS_MINIMIZE) ? SW_SHOWMINIMIZED : (w->style & WS_MAXIMIZE) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    wp->ptMinPosition = (POINT){ -1, -1 };
    wp->ptMaxPosition = (POINT){ -1, -1 };
    wp->rcNormalPosition = (w->style & (WS_MINIMIZE | WS_MAXIMIZE)) ? w->normal_rect : w->rect;
    return TRUE;
}
RL_EXPORT("user32.dll", "GetWindowPlacement", u_GetWindowPlacement);

static BOOL WINAPI u_SetWindowPlacement(HWND hwnd, const WINDOWPLACEMENT *wp)
{
    struct win *w = win_get(hwnd);
    if (!w || !wp)
        return FALSE;
    const RECT *r = &wp->rcNormalPosition;
    if (w->style & (WS_MINIMIZE | WS_MAXIMIZE))
        w->normal_rect = *r;
    else
        set_window_pos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                       SWP_NOZORDER | SWP_NOACTIVATE);
    show_window(w, (int)wp->showCmd);
    return TRUE;
}
RL_EXPORT("user32.dll", "SetWindowPlacement", u_SetWindowPlacement);

/* ==================================================================== */
/* Creation and destruction                                              */
/* ==================================================================== */

HWND win_create(DWORD exstyle, LPCWSTR cls_name, LPCWSTR title, DWORD style, int x, int y, int cx, int cy,
                HWND parent_h, HMENU menu, HINSTANCE hinst, LPVOID param, int unicode)
{
    user_init();
    if (!cls_name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    struct wclass *cls = class_find(cls_name, hinst);
    if (!cls) {
        char tmp[128];
        if (IS_INTRESOURCE(cls_name))
            snprintf(tmp, sizeof tmp, "#%u", (unsigned)(uintptr_t)cls_name);
        else
            rl_w2utf8(cls_name, tmp, sizeof tmp);
        WARN("CreateWindowEx: no window class %s", tmp);
        rl_set_last_error(ERROR_CANNOT_FIND_WND_CLASS);
        return NULL;
    }
    struct win *parent = desktop;
    HWND owner = NULL;
    if (parent_h == HWND_MESSAGE) {
        parent = msg_root;
    } else if (style & WS_CHILD) {
        parent = win_get(parent_h);
        if (!parent || parent == msg_root) {
            rl_set_last_error(1406 /* ERROR_TLW_WITH_WSCHILD */);
            return NULL;
        }
    } else if (parent_h) {
        struct win *o = win_get(parent_h);
        if (!o)
            return NULL;
        owner = win_toplevel(o)->hwnd;
    }

    /* Default geometry. */
    int sw, sh;
    win_screen_size(&sw, &sh);
    if (parent == desktop && !(style & WS_POPUP)) {
        if (x == CW_USEDEFAULT) { x = 0; y = 0; }
        if (cx == CW_USEDEFAULT) { cx = sw * 3 / 4; cy = sh * 3 / 4; }
    } else {
        if (x == CW_USEDEFAULT) { x = 0; y = 0; }
        if (cx == CW_USEDEFAULT) { cx = 0; cy = 0; }
    }
    if (y == CW_USEDEFAULT)
        y = 0;
    if (cy == CW_USEDEFAULT)
        cy = 0;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;

    struct win *w = alloc_window(cls);
    if (!w->hwnd) {
        free(w);
        return NULL;
    }
    HWND hwnd = w->hwnd;
    win_addref(w);   /* held until creation finishes */
    w->style = style & ~WS_VISIBLE;
    if (!(style & (WS_CHILD | WS_POPUP)))
        w->style |= WS_CLIPSIBLINGS | WS_CAPTION;
    w->exstyle = exstyle;
    w->hinst = hinst;
    w->owner = owner;
    w->id = (UINT_PTR)menu;
    if (class_is_viewport(cls))
        viewport_add(w);
    if (exstyle & WS_EX_TOPMOST)
        w->exstyle |= WS_EX_TOPMOST;
    link_window(parent, w, (style & (WS_CHILD | WS_MAXIMIZE)) == WS_CHILD ? HWND_BOTTOM : HWND_TOP);
    w->rect = (RECT){ x, y, x + cx, y + cy };
    w->normal_rect = w->rect;

    CREATESTRUCTW cs = { param, hinst, menu, parent_h, cy, cx, y, x, (LONG)style, title, cls_name, exstyle };

    if ((style & WS_THICKFRAME) || !(style & (WS_POPUP | WS_CHILD))) {
        MINMAXINFO mmi;
        memset(&mmi, 0, sizeof mmi);
        mmi.ptReserved = (POINT){ cx, cy };
        mmi.ptMaxSize = (POINT){ sw, sh };
        mmi.ptMaxPosition = (POINT){ 0, 0 };
        mmi.ptMinTrackSize = (POINT){ 0, 0 };
        mmi.ptMaxTrackSize = (POINT){ 16384, 16384 };
        win_send(hwnd, WM_GETMINMAXINFO, 0, (LPARAM)&mmi, 1);
        if (w->destroyed)
            goto failed;
        if (cx > mmi.ptMaxTrackSize.x) cx = mmi.ptMaxTrackSize.x;
        if (cy > mmi.ptMaxTrackSize.y) cy = mmi.ptMaxTrackSize.y;
        if (cx < mmi.ptMinTrackSize.x) cx = mmi.ptMinTrackSize.x;
        if (cy < mmi.ptMinTrackSize.y) cy = mmi.ptMinTrackSize.y;
        cs.cx = cx;
        cs.cy = cy;
        w->rect = (RECT){ x, y, x + cx, y + cy };
        w->normal_rect = w->rect;
    }

    /* cs holds Unicode strings whichever CreateWindowEx was called (the A
     * entry point converts); win_call_proc gives ANSI procs an ANSI copy. */
    if (!win_call_proc(hwnd, w->proc, w->unicode, 1, WM_NCCREATE, 0, (LPARAM)&cs)) {
        DEBUG("CreateWindowEx: WM_NCCREATE returned FALSE");
        goto failed;
    }
    if (w->destroyed)
        goto failed;
    RECT r = w->rect;
    win_send(hwnd, WM_NCCALCSIZE, FALSE, (LPARAM)&r, 1);
    if (w->destroyed)
        goto failed;
    if (win_call_proc(hwnd, w->proc, w->unicode, 1, WM_CREATE, 0, (LPARAM)&cs) == -1) {
        DEBUG("CreateWindowEx: WM_CREATE returned -1");
        win_destroy(hwnd);
        goto failed;
    }
    if (w->destroyed)
        goto failed;
    w->created = 1;
    if (!(style & WS_VISIBLE))
        send_size_move(w);
    else
        w->need_size = 1;
    if (w->destroyed)
        goto failed;
    if ((style & WS_CHILD) && !(exstyle & 0x4 /* WS_EX_NOPARENTNOTIFY */) && parent != msg_root)
        win_send(parent->hwnd, WM_PARENTNOTIFY, MAKEWPARAM(WM_CREATE, (WORD)w->id), (LPARAM)hwnd, 1);
    if (w->destroyed)
        goto failed;
    if (style & WS_VISIBLE) {
        int cmd = (style & WS_MAXIMIZE) ? SW_SHOWMAXIMIZED : (style & WS_MINIMIZE) ? SW_SHOWMINIMIZED : SW_SHOW;
        if (style & (WS_MAXIMIZE | WS_MINIMIZE)) {
            w->style &= ~(WS_MAXIMIZE | WS_MINIMIZE);
        }
        show_window(w, cmd);
        if (w->destroyed)
            goto failed;
    }
    win_release(w);
    if (rl_log_level >= RL_LOG_TRACE) {
        char cname[80];
        rl_w2utf8(cls->name, cname, sizeof cname);
        TRACE("CreateWindowEx(%#x, %s, style %#x, %d,%d %dx%d, parent %p) -> %p", exstyle, cname, style, x, y, cx,
              cy, parent_h, hwnd);
    }
    return hwnd;

failed:
    if (w->is_viewport)
        viewport_remove(hwnd);
    if (!w->destroyed) {
        /* Never fully created: free without destruction messages. */
        msg_purge_window(hwnd);
        unlink_window(w);
        wh_free(hwnd);
        win_lock();
        w->cls->windows--;
        win_unlock();
        free(w->text);
        free(w->extra);
        w->destroyed = 1;
        win_release(w);
    }
    win_release(w);
    rl_set_last_error(ERROR_INVALID_PARAMETER);
    return NULL;
}

static HWND WINAPI u_CreateWindowExW(DWORD exstyle, LPCWSTR cls, LPCWSTR title, DWORD style, int x, int y,
                                     int cx, int cy, HWND parent, HMENU menu, HINSTANCE hinst, LPVOID param)
{
    return win_create(exstyle, cls, title, style, x, y, cx, cy, parent, menu, hinst, param, 1);
}
RL_EXPORT("user32.dll", "CreateWindowExW", u_CreateWindowExW);

static HWND WINAPI u_CreateWindowExA(DWORD exstyle, LPCSTR cls, LPCSTR title, DWORD style, int x, int y,
                                     int cx, int cy, HWND parent, HMENU menu, HINSTANCE hinst, LPVOID param)
{
    WCHAR *wc = win_a2w_dup(cls), *wt = win_a2w_dup(title);
    HWND h = win_create(exstyle, wc, wt, style, x, y, cx, cy, parent, menu, hinst, param, 0);
    if (!IS_INTRESOURCE(wc))
        free(wc);
    if (!IS_INTRESOURCE(wt))
        free(wt);
    return h;
}
RL_EXPORT("user32.dll", "CreateWindowExA", u_CreateWindowExA);

static void send_destroy(struct win *w)
{
    if (!win_get_quiet(w->hwnd))
        return;
    w->destroying = 1;
    revert_focus(w);
    win_send(w->hwnd, WM_DESTROY, 0, 0, 1);
    HWND *list = list_children(w, 0);
    for (HWND *p = list; *p; p++) {
        struct win *c = win_get_quiet(*p);
        if (c && !c->destroying)
            send_destroy(c);
    }
    free(list);
}

static void free_window(struct win *w)
{
    if (w->destroyed)
        return;
    HWND *list = list_children(w, 0);
    for (HWND *p = list; *p; p++) {
        struct win *c = win_get_quiet(*p);
        if (c)
            free_window(c);
    }
    free(list);
    HWND hwnd = w->hwnd;
    win_addref(w);
    win_send(hwnd, WM_NCDESTROY, 0, 0, 1);
    if (msg_get_capture() == hwnd)
        msg_window_gone(hwnd);
    msg_purge_window(hwnd);
    if (focus_hwnd == hwnd)
        focus_hwnd = NULL;
    if (active_hwnd == hwnd)
        active_hwnd = NULL;
    if (foreground_hwnd == hwnd)
        foreground_hwnd = NULL;
    if (w->ctl_free)
        w->ctl_free(w);
    for (struct wprop *p = w->props, *n; p; p = n) {
        n = p->next;
        free(p->name);
        free(p);
    }
    w->props = NULL;
    if (menu_is_valid((HMENU)w->id) && is_toplevel(w) && !(w->style & WS_CHILD))
        menu_destroy((HMENU)w->id);
    if (w->is_viewport)
        viewport_remove(hwnd);
    unlink_window(w);
    wh_free(hwnd);
    win_lock();
    w->cls->windows--;
    win_unlock();
    free(w->text);
    w->text = NULL;
    free(w->extra);
    w->extra = NULL;
    w->destroyed = 1;
    win_release(w);   /* the creation reference */
    win_release(w);
}

BOOL win_destroy(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    if (w == desktop || w == msg_root || w->tid != cur_tid()) {
        rl_set_last_error(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (w->destroying)
        return TRUE;
    TRACE("DestroyWindow(%p)", hwnd);
    win_addref(w);
    w->destroying = 1;
    int child = (w->style & WS_CHILD) && !is_toplevel(w);
    if (child && !(w->exstyle & 0x4))
        win_send(w->parent->hwnd, WM_PARENTNOTIFY, MAKEWPARAM(WM_DESTROY, (WORD)w->id), (LPARAM)hwnd, 1);
    if (!w->destroyed && (w->style & WS_VISIBLE)) {
        if (child)
            show_window(w, SW_HIDE);
        else
            set_window_pos(w, NULL, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE);
    }
    if (w->destroyed) {
        win_release(w);
        return TRUE;
    }
    /* Owned windows go first. */
    if (is_toplevel(w)) {
        HWND *list = list_children(desktop, 0);
        for (HWND *p = list; *p; p++) {
            struct win *o = win_get_quiet(*p);
            if (o && o->owner == hwnd && !o->destroying)
                win_destroy(*p);
        }
        free(list);
        activate_other(w);
    }
    w->destroying = 0;
    send_destroy(w);
    free_window(w);
    win_release(w);
    struct win *v = win_video_window();
    if (v)
        win_video_update();
    return TRUE;
}

static BOOL WINAPI u_DestroyWindow(HWND hwnd) { return win_destroy(hwnd); }
RL_EXPORT("user32.dll", "DestroyWindow", u_DestroyWindow);

/* ==================================================================== */
/* State queries                                                         */
/* ==================================================================== */

static BOOL WINAPI u_IsWindow(HWND hwnd) { return win_get_quiet(hwnd) != NULL; }
RL_EXPORT("user32.dll", "IsWindow", u_IsWindow);

static BOOL WINAPI u_IsWindowVisible(HWND hwnd)
{
    struct win *w = win_get_quiet(hwnd);
    return w && win_is_visible(w);
}
RL_EXPORT("user32.dll", "IsWindowVisible", u_IsWindowVisible);

static BOOL WINAPI u_IsWindowEnabled(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    return w && !(w->style & WS_DISABLED);
}
RL_EXPORT("user32.dll", "IsWindowEnabled", u_IsWindowEnabled);

static BOOL WINAPI u_IsIconic(HWND hwnd)
{
    struct win *w = win_get_quiet(hwnd);
    return w && (w->style & WS_MINIMIZE);
}
RL_EXPORT("user32.dll", "IsIconic", u_IsIconic);

static BOOL WINAPI u_IsZoomed(HWND hwnd)
{
    struct win *w = win_get_quiet(hwnd);
    return w && (w->style & WS_MAXIMIZE);
}
RL_EXPORT("user32.dll", "IsZoomed", u_IsZoomed);

static BOOL WINAPI u_IsWindowUnicode(HWND hwnd)
{
    struct win *w = win_get_quiet(hwnd);
    return w && w->unicode;
}
RL_EXPORT("user32.dll", "IsWindowUnicode", u_IsWindowUnicode);

static BOOL WINAPI u_IsChild(HWND parent, HWND hwnd)
{
    struct win *p = win_get_quiet(parent), *w = win_get_quiet(hwnd);
    if (!p || !w)
        return FALSE;
    for (; w && (w->style & WS_CHILD) && !is_toplevel(w); w = w->parent)
        if (w->parent == p)
            return TRUE;
    return FALSE;
}
RL_EXPORT("user32.dll", "IsChild", u_IsChild);

static BOOL WINAPI u_EnableWindow(HWND hwnd, BOOL enable)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    BOOL was_disabled = (w->style & WS_DISABLED) != 0;
    if (enable && was_disabled) {
        w->style &= ~WS_DISABLED;
        win_send(hwnd, WM_ENABLE, TRUE, 0, 1);
    } else if (!enable && !was_disabled) {
        win_send(hwnd, WM_CANCELMODE, 0, 0, 1);
        w->style |= WS_DISABLED;
        struct win *f = win_get_quiet(win_get_focus());
        if (f && (f == w || win_is_child_of(w, f)))
            set_focus_window(NULL);
        win_send(hwnd, WM_ENABLE, FALSE, 0, 1);
    }
    return was_disabled;
}
RL_EXPORT("user32.dll", "EnableWindow", u_EnableWindow);

static DWORD WINAPI u_GetWindowThreadProcessId(HWND hwnd, LPDWORD pid)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return 0;
    if (pid)
        *pid = (DWORD)getpid();
    return w->tid ? w->tid : cur_tid();
}
RL_EXPORT("user32.dll", "GetWindowThreadProcessId", u_GetWindowThreadProcessId);

/* ==================================================================== */
/* Tree queries                                                          */
/* ==================================================================== */

static HWND WINAPI u_GetDesktopWindow(void) { return win_desktop()->hwnd; }
RL_EXPORT("user32.dll", "GetDesktopWindow", u_GetDesktopWindow);

static HWND WINAPI u_GetParent(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return NULL;
    if ((w->style & WS_CHILD) && !is_toplevel(w))
        return w->parent->hwnd;
    if (w->style & WS_POPUP)
        return win_get_quiet(w->owner) ? w->owner : NULL;
    return NULL;
}
RL_EXPORT("user32.dll", "GetParent", u_GetParent);

static HWND WINAPI u_SetParent(HWND hwnd, HWND parent)
{
    struct win *w = win_get(hwnd);
    if (!w || w == desktop)
        return NULL;
    struct win *np = parent ? win_get(parent) : win_desktop();
    if (!np)
        return NULL;
    if (np == w || win_is_child_of(w, np)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    struct win *op = w->parent;
    HWND old = op ? op->hwnd : NULL;
    if (op != np) {
        int visible = (w->style & WS_VISIBLE) != 0;
        if (visible)
            show_window(w, SW_HIDE);
        unlink_window(w);
        link_window(np, w, HWND_TOP);
        if (visible)
            show_window(w, SW_SHOWNA);
    }
    return old;
}
RL_EXPORT("user32.dll", "SetParent", u_SetParent);

#define GW_HWNDFIRST 0
#define GW_HWNDLAST 1
#define GW_HWNDNEXT 2
#define GW_HWNDPREV 3
#define GW_OWNER 4
#define GW_CHILD 5
#define GW_ENABLEDPOPUP 6

static HWND WINAPI u_GetWindow(HWND hwnd, UINT cmd)
{
    struct win *w = win_get(hwnd), *r = NULL;
    if (!w)
        return NULL;
    switch (cmd) {
    case GW_HWNDFIRST: r = w->parent ? w->parent->children : NULL; break;
    case GW_HWNDLAST:
        for (r = w->parent ? w->parent->children : NULL; r && r->next; r = r->next)
            ;
        break;
    case GW_HWNDNEXT: r = w->next; break;
    case GW_HWNDPREV: r = w->prev; break;
    case GW_OWNER: return win_get_quiet(w->owner) ? w->owner : NULL;
    case GW_CHILD: r = w->children; break;
    case GW_ENABLEDPOPUP: return NULL;
    default:
        rl_set_last_error(ERROR_INVALID_GW_COMMAND);
        return NULL;
    }
    return r ? r->hwnd : NULL;
}
RL_EXPORT("user32.dll", "GetWindow", u_GetWindow);

static HWND WINAPI u_GetTopWindow(HWND hwnd)
{
    struct win *w = hwnd ? win_get(hwnd) : win_desktop();
    return w && w->children ? w->children->hwnd : NULL;
}
RL_EXPORT("user32.dll", "GetTopWindow", u_GetTopWindow);

#define GA_PARENT 1
#define GA_ROOT 2
#define GA_ROOTOWNER 3

static HWND WINAPI u_GetAncestor(HWND hwnd, UINT type)
{
    struct win *w = win_get(hwnd);
    if (!w || w == desktop)
        return NULL;
    switch (type) {
    case GA_PARENT: return w->parent ? w->parent->hwnd : NULL;
    case GA_ROOT: return win_toplevel(w)->hwnd;
    case GA_ROOTOWNER: {
        struct win *t = win_toplevel(w), *o;
        while ((o = win_get_quiet(t->owner)))
            t = o;
        return t->hwnd;
    }
    }
    return NULL;
}
RL_EXPORT("user32.dll", "GetAncestor", u_GetAncestor);

static int title_matches(struct win *w, LPCWSTR title)
{
    if (!title)
        return 1;
    return !rl_wcscmp(w->text ? w->text : (LPCWSTR)u"", title);
}

static int class_matches(struct win *w, LPCWSTR cls)
{
    if (!cls)
        return 1;
    if (IS_INTRESOURCE(cls))
        return w->cls->atom == (ATOM)(uintptr_t)cls;
    return !rl_wcsicmp(w->cls->name, cls);
}

static HWND find_window(HWND parent, HWND after, LPCWSTR cls, LPCWSTR title)
{
    struct win *p = parent == HWND_MESSAGE ? (user_init(), msg_root) : parent ? win_get(parent) : win_desktop();
    if (!p)
        return NULL;
    struct win *c = p->children;
    if (after) {
        struct win *a = win_get(after);
        if (!a || a->parent != p)
            return NULL;
        c = a->next;
    }
    for (; c; c = c->next)
        if (class_matches(c, cls) && title_matches(c, title))
            return c->hwnd;
    rl_set_last_error(ERROR_FILE_NOT_FOUND);
    return NULL;
}

static HWND WINAPI u_FindWindowExW(HWND parent, HWND after, LPCWSTR cls, LPCWSTR title)
{
    return find_window(parent, after, cls, title);
}
RL_EXPORT("user32.dll", "FindWindowExW", u_FindWindowExW);

static HWND WINAPI u_FindWindowExA(HWND parent, HWND after, LPCSTR cls, LPCSTR title)
{
    WCHAR *wc = win_a2w_dup(cls), *wt = win_a2w_dup(title);
    HWND h = find_window(parent, after, wc, wt);
    if (!IS_INTRESOURCE(wc))
        free(wc);
    if (!IS_INTRESOURCE(wt))
        free(wt);
    return h;
}
RL_EXPORT("user32.dll", "FindWindowExA", u_FindWindowExA);

static HWND WINAPI u_FindWindowW(LPCWSTR cls, LPCWSTR title) { return find_window(NULL, NULL, cls, title); }
RL_EXPORT("user32.dll", "FindWindowW", u_FindWindowW);
static HWND WINAPI u_FindWindowA(LPCSTR cls, LPCSTR title) { return u_FindWindowExA(NULL, NULL, cls, title); }
RL_EXPORT("user32.dll", "FindWindowA", u_FindWindowA);

typedef BOOL (CALLBACK *WNDENUMPROC)(HWND, LPARAM);

static BOOL enum_list(HWND *list, WNDENUMPROC proc, LPARAM lp, DWORD tid)
{
    for (HWND *p = list; *p; p++) {
        struct win *w = win_get_quiet(*p);
        if (!w || (tid && w->tid != tid))
            continue;
        if (!proc(*p, lp))
            break;
    }
    free(list);
    return TRUE;
}

static BOOL WINAPI u_EnumChildWindows(HWND parent, WNDENUMPROC proc, LPARAM lp)
{
    struct win *p = parent ? win_get(parent) : win_desktop();
    if (!p || !proc)
        return FALSE;
    return enum_list(list_children(p, 1), proc, lp, 0);
}
RL_EXPORT("user32.dll", "EnumChildWindows", u_EnumChildWindows);

static BOOL WINAPI u_EnumWindows(WNDENUMPROC proc, LPARAM lp)
{
    if (!proc)
        return FALSE;
    return enum_list(list_children(win_desktop(), 0), proc, lp, 0);
}
RL_EXPORT("user32.dll", "EnumWindows", u_EnumWindows);

static BOOL WINAPI u_EnumThreadWindows(DWORD tid, WNDENUMPROC proc, LPARAM lp)
{
    if (!proc)
        return FALSE;
    return enum_list(list_children(win_desktop(), 0), proc, lp, tid ? tid : cur_tid());
}
RL_EXPORT("user32.dll", "EnumThreadWindows", u_EnumThreadWindows);

/* ==================================================================== */
/* Window longs                                                          */
/* ==================================================================== */

typedef struct { DWORD styleOld, styleNew; } STYLESTRUCT;

static LONG get_window_long(HWND hwnd, int index, int unicode, int size)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return 0;
    if (index >= 0) {
        if (index + size > w->extra_size) {
            rl_set_last_error(ERROR_INVALID_INDEX);
            return 0;
        }
        if (size == 2) {
            WORD v;
            memcpy(&v, w->extra + index, 2);
            return v;
        }
        LONG v;
        memcpy(&v, w->extra + index, 4);
        return v;
    }
    switch (index) {
    case GWL_WNDPROC: return (LONG)(uintptr_t)w->proc;
    case GWL_HINSTANCE: return (LONG)(uintptr_t)w->hinst;
    case GWL_HWNDPARENT:
        if ((w->style & WS_CHILD) && !is_toplevel(w))
            return (LONG)(uintptr_t)w->parent->hwnd;
        return (LONG)(uintptr_t)(win_get_quiet(w->owner) ? w->owner : NULL);
    case GWL_ID: return (LONG)w->id;
    case GWL_STYLE: return (LONG)w->style;
    case GWL_EXSTYLE: return (LONG)w->exstyle;
    case GWL_USERDATA: return (LONG)w->userdata;
    }
    rl_set_last_error(ERROR_INVALID_INDEX);
    return 0;
}

static LONG set_window_long(HWND hwnd, int index, LONG value, int unicode, int size)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return 0;
    if (w == desktop) {
        rl_set_last_error(ERROR_ACCESS_DENIED);
        return 0;
    }
    LONG old;
    rl_set_last_error(ERROR_SUCCESS);
    if (index >= 0) {
        if (index + size > w->extra_size) {
            rl_set_last_error(ERROR_INVALID_INDEX);
            return 0;
        }
        old = get_window_long(hwnd, index, unicode, size);
        memcpy(w->extra + index, &value, (size_t)size);
        if (w->is_dialog && index == DWL_DLGPROC && size == 4)
            winproc_set_unicode((WNDPROC)(uintptr_t)value, unicode);
        return old;
    }
    switch (index) {
    case GWL_WNDPROC:
        old = (LONG)(uintptr_t)w->proc;
        w->proc = (WNDPROC)(uintptr_t)value;
        w->unicode = unicode;
        winproc_set_unicode(w->proc, unicode);
        return old;
    case GWL_HINSTANCE:
        old = (LONG)(uintptr_t)w->hinst;
        w->hinst = (HINSTANCE)(uintptr_t)value;
        return old;
    case GWL_HWNDPARENT:
        old = get_window_long(hwnd, index, unicode, 4);
        if ((w->style & WS_CHILD) && !is_toplevel(w))
            u_SetParent(hwnd, (HWND)(uintptr_t)value);
        else
            w->owner = (HWND)(uintptr_t)value;
        return old;
    case GWL_ID:
        old = (LONG)w->id;
        w->id = (UINT_PTR)value;
        return old;
    case GWL_USERDATA:
        old = (LONG)w->userdata;
        w->userdata = value;
        return old;
    case GWL_STYLE: case GWL_EXSTYLE: {
        DWORD *field = index == GWL_STYLE ? &w->style : &w->exstyle;
        STYLESTRUCT ss = { *field, (DWORD)value };
        old = (LONG)*field;
        win_send(hwnd, WM_STYLECHANGING, (WPARAM)index, (LPARAM)&ss, 1);
        if (w->destroyed)
            return old;
        int was_visible = win_is_visible(w);
        *field = ss.styleNew;
        win_send(hwnd, WM_STYLECHANGED, (WPARAM)index, (LPARAM)&ss, 1);
        if (index == GWL_STYLE && !w->destroyed && was_visible != win_is_visible(w)) {
            if (win_is_visible(w))
                paint_invalidate(w, NULL, 1, 1);
            if (w->is_viewport)
                win_video_update();
        }
        return old;
    }
    }
    rl_set_last_error(ERROR_INVALID_INDEX);
    return 0;
}

static LONG WINAPI u_GetWindowLongW(HWND h, int i) { return get_window_long(h, i, 1, 4); }
static LONG WINAPI u_GetWindowLongA(HWND h, int i) { return get_window_long(h, i, 0, 4); }
static LONG WINAPI u_SetWindowLongW(HWND h, int i, LONG v) { return set_window_long(h, i, v, 1, 4); }
static LONG WINAPI u_SetWindowLongA(HWND h, int i, LONG v) { return set_window_long(h, i, v, 0, 4); }
RL_EXPORT("user32.dll", "GetWindowLongW", u_GetWindowLongW);
RL_EXPORT("user32.dll", "GetWindowLongA", u_GetWindowLongA);
RL_EXPORT("user32.dll", "SetWindowLongW", u_SetWindowLongW);
RL_EXPORT("user32.dll", "SetWindowLongA", u_SetWindowLongA);
RL_EXPORT("user32.dll", "GetWindowLongPtrW", u_GetWindowLongW);
RL_EXPORT("user32.dll", "GetWindowLongPtrA", u_GetWindowLongA);
RL_EXPORT("user32.dll", "SetWindowLongPtrW", u_SetWindowLongW);
RL_EXPORT("user32.dll", "SetWindowLongPtrA", u_SetWindowLongA);

static WORD WINAPI u_GetWindowWord(HWND h, int i)
{
    if (i == -12 /* GWW_ID */ || i == -6 || i == -8)
        return (WORD)get_window_long(h, i, 1, 4);
    return (WORD)get_window_long(h, i, 1, 2);
}
RL_EXPORT("user32.dll", "GetWindowWord", u_GetWindowWord);

static WORD WINAPI u_SetWindowWord(HWND h, int i, WORD v)
{
    if (i < 0) {
        rl_set_last_error(ERROR_INVALID_INDEX);
        return 0;
    }
    return (WORD)set_window_long(h, i, v, 1, 2);
}
RL_EXPORT("user32.dll", "SetWindowWord", u_SetWindowWord);

/* ==================================================================== */
/* Text                                                                  */
/* ==================================================================== */

void win_set_text(struct win *w, LPCWSTR text)
{
    free(w->text);
    w->text = text && !IS_INTRESOURCE(text) ? rl_wcsdup(text) : NULL;
}

static BOOL WINAPI u_SetWindowTextW(HWND hwnd, LPCWSTR text)
{
    if (!win_get(hwnd))
        return FALSE;
    return (BOOL)win_send(hwnd, WM_SETTEXT, 0, (LPARAM)text, 1);
}
RL_EXPORT("user32.dll", "SetWindowTextW", u_SetWindowTextW);

static BOOL WINAPI u_SetWindowTextA(HWND hwnd, LPCSTR text)
{
    if (!win_get(hwnd))
        return FALSE;
    return (BOOL)win_send(hwnd, WM_SETTEXT, 0, (LPARAM)text, 0);
}
RL_EXPORT("user32.dll", "SetWindowTextA", u_SetWindowTextA);

static int WINAPI u_GetWindowTextW(HWND hwnd, LPWSTR buf, int count)
{
    if (!buf || count <= 0)
        return 0;
    buf[0] = 0;
    if (!win_get(hwnd))
        return 0;
    return (int)win_send(hwnd, WM_GETTEXT, (WPARAM)count, (LPARAM)buf, 1);
}
RL_EXPORT("user32.dll", "GetWindowTextW", u_GetWindowTextW);

static int WINAPI u_GetWindowTextA(HWND hwnd, LPSTR buf, int count)
{
    if (!buf || count <= 0)
        return 0;
    buf[0] = 0;
    if (!win_get(hwnd))
        return 0;
    return (int)win_send(hwnd, WM_GETTEXT, (WPARAM)count, (LPARAM)buf, 0);
}
RL_EXPORT("user32.dll", "GetWindowTextA", u_GetWindowTextA);

static int WINAPI u_GetWindowTextLengthW(HWND hwnd)
{
    if (!win_get(hwnd))
        return 0;
    return (int)win_send(hwnd, WM_GETTEXTLENGTH, 0, 0, 1);
}
RL_EXPORT("user32.dll", "GetWindowTextLengthW", u_GetWindowTextLengthW);

static int WINAPI u_GetWindowTextLengthA(HWND hwnd)
{
    if (!win_get(hwnd))
        return 0;
    return (int)win_send(hwnd, WM_GETTEXTLENGTH, 0, 0, 0);
}
RL_EXPORT("user32.dll", "GetWindowTextLengthA", u_GetWindowTextLengthA);

/* ==================================================================== */
/* Properties                                                            */
/* ==================================================================== */

static struct wprop **find_prop(struct win *w, LPCWSTR name)
{
    ATOM atom = IS_INTRESOURCE(name) ? (ATOM)(uintptr_t)name : win_atom_find(name);
    if (!atom)
        return NULL;
    for (struct wprop **pp = &w->props; *pp; pp = &(*pp)->next)
        if ((*pp)->atom == atom)
            return pp;
    return NULL;
}

static BOOL set_prop(HWND hwnd, LPCWSTR name, HANDLE data)
{
    struct win *w = win_get(hwnd);
    if (!w || !name)
        return FALSE;
    win_lock();
    struct wprop **pp = find_prop(w, name);
    if (pp) {
        (*pp)->data = data;
    } else {
        ATOM atom = win_atom_add(name);
        if (!atom) {
            win_unlock();
            rl_set_last_error(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        struct wprop *p = calloc(1, sizeof *p);
        p->atom = atom;
        p->name = IS_INTRESOURCE(name) ? NULL : rl_wcsdup(name);
        p->data = data;
        p->next = w->props;
        w->props = p;
    }
    win_unlock();
    return TRUE;
}

static HANDLE get_prop(HWND hwnd, LPCWSTR name, int remove)
{
    struct win *w = win_get_quiet(hwnd);
    if (!w || !name)
        return NULL;
    win_lock();
    struct wprop **pp = find_prop(w, name);
    HANDLE data = NULL;
    if (pp) {
        data = (*pp)->data;
        if (remove) {
            struct wprop *p = *pp;
            *pp = p->next;
            free(p->name);
            free(p);
        }
    }
    win_unlock();
    return data;
}

static BOOL WINAPI u_SetPropW(HWND hwnd, LPCWSTR name, HANDLE data) { return set_prop(hwnd, name, data); }
RL_EXPORT("user32.dll", "SetPropW", u_SetPropW);
static HANDLE WINAPI u_GetPropW(HWND hwnd, LPCWSTR name) { return get_prop(hwnd, name, 0); }
RL_EXPORT("user32.dll", "GetPropW", u_GetPropW);
static HANDLE WINAPI u_RemovePropW(HWND hwnd, LPCWSTR name) { return get_prop(hwnd, name, 1); }
RL_EXPORT("user32.dll", "RemovePropW", u_RemovePropW);

static BOOL WINAPI u_SetPropA(HWND hwnd, LPCSTR name, HANDLE data)
{
    WCHAR *w = win_a2w_dup(name);
    BOOL r = set_prop(hwnd, w, data);
    if (!IS_INTRESOURCE(w))
        free(w);
    return r;
}
RL_EXPORT("user32.dll", "SetPropA", u_SetPropA);

static HANDLE WINAPI u_GetPropA(HWND hwnd, LPCSTR name)
{
    WCHAR *w = win_a2w_dup(name);
    HANDLE r = get_prop(hwnd, w, 0);
    if (!IS_INTRESOURCE(w))
        free(w);
    return r;
}
RL_EXPORT("user32.dll", "GetPropA", u_GetPropA);

static HANDLE WINAPI u_RemovePropA(HWND hwnd, LPCSTR name)
{
    WCHAR *w = win_a2w_dup(name);
    HANDLE r = get_prop(hwnd, w, 1);
    if (!IS_INTRESOURCE(w))
        free(w);
    return r;
}
RL_EXPORT("user32.dll", "RemovePropA", u_RemovePropA);

/* ==================================================================== */
/* DefWindowProc                                                         */
/* ==================================================================== */

LRESULT win_def_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, int unicode)
{
    struct win *w = win_get_quiet(hwnd);
    if (!w)
        return 0;
    switch (msg) {
    case WM_NCCREATE: {
        if (lp) {
            LPCVOID name = unicode ? (LPCVOID)((CREATESTRUCTW *)lp)->lpszName : (LPCVOID)((CREATESTRUCTA *)lp)->lpszName;
            if (name && !IS_INTRESOURCE(name)) {
                if (unicode) {
                    win_set_text(w, name);
                } else {
                    WCHAR *t = win_a2w_dup(name);
                    win_set_text(w, t);
                    free(t);
                }
            }
        }
        return TRUE;
    }
    case WM_NCCALCSIZE: case WM_NCPAINT: case WM_NCDESTROY:
        return 0;
    case WM_NCHITTEST: {
        RECT r;
        screen_rect(w, &r);
        POINT pt = { (SHORT)LOWORD(lp), (SHORT)HIWORD(lp) };
        return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom ? HTCLIENT : 0;
    }
    case WM_NCACTIVATE: return TRUE;
    case WM_SETTEXT:
        if (unicode || !lp) {
            win_set_text(w, (LPCWSTR)lp);
        } else {
            WCHAR *t = win_a2w_dup((LPCSTR)lp);
            win_set_text(w, t);
            free(t);
        }
        return TRUE;
    case WM_GETTEXT: {
        if (!wp || !lp)
            return 0;
        LPCWSTR t = w->text ? w->text : (LPCWSTR)u"";
        if (unicode) {
            rl_wcsncpy_z((WCHAR *)lp, t, wp);
            return (LRESULT)rl_wcslen((WCHAR *)lp);
        }
        size_t n = rl_w2a(t, -1, (char *)lp, wp);
        ((char *)lp)[wp - 1] = 0;
        n = strlen((char *)lp);
        return (LRESULT)n;
    }
    case WM_GETTEXTLENGTH:
        return w->text ? (LRESULT)rl_wcslen(w->text) : 0;
    case WM_CLOSE:
        win_destroy(hwnd);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        if (paint_begin(hwnd, &ps))
            paint_end(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR: {
        if (!is_toplevel(w) && (w->style & WS_CHILD) && w->parent &&
            win_send(w->parent->hwnd, WM_SETCURSOR, wp, lp, unicode))
            return TRUE;
        if (LOWORD(lp) == HTCLIENT) {
            if (w->cls->cursor)
                msg_set_cursor(w->cls->cursor);
            return TRUE;
        }
        return FALSE;
    }
    case WM_MOUSEACTIVATE:
        if (!is_toplevel(w) && (w->style & WS_CHILD) && w->parent) {
            LRESULT r = win_send(w->parent->hwnd, WM_MOUSEACTIVATE, wp, lp, unicode);
            if (r)
                return r;
        }
        return MA_ACTIVATE;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && !(w->style & WS_MINIMIZE))
            win_set_focus(hwnd);
        return 0;
    case WM_SYSCOMMAND:
        switch (wp & 0xfff0) {
        case SC_CLOSE: return win_send(hwnd, WM_CLOSE, 0, 0, unicode);
        case SC_MINIMIZE: show_window(w, SW_MINIMIZE); return 0;
        case SC_MAXIMIZE: show_window(w, SW_SHOWMAXIMIZED); return 0;
        case SC_RESTORE: show_window(w, SW_RESTORE); return 0;
        }
        return 0;
    case WM_SYSKEYDOWN:
        if (wp == 0x73 /* VK_F4 */ && (lp & (1 << 29)))
            win_send(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0, unicode);
        return 0;
    case WM_WINDOWPOSCHANGED: {
        const WINDOWPOS *pos = (const WINDOWPOS *)lp;
        if (!pos)
            return 0;
        if (!(pos->flags & SWP_NOSIZE) || (pos->flags & SWP_STATECHANGED)) {
            int cx, cy;
            win_client_size(w, &cx, &cy);
            WPARAM type = (w->style & WS_MINIMIZE) ? SIZE_MINIMIZED : (w->style & WS_MAXIMIZE) ? SIZE_MAXIMIZED : SIZE_RESTORED;
            win_send(hwnd, WM_SIZE, type, MAKELPARAM(cx, cy), 1);
        }
        if (!(pos->flags & SWP_NOMOVE) && win_get_quiet(hwnd))
            win_send(hwnd, WM_MOVE, 0, MAKELPARAM(w->rect.left, w->rect.top), 1);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (!is_toplevel(w) && (w->style & WS_CHILD) && w->parent)
            return win_send(w->parent->hwnd, msg, wp, lp, unicode);
        return 0;
    case WM_SETREDRAW:
        w->redraw_off = !wp;
        if (wp)
            paint_invalidate(w, NULL, 1, 0);
        return 0;
    case WM_CANCELMODE:
        if (msg_get_capture() == hwnd)
            msg_set_capture(NULL);
        return 0;
    case WM_QUERYENDSESSION: case 0x0013 /* WM_QUERYOPEN */:
        return TRUE;
    case 0x0055 /* WM_NOTIFYFORMAT */:
        return unicode ? 2 : 1;
    case WM_GETFONT:
        return (LRESULT)w->font;
    case WM_SETFONT:
        w->font = (HFONT)wp;
        return 0;
    case WM_GETICON: case WM_SETICON:
        return 0;
    case WM_CTLCOLORMSGBOX: case 0x0133: case 0x0134: case 0x0135: case 0x0136: case 0x0137: case WM_CTLCOLORSTATIC:
        return (LRESULT)gdi_stock_object(0 /* WHITE_BRUSH */);
    }
    return 0;
}

static LRESULT WINAPI u_DefWindowProcW(HWND h, UINT m, WPARAM w, LPARAM l) { return win_def_proc(h, m, w, l, 1); }
static LRESULT WINAPI u_DefWindowProcA(HWND h, UINT m, WPARAM w, LPARAM l) { return win_def_proc(h, m, w, l, 0); }
RL_EXPORT("user32.dll", "DefWindowProcW", u_DefWindowProcW);
RL_EXPORT("user32.dll", "DefWindowProcA", u_DefWindowProcA);
/* No MDI frames in the game: MDI children behave like plain windows. */
RL_EXPORT("user32.dll", "DefMDIChildProcW", u_DefWindowProcW);
RL_EXPORT("user32.dll", "DefMDIChildProcA", u_DefWindowProcA);

static LRESULT WINAPI u_DefFrameProcW(HWND h, HWND client, UINT m, WPARAM w, LPARAM l) { return win_def_proc(h, m, w, l, 1); }
static LRESULT WINAPI u_DefFrameProcA(HWND h, HWND client, UINT m, WPARAM w, LPARAM l) { return win_def_proc(h, m, w, l, 0); }
RL_EXPORT("user32.dll", "DefFrameProcW", u_DefFrameProcW);
RL_EXPORT("user32.dll", "DefFrameProcA", u_DefFrameProcA);
