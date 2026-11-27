/* user32 painting: update regions (kept as rectangles), WM_PAINT
 * generation, BeginPaint/EndPaint, UpdateWindow, RedrawWindow, and window
 * DCs.
 *
 * A WM_PAINT is generated once per invalidation: retrieving it clears the
 * request while the update rectangle stays until BeginPaint/ValidateRect.
 * Windows would repeat WM_PAINT until the window validates, which spins a
 * PeekMessage-until-empty loop forever if a window never does (WinDrv's
 * viewport returns from WM_PAINT without validating while it has no frame
 * yet). Hidden windows are never invalid; showing a window invalidates
 * it. */
#include "user32_private.h"

#include <string.h>

static int rect_empty(const RECT *r) { return r->right <= r->left || r->bottom <= r->top; }

static void rect_union(RECT *d, const RECT *s)
{
    if (rect_empty(s))
        return;
    if (rect_empty(d)) {
        *d = *s;
        return;
    }
    if (s->left < d->left) d->left = s->left;
    if (s->top < d->top) d->top = s->top;
    if (s->right > d->right) d->right = s->right;
    if (s->bottom > d->bottom) d->bottom = s->bottom;
}

static void rect_clip(RECT *r, int cx, int cy)
{
    if (r->left < 0) r->left = 0;
    if (r->top < 0) r->top = 0;
    if (r->right > cx) r->right = cx;
    if (r->bottom > cy) r->bottom = cy;
}

void paint_invalidate(struct win *w, const RECT *r, int erase, int children)
{
    if (!w || !win_is_visible(w))
        return;
    int cx, cy;
    win_client_size(w, &cx, &cy);
    RECT u = r ? *r : (RECT){ 0, 0, cx, cy };
    rect_clip(&u, cx, cy);
    if (!rect_empty(&u) || !r) {
        if (rect_empty(&u))
            u = (RECT){ 0, 0, cx > 0 ? cx : 1, cy > 0 ? cy : 1 };
        rect_union(&w->update, &u);
        w->need_paint = 1;
        if (erase)
            w->need_erase = 1;
        msg_wake_thread(w->tid);
    }
    if (children)
        for (struct win *c = w->children; c; c = c->next)
            paint_invalidate(c, NULL, erase, 1);
}

void paint_validate(struct win *w, const RECT *r)
{
    if (!w)
        return;
    if (r && !rect_empty(&w->update)) {
        /* Only a rectangle covering the whole update area validates it. */
        if (r->left > w->update.left || r->top > w->update.top || r->right < w->update.right ||
            r->bottom < w->update.bottom)
            return;
    }
    w->update = (RECT){ 0, 0, 0, 0 };
    w->need_paint = 0;
    w->need_erase = 0;
}

static int has_update(struct win *w)
{
    return !rect_empty(&w->update) || w->need_paint;
}

static HWND find_request(struct win *w, DWORD tid, HWND filter)
{
    for (struct win *c = w->children; c; c = c->next) {
        if (!(c->style & WS_VISIBLE))
            continue;
        if (c->need_paint && c->tid == tid && !c->redraw_off) {
            struct win *f = filter ? win_get_quiet(filter) : NULL;
            if (!filter || c->hwnd == filter || (f && win_is_child_of(f, c)))
                return c->hwnd;
        }
        HWND h = find_request(c, tid, filter);
        if (h)
            return h;
    }
    return NULL;
}

HWND paint_take_request(DWORD tid, HWND filter)
{
    if (filter == (HWND)(intptr_t)-1)
        return NULL;
    win_lock();
    HWND h = find_request(win_desktop(), tid, filter);
    if (h) {
        struct win *w = win_get_quiet(h);
        w->need_paint = 0;
    }
    win_unlock();
    return h;
}

/* ---- API ---- */

static BOOL WINAPI u_InvalidateRect(HWND hwnd, const RECT *r, BOOL erase)
{
    if (!hwnd) {
        for (struct win *c = win_desktop()->children; c; c = c->next)
            paint_invalidate(c, NULL, erase, 1);
        return TRUE;
    }
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    paint_invalidate(w, r, erase, 0);
    return TRUE;
}
RL_EXPORT("user32.dll", "InvalidateRect", u_InvalidateRect);

static BOOL WINAPI u_InvalidateRgn(HWND hwnd, HRGN rgn, BOOL erase) { return u_InvalidateRect(hwnd, NULL, erase); }
RL_EXPORT("user32.dll", "InvalidateRgn", u_InvalidateRgn);

static BOOL WINAPI u_ValidateRect(HWND hwnd, const RECT *r)
{
    if (!hwnd) {
        for (struct win *c = win_desktop()->children; c; c = c->next)
            paint_invalidate(c, NULL, 1, 1);
        return TRUE;
    }
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    paint_validate(w, r);
    return TRUE;
}
RL_EXPORT("user32.dll", "ValidateRect", u_ValidateRect);

static BOOL WINAPI u_ValidateRgn(HWND hwnd, HRGN rgn) { return u_ValidateRect(hwnd, NULL); }
RL_EXPORT("user32.dll", "ValidateRgn", u_ValidateRgn);

static BOOL WINAPI u_GetUpdateRect(HWND hwnd, LPRECT r, BOOL erase)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    int any = !rect_empty(&w->update);
    if (r)
        *r = any ? w->update : (RECT){ 0, 0, 0, 0 };
    if (any && erase && w->need_erase) {
        HDC dc = gdi_window_dc(hwnd);
        if (win_send(hwnd, WM_ERASEBKGND, (WPARAM)dc, 0, 1))
            w->need_erase = 0;
        gdi_release_dc(dc);
    }
    return any;
}
RL_EXPORT("user32.dll", "GetUpdateRect", u_GetUpdateRect);

static int WINAPI u_GetUpdateRgn(HWND hwnd, HRGN rgn, BOOL erase)
{
    RECT r;
    return u_GetUpdateRect(hwnd, &r, erase) ? 2 /* SIMPLEREGION */ : 1 /* NULLREGION */;
}
RL_EXPORT("user32.dll", "GetUpdateRgn", u_GetUpdateRgn);

HDC paint_begin(HWND hwnd, PAINTSTRUCT *ps)
{
    struct win *w = win_get(hwnd);
    if (!w || !ps)
        return NULL;
    memset(ps, 0, sizeof *ps);
    HDC dc = gdi_window_dc(hwnd);
    ps->hdc = dc;
    ps->rcPaint = w->update;
    int erase = w->need_erase;
    w->update = (RECT){ 0, 0, 0, 0 };
    w->need_paint = 0;
    w->need_erase = 0;
    ps->fErase = TRUE;
    if (erase)
        ps->fErase = !win_send(hwnd, WM_ERASEBKGND, (WPARAM)dc, 0, 1);
    return dc;
}

void paint_end(HWND hwnd, const PAINTSTRUCT *ps)
{
    if (ps && ps->hdc)
        gdi_release_dc(ps->hdc);
}

static HDC WINAPI u_BeginPaint(HWND hwnd, LPPAINTSTRUCT ps) { return paint_begin(hwnd, ps); }
RL_EXPORT("user32.dll", "BeginPaint", u_BeginPaint);

static BOOL WINAPI u_EndPaint(HWND hwnd, const PAINTSTRUCT *ps)
{
    paint_end(hwnd, ps);
    return TRUE;
}
RL_EXPORT("user32.dll", "EndPaint", u_EndPaint);

static void update_now(struct win *w, int children)
{
    if (!win_is_visible(w))
        return;
    HWND hwnd = w->hwnd;
    if (has_update(w) && !w->redraw_off) {
        w->need_paint = 0;
        win_addref(w);
        win_send(hwnd, WM_PAINT, 0, 0, 1);
        int gone = w->destroyed;
        win_release(w);
        if (gone)
            return;
    }
    if (children) {
        for (struct win *c = w->children; c; c = c->next)
            update_now(c, 1);
    }
}

static BOOL WINAPI u_UpdateWindow(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    update_now(w, 1);
    return TRUE;
}
RL_EXPORT("user32.dll", "UpdateWindow", u_UpdateWindow);

#define RDW_INVALIDATE 0x0001
#define RDW_INTERNALPAINT 0x0002
#define RDW_ERASE 0x0004
#define RDW_VALIDATE 0x0008
#define RDW_NOINTERNALPAINT 0x0010
#define RDW_NOERASE 0x0020
#define RDW_NOCHILDREN 0x0040
#define RDW_ALLCHILDREN 0x0080
#define RDW_UPDATENOW 0x0100
#define RDW_ERASENOW 0x0200
#define RDW_FRAME 0x0400

static void redraw(struct win *w, const RECT *r, UINT flags)
{
    int children = (flags & RDW_ALLCHILDREN) != 0;
    if (flags & RDW_INVALIDATE)
        paint_invalidate(w, r, (flags & RDW_ERASE) != 0, children);
    else if (flags & RDW_INTERNALPAINT)
        w->need_paint = 1;
    if (flags & RDW_VALIDATE) {
        paint_validate(w, r);
        if (children)
            for (struct win *c = w->children; c; c = c->next)
                redraw(c, NULL, RDW_VALIDATE | RDW_ALLCHILDREN);
    }
    if (flags & (RDW_UPDATENOW | RDW_ERASENOW))
        update_now(w, !(flags & RDW_NOCHILDREN));
}

static BOOL WINAPI u_RedrawWindow(HWND hwnd, const RECT *r, HRGN rgn, UINT flags)
{
    struct win *w = hwnd ? win_get(hwnd) : win_desktop();
    if (!w)
        return FALSE;
    if (!hwnd) {
        for (struct win *c = w->children; c; c = c->next)
            redraw(c, NULL, flags | RDW_ALLCHILDREN);
        return TRUE;
    }
    redraw(w, rgn ? NULL : r, flags);
    return TRUE;
}
RL_EXPORT("user32.dll", "RedrawWindow", u_RedrawWindow);

static int WINAPI u_ExcludeUpdateRgn(HDC dc, HWND hwnd) { return 1; }
RL_EXPORT("user32.dll", "ExcludeUpdateRgn", u_ExcludeUpdateRgn);

static BOOL WINAPI u_LockWindowUpdate(HWND hwnd) { return TRUE; }
RL_EXPORT("user32.dll", "LockWindowUpdate", u_LockWindowUpdate);

/* ---- Window DCs ---- */

static HDC WINAPI u_GetDC(HWND hwnd)
{
    if (hwnd && !win_get(hwnd))
        return NULL;
    HDC dc = gdi_window_dc(hwnd);
    struct win *w = win_get_quiet(hwnd);
    if (w && w->is_viewport)
        win_video_update();
    return dc;
}
RL_EXPORT("user32.dll", "GetDC", u_GetDC);
RL_EXPORT("user32.dll", "GetWindowDC", u_GetDC);

static HDC WINAPI u_GetDCEx(HWND hwnd, HRGN clip, DWORD flags) { return u_GetDC(hwnd); }
RL_EXPORT("user32.dll", "GetDCEx", u_GetDCEx);

static int WINAPI u_ReleaseDC(HWND hwnd, HDC dc)
{
    return gdi_release_dc(dc);
}
RL_EXPORT("user32.dll", "ReleaseDC", u_ReleaseDC);
