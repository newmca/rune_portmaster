/* Window classes, atoms (class names, RegisterWindowMessage, properties)
 * and the built-in control classes.
 *
 * Window.dll subclasses the system controls at startup: for each of
 * LISTBOX, STATIC, EDIT, COMBOBOX, BUTTON, msctls_trackbar32 and
 * msctls_progress32 it calls GetClassInfoEx(NULL, name) inside verify()
 * (failure is fatal), asserts lpszMenuName == NULL, keeps lpfnWndProc as
 * the "super proc" and registers its own class with the same extra sizes.
 * The built-in procs below are therefore also called for windows of other
 * classes (via CallWindowProc), so they keep their state per window and
 * create it on first use. They implement the messages the game sends
 * (text, selection, item lists, check state, ranges) without drawing. */
#include "user32_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================================================================== */
/* Atoms                                                                 */
/* ==================================================================== */

#define MAX_ATOMS 4096
static WCHAR *atom_names[MAX_ATOMS];   /* index = atom - 0xC000 */
static int atom_count;

static ATOM atom_find_locked(LPCWSTR name)
{
    for (int i = 0; i < atom_count; i++)
        if (atom_names[i] && !rl_wcsicmp(atom_names[i], name))
            return (ATOM)(0xC000 + i);
    return 0;
}

ATOM win_atom_add(LPCWSTR name)
{
    if (IS_INTRESOURCE(name))
        return (ATOM)(uintptr_t)name;
    if (!*name)
        return 0;
    win_lock();
    ATOM a = atom_find_locked(name);
    if (!a && atom_count < MAX_ATOMS) {
        atom_names[atom_count] = rl_wcsdup(name);
        a = (ATOM)(0xC000 + atom_count++);
    }
    win_unlock();
    return a;
}

ATOM win_atom_find(LPCWSTR name)
{
    if (IS_INTRESOURCE(name))
        return (ATOM)(uintptr_t)name;
    win_lock();
    ATOM a = atom_find_locked(name);
    win_unlock();
    return a;
}

LPCWSTR win_atom_name(ATOM a)
{
    if (a < 0xC000 || a - 0xC000 >= atom_count)
        return NULL;
    return atom_names[a - 0xC000];
}

static UINT WINAPI u_RegisterWindowMessageW(LPCWSTR name)
{
    if (!name || IS_INTRESOURCE(name) || !*name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return win_atom_add(name);
}
RL_EXPORT("user32.dll", "RegisterWindowMessageW", u_RegisterWindowMessageW);

static UINT WINAPI u_RegisterWindowMessageA(LPCSTR name)
{
    if (!name || IS_INTRESOURCE(name) || !*name) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WCHAR *w = win_a2w_dup(name);
    UINT r = win_atom_add(w);
    free(w);
    return r;
}
RL_EXPORT("user32.dll", "RegisterWindowMessageA", u_RegisterWindowMessageA);

/* ==================================================================== */
/* Window procedure character sets                                       */
/* ==================================================================== */

#define PROC_SLOTS 1024
static struct { WNDPROC proc; int unicode; } proc_tab[PROC_SLOTS];

void winproc_set_unicode(WNDPROC proc, int unicode)
{
    if (!proc)
        return;
    win_lock();
    unsigned h = ((uintptr_t)proc >> 4) % PROC_SLOTS;
    for (int n = 0; n < PROC_SLOTS; n++, h = (h + 1) % PROC_SLOTS) {
        if (proc_tab[h].proc == proc || !proc_tab[h].proc) {
            proc_tab[h].proc = proc;
            proc_tab[h].unicode = unicode;
            break;
        }
    }
    win_unlock();
}

int winproc_is_unicode(WNDPROC proc, int dflt)
{
    int r = dflt;
    win_lock();
    unsigned h = ((uintptr_t)proc >> 4) % PROC_SLOTS;
    for (int n = 0; n < PROC_SLOTS && proc_tab[h].proc; n++, h = (h + 1) % PROC_SLOTS) {
        if (proc_tab[h].proc == proc) {
            r = proc_tab[h].unicode;
            break;
        }
    }
    win_unlock();
    return r;
}

/* ==================================================================== */
/* Classes                                                               */
/* ==================================================================== */

static struct wclass *classes;

struct wclass *class_find(LPCWSTR name, HINSTANCE hinst)
{
    if (!name)
        return NULL;
    ATOM atom = IS_INTRESOURCE(name) ? (ATOM)(uintptr_t)name : 0;
    struct wclass *any = NULL, *sys = NULL;
    win_lock();
    for (struct wclass *c = classes; c; c = c->next) {
        if (atom ? c->atom != atom : rl_wcsicmp(c->name, name))
            continue;
        if (c->system)
            sys = c;
        else if (c->hinst == hinst || !hinst)
            { any = c; break; }
        else if (!any)
            any = c;
    }
    win_unlock();
    /* Application classes first (the exact instance, then any instance,
     * as the game registers its classes with Window.dll's instance but
     * creates some windows with its own); then system classes. */
    return any ? any : sys;
}

static struct wclass *class_add(LPCWSTR name, UINT style, WNDPROC proc, int unicode, int cls_extra,
                                int wnd_extra, HINSTANCE hinst, ATOM atom)
{
    struct wclass *c = calloc(1, sizeof *c);
    c->name = rl_wcsdup(name);
    c->name_a = win_w2a_dup(name);
    c->atom = atom ? atom : win_atom_add(name);
    c->style = style;
    c->proc = proc;
    c->unicode = unicode;
    c->cls_extra = cls_extra > 0 ? cls_extra : 0;
    c->wnd_extra = wnd_extra > 0 ? wnd_extra : 0;
    c->hinst = hinst;
    if (c->cls_extra)
        c->extra = calloc(1, c->cls_extra);
    winproc_set_unicode(proc, unicode);
    win_lock();
    c->next = classes;
    classes = c;
    win_unlock();
    return c;
}

static ATOM register_class(const WNDCLASSEXW *wc, LPCWSTR menu_w, int unicode)
{
    if (!wc || !wc->lpszClassName || (wc->cbSize && wc->cbSize != sizeof(WNDCLASSEXW)) ||
        wc->cbClsExtra < 0 || wc->cbWndExtra < 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (IS_INTRESOURCE(wc->lpszClassName) && !win_atom_name((ATOM)(uintptr_t)wc->lpszClassName)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    LPCWSTR name = IS_INTRESOURCE(wc->lpszClassName) ? win_atom_name((ATOM)(uintptr_t)wc->lpszClassName)
                                                     : wc->lpszClassName;
    HINSTANCE hinst = wc->hInstance;
    if (!hinst && rl_exe_module)
        hinst = (HINSTANCE)rl_exe_module->base;
    win_lock();
    for (struct wclass *c = classes; c; c = c->next) {
        if (!c->system && !rl_wcsicmp(c->name, name) &&
            (c->hinst == hinst || ((c->style | wc->style) & CS_GLOBALCLASS))) {
            win_unlock();
            rl_set_last_error(ERROR_CLASS_ALREADY_EXISTS);
            return 0;
        }
    }
    struct wclass *c = class_add(name, wc->style, wc->lpfnWndProc, unicode, wc->cbClsExtra, wc->cbWndExtra,
                                 hinst, 0);
    c->icon = wc->hIcon;
    c->icon_sm = wc->hIconSm;
    c->cursor = wc->hCursor;
    c->background = wc->hbrBackground;
    if (menu_w)
        c->menu_name = IS_INTRESOURCE(menu_w) ? (WCHAR *)menu_w : rl_wcsdup(menu_w);
    c->menu_name_a = win_w2a_dup(c->menu_name);
    win_unlock();
    TRACE("RegisterClass %s atom %04x proc %p%s", c->name_a, c->atom, (void *)c->proc, unicode ? "" : " (A)");
    return c->atom;
}

static ATOM WINAPI u_RegisterClassExW(const WNDCLASSEXW *wc)
{
    return register_class(wc, wc ? wc->lpszMenuName : NULL, 1);
}
RL_EXPORT("user32.dll", "RegisterClassExW", u_RegisterClassExW);

static ATOM WINAPI u_RegisterClassExA(const WNDCLASSEXA *wc)
{
    if (!wc || !wc->lpszClassName) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WNDCLASSEXW w;
    memcpy(&w, wc, sizeof w);
    w.lpszClassName = win_a2w_dup(wc->lpszClassName);
    WCHAR *menu = win_a2w_dup(wc->lpszMenuName);
    w.lpszMenuName = menu;
    ATOM a = register_class(&w, menu, 0);
    if (!IS_INTRESOURCE(w.lpszClassName))
        free((void *)w.lpszClassName);
    if (!IS_INTRESOURCE(menu))
        free(menu);
    return a;
}
RL_EXPORT("user32.dll", "RegisterClassExA", u_RegisterClassExA);

static ATOM WINAPI u_RegisterClassW(const WNDCLASSW *wc)
{
    if (!wc) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WNDCLASSEXW w = { sizeof w, wc->style, wc->lpfnWndProc, wc->cbClsExtra, wc->cbWndExtra, wc->hInstance,
                      wc->hIcon, wc->hCursor, wc->hbrBackground, wc->lpszMenuName, wc->lpszClassName, NULL };
    return register_class(&w, wc->lpszMenuName, 1);
}
RL_EXPORT("user32.dll", "RegisterClassW", u_RegisterClassW);

static ATOM WINAPI u_RegisterClassA(const WNDCLASSA *wc)
{
    if (!wc) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WNDCLASSEXA w = { sizeof w, wc->style, wc->lpfnWndProc, wc->cbClsExtra, wc->cbWndExtra, wc->hInstance,
                      wc->hIcon, wc->hCursor, wc->hbrBackground, wc->lpszMenuName, wc->lpszClassName, NULL };
    return u_RegisterClassExA(&w);
}
RL_EXPORT("user32.dll", "RegisterClassA", u_RegisterClassA);

static BOOL unregister_class(LPCWSTR name, HINSTANCE hinst)
{
    win_lock();
    struct wclass **pp = &classes;
    for (; *pp; pp = &(*pp)->next) {
        struct wclass *c = *pp;
        if (c->system || !win_name_eq(IS_INTRESOURCE(name) ? (LPCWSTR)(uintptr_t)c->atom : c->name, name))
            continue;
        if (hinst && c->hinst != hinst)
            continue;
        if (c->windows) {
            win_unlock();
            rl_set_last_error(ERROR_CLASS_HAS_WINDOWS);
            return FALSE;
        }
        *pp = c->next;
        win_unlock();
        /* Keep the struct: GetClassInfo results may still point into it. */
        return TRUE;
    }
    win_unlock();
    rl_set_last_error(ERROR_CLASS_DOES_NOT_EXIST);
    return FALSE;
}

static BOOL WINAPI u_UnregisterClassW(LPCWSTR name, HINSTANCE hinst)
{
    return unregister_class(name, hinst);
}
RL_EXPORT("user32.dll", "UnregisterClassW", u_UnregisterClassW);

static BOOL WINAPI u_UnregisterClassA(LPCSTR name, HINSTANCE hinst)
{
    WCHAR *w = win_a2w_dup(name);
    BOOL r = unregister_class(w, hinst);
    if (!IS_INTRESOURCE(w))
        free(w);
    return r;
}
RL_EXPORT("user32.dll", "UnregisterClassA", u_UnregisterClassA);

static struct wclass *class_for_info(HINSTANCE hinst, LPCWSTR name)
{
    struct wclass *c = class_find(name, hinst);
    if (!c)
        rl_set_last_error(ERROR_CLASS_DOES_NOT_EXIST);
    return c;
}

static BOOL WINAPI u_GetClassInfoExW(HINSTANCE hinst, LPCWSTR name, WNDCLASSEXW *wc)
{
    struct wclass *c = class_for_info(hinst, name);
    if (!c || !wc)
        return FALSE;
    wc->style = c->style;
    wc->lpfnWndProc = c->proc;
    wc->cbClsExtra = c->cls_extra;
    wc->cbWndExtra = c->wnd_extra;
    wc->hInstance = c->system ? NULL : c->hinst;
    wc->hIcon = c->icon;
    wc->hCursor = c->cursor;
    wc->hbrBackground = c->background;
    wc->lpszMenuName = c->menu_name;
    wc->lpszClassName = name;
    wc->hIconSm = c->icon_sm;
    return c->atom;
}
RL_EXPORT("user32.dll", "GetClassInfoExW", u_GetClassInfoExW);

static BOOL WINAPI u_GetClassInfoExA(HINSTANCE hinst, LPCSTR name, WNDCLASSEXA *wc)
{
    WCHAR *w = win_a2w_dup(name);
    struct wclass *c = class_for_info(hinst, w);
    if (!IS_INTRESOURCE(w))
        free(w);
    if (!c || !wc)
        return FALSE;
    wc->style = c->style;
    wc->lpfnWndProc = c->proc;
    wc->cbClsExtra = c->cls_extra;
    wc->cbWndExtra = c->wnd_extra;
    wc->hInstance = c->system ? NULL : c->hinst;
    wc->hIcon = c->icon;
    wc->hCursor = c->cursor;
    wc->hbrBackground = c->background;
    wc->lpszMenuName = c->menu_name_a;
    wc->lpszClassName = name;
    wc->hIconSm = c->icon_sm;
    return c->atom;
}
RL_EXPORT("user32.dll", "GetClassInfoExA", u_GetClassInfoExA);

static BOOL WINAPI u_GetClassInfoW(HINSTANCE hinst, LPCWSTR name, WNDCLASSW *wc)
{
    WNDCLASSEXW ex;
    BOOL r = u_GetClassInfoExW(hinst, name, &ex);
    if (r && wc)
        memcpy(wc, &ex.style, sizeof *wc);
    return r;
}
RL_EXPORT("user32.dll", "GetClassInfoW", u_GetClassInfoW);

static BOOL WINAPI u_GetClassInfoA(HINSTANCE hinst, LPCSTR name, WNDCLASSA *wc)
{
    WNDCLASSEXA ex;
    BOOL r = u_GetClassInfoExA(hinst, name, &ex);
    if (r && wc)
        memcpy(wc, &ex.style, sizeof *wc);
    return r;
}
RL_EXPORT("user32.dll", "GetClassInfoA", u_GetClassInfoA);

static int class_name_copy(struct wclass *c, void *buf, int count, int unicode)
{
    if (count <= 0) {
        rl_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    if (unicode) {
        rl_wcsncpy_z(buf, c->name, (size_t)count);
        return (int)rl_wcslen(buf);
    }
    snprintf(buf, (size_t)count, "%s", c->name_a);
    return (int)strlen(buf);
}

static int WINAPI u_GetClassNameW(HWND hwnd, LPWSTR buf, int count)
{
    struct win *w = win_get(hwnd);
    return w ? class_name_copy(w->cls, buf, count, 1) : 0;
}
RL_EXPORT("user32.dll", "GetClassNameW", u_GetClassNameW);

static int WINAPI u_GetClassNameA(HWND hwnd, LPSTR buf, int count)
{
    struct win *w = win_get(hwnd);
    return w ? class_name_copy(w->cls, buf, count, 0) : 0;
}
RL_EXPORT("user32.dll", "GetClassNameA", u_GetClassNameA);

static DWORD get_class_long(HWND hwnd, int index, int unicode)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return 0;
    struct wclass *c = w->cls;
    if (index >= 0) {
        if (index + 4 > c->cls_extra) {
            rl_set_last_error(ERROR_INVALID_INDEX);
            return 0;
        }
        DWORD v;
        memcpy(&v, c->extra + index, 4);
        return v;
    }
    switch (index) {
    case GCL_MENUNAME: return (DWORD)(uintptr_t)(unicode ? (void *)c->menu_name : (void *)c->menu_name_a);
    case GCL_HBRBACKGROUND: return (DWORD)(uintptr_t)c->background;
    case GCL_HCURSOR: return (DWORD)(uintptr_t)c->cursor;
    case GCL_HICON: return (DWORD)(uintptr_t)c->icon;
    case GCL_HICONSM: return (DWORD)(uintptr_t)c->icon_sm;
    case GCL_HMODULE: return (DWORD)(uintptr_t)c->hinst;
    case GCL_CBWNDEXTRA: return (DWORD)c->wnd_extra;
    case GCL_CBCLSEXTRA: return (DWORD)c->cls_extra;
    case GCL_WNDPROC: return (DWORD)(uintptr_t)c->proc;
    case GCL_STYLE: return c->style;
    case GCW_ATOM: return c->atom;
    }
    rl_set_last_error(ERROR_INVALID_INDEX);
    return 0;
}

static DWORD set_class_long(HWND hwnd, int index, LONG value, int unicode)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return 0;
    struct wclass *c = w->cls;
    DWORD old = get_class_long(hwnd, index, unicode);
    rl_set_last_error(ERROR_SUCCESS);
    if (index >= 0) {
        if (index + 4 > c->cls_extra) {
            rl_set_last_error(ERROR_INVALID_INDEX);
            return 0;
        }
        memcpy(c->extra + index, &value, 4);
        return old;
    }
    switch (index) {
    case GCL_HBRBACKGROUND: c->background = (HBRUSH)(uintptr_t)value; break;
    case GCL_HCURSOR: c->cursor = (HCURSOR)(uintptr_t)value; break;
    case GCL_HICON: c->icon = (HICON)(uintptr_t)value; break;
    case GCL_HICONSM: c->icon_sm = (HICON)(uintptr_t)value; break;
    case GCL_STYLE: c->style = (UINT)value; break;
    case GCL_WNDPROC:
        c->proc = (WNDPROC)(uintptr_t)value;
        c->unicode = unicode;
        winproc_set_unicode(c->proc, unicode);
        break;
    default:
        FIXME("SetClassLong index %d", index);
        break;
    }
    return old;
}

static DWORD WINAPI u_GetClassLongW(HWND h, int i) { return get_class_long(h, i, 1); }
static DWORD WINAPI u_GetClassLongA(HWND h, int i) { return get_class_long(h, i, 0); }
static DWORD WINAPI u_SetClassLongW(HWND h, int i, LONG v) { return set_class_long(h, i, v, 1); }
static DWORD WINAPI u_SetClassLongA(HWND h, int i, LONG v) { return set_class_long(h, i, v, 0); }
RL_EXPORT("user32.dll", "GetClassLongW", u_GetClassLongW);
RL_EXPORT("user32.dll", "GetClassLongA", u_GetClassLongA);
RL_EXPORT("user32.dll", "SetClassLongW", u_SetClassLongW);
RL_EXPORT("user32.dll", "SetClassLongA", u_SetClassLongA);
RL_EXPORT("user32.dll", "GetClassLongPtrW", u_GetClassLongW);
RL_EXPORT("user32.dll", "GetClassLongPtrA", u_GetClassLongA);

/* ==================================================================== */
/* Built-in controls                                                     */
/* ==================================================================== */

enum { CTL_NONE, CTL_BUTTON, CTL_EDIT, CTL_STATIC, CTL_LIST, CTL_COMBO, CTL_RANGE };

struct ctl_item { WCHAR *text; ULONG_PTR data; int sel; };
struct ctl {
    int kind;
    /* button */
    int check, state;
    HANDLE image;
    /* edit */
    int sel_start, sel_end, modified, limit;
    /* list / combo */
    struct ctl_item *items;
    int count, cap, cur, top, item_height, dropped;
    /* trackbar / progress */
    int pos, min, max, step;
};

static void ctl_free(struct win *w)
{
    struct ctl *c = w->ctl;
    if (!c)
        return;
    for (int i = 0; i < c->count; i++)
        free(c->items[i].text);
    free(c->items);
    free(c);
    w->ctl = NULL;
}

static struct ctl *ctl_get(HWND hwnd, struct win **pw, int kind)
{
    struct win *w = win_get_quiet(hwnd);
    if (pw)
        *pw = w;
    if (!w)
        return NULL;
    struct ctl *c = w->ctl;
    if (c && c->kind != kind) {
        ctl_free(w);
        c = NULL;
    }
    if (!c) {
        c = calloc(1, sizeof *c);
        c->kind = kind;
        c->cur = -1;
        c->limit = 30000;
        c->max = 100;
        c->step = 10;
        c->item_height = GDI_CHAR_H;
        w->ctl = c;
        w->ctl_free = ctl_free;
    }
    return c;
}

static LRESULT notify_parent(struct win *w, WORD code)
{
    if (!w || !w->parent)
        return 0;
    return win_send(w->parent->hwnd, WM_COMMAND, MAKEWPARAM((WORD)w->id, code), (LPARAM)w->hwnd, 1);
}

static LRESULT CALLBACK button_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w;
    struct ctl *c = ctl_get(hwnd, &w, CTL_BUTTON);
    if (!c)
        return 0;
    switch (msg) {
    case BM_GETCHECK: return c->check;
    case BM_SETCHECK: c->check = (int)wp; return 0;
    case BM_GETSTATE: return c->check | c->state;
    case BM_SETSTATE: c->state = wp ? 4 : 0; return 0;
    case BM_SETSTYLE:
        w->style = (w->style & ~0xffffu) | (WORD)wp;
        return 0;
    case BM_CLICK: {
        DWORD type = w->style & BS_TYPEMASK;
        if (type == BS_AUTOCHECKBOX)
            c->check = !c->check;
        else if (type == BS_AUTO3STATE)
            c->check = (c->check + 1) % 3;
        else if (type == BS_AUTORADIOBUTTON)
            c->check = 1;
        notify_parent(w, 0 /* BN_CLICKED */);
        return 0;
    }
    case BM_GETIMAGE: return (LRESULT)c->image;
    case BM_SETIMAGE: {
        HANDLE old = c->image;
        c->image = (HANDLE)lp;
        return (LRESULT)old;
    }
    case WM_GETDLGCODE: return 0x2000; /* DLGC_BUTTON */
    case WM_SETFONT: w->font = (HFONT)wp; return 0;
    case WM_GETFONT: return (LRESULT)w->font;
    }
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

static LRESULT CALLBACK static_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w;
    struct ctl *c = ctl_get(hwnd, &w, CTL_STATIC);
    if (!c)
        return 0;
    switch (msg) {
    case STM_GETIMAGE: case STM_GETICON: return (LRESULT)c->image;
    case STM_SETIMAGE: case STM_SETICON: {
        HANDLE old = c->image;
        c->image = (HANDLE)(msg == STM_SETICON ? wp : (WPARAM)lp);
        return (LRESULT)old;
    }
    case WM_NCHITTEST: return -1; /* HTTRANSPARENT */
    case WM_SETFONT: w->font = (HFONT)wp; return 0;
    case WM_GETFONT: return (LRESULT)w->font;
    }
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

/* ---- Edit ---- */

static int edit_len(struct win *w) { return w->text ? (int)rl_wcslen(w->text) : 0; }

static void edit_clamp_sel(struct win *w, struct ctl *c)
{
    int n = edit_len(w);
    if (c->sel_start < 0 || c->sel_start > n) c->sel_start = n;
    if (c->sel_end < 0 || c->sel_end > n) c->sel_end = n;
}

/* Start offset of a line; lines end at '\n' (CR LF in multi-line text). */
static int edit_line_start(struct win *w, int line)
{
    const WCHAR *t = w->text ? w->text : (const WCHAR *)u"";
    int i = 0;
    while (line > 0 && t[i]) {
        if (t[i] == '\n')
            line--;
        i++;
    }
    return line > 0 ? -1 : i;
}

static int edit_line_of(struct win *w, int pos)
{
    const WCHAR *t = w->text ? w->text : (const WCHAR *)u"";
    int line = 0;
    for (int i = 0; i < pos && t[i]; i++)
        line += t[i] == '\n';
    return line;
}

static int edit_line_length(struct win *w, int start)
{
    const WCHAR *t = w->text ? w->text : (const WCHAR *)u"";
    int n = 0;
    while (t[start + n] && t[start + n] != '\r' && t[start + n] != '\n')
        n++;
    return n;
}

static void edit_replace(struct win *w, struct ctl *c, LPCWSTR ins)
{
    edit_clamp_sel(w, c);
    int a = c->sel_start < c->sel_end ? c->sel_start : c->sel_end;
    int b = c->sel_start < c->sel_end ? c->sel_end : c->sel_start;
    int n = edit_len(w), m = ins ? (int)rl_wcslen(ins) : 0;
    if (n - (b - a) + m > c->limit)
        m = c->limit - (n - (b - a));
    if (m < 0)
        m = 0;
    WCHAR *t = malloc((size_t)(n - (b - a) + m + 1) * sizeof(WCHAR));
    if (a)
        memcpy(t, w->text, (size_t)a * sizeof(WCHAR));
    if (m)
        memcpy(t + a, ins, (size_t)m * sizeof(WCHAR));
    if (n - b)
        memcpy(t + a + m, w->text + b, (size_t)(n - b) * sizeof(WCHAR));
    t[n - (b - a) + m] = 0;
    free(w->text);
    w->text = t;
    c->sel_start = c->sel_end = a + m;
    c->modified = 1;
}

static LRESULT CALLBACK edit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w;
    struct ctl *c = ctl_get(hwnd, &w, CTL_EDIT);
    if (!c)
        return 0;
    switch (msg) {
    case EM_GETSEL:
        edit_clamp_sel(w, c);
        if (wp) *(DWORD *)wp = (DWORD)c->sel_start;
        if (lp) *(DWORD *)lp = (DWORD)c->sel_end;
        return MAKELONG(c->sel_start > 0xffff ? 0xffff : c->sel_start, c->sel_end > 0xffff ? 0xffff : c->sel_end);
    case EM_SETSEL: {
        int n = edit_len(w), a = (int)wp, b = (int)lp;
        if (a < 0) { c->sel_start = c->sel_end = c->sel_end < 0 ? n : c->sel_end; return 0; }
        c->sel_start = a > n ? n : a;
        c->sel_end = b < 0 || b > n ? n : b;
        return 0;
    }
    case EM_REPLACESEL:
        edit_replace(w, c, (LPCWSTR)lp);
        return 0;
    case EM_GETLINECOUNT:
        return edit_line_of(w, edit_len(w)) + 1;
    case EM_LINEINDEX: {
        int line = (int)wp;
        if (line < 0)
            line = edit_line_of(w, c->sel_end);
        return edit_line_start(w, line);
    }
    case EM_LINEFROMCHAR:
        return edit_line_of(w, (int)wp < 0 ? c->sel_end : (int)wp);
    case EM_LINELENGTH: {
        int pos = (int)wp < 0 ? c->sel_end : (int)wp;
        return edit_line_length(w, edit_line_start(w, edit_line_of(w, pos)));
    }
    case EM_GETLINE: {
        int start = edit_line_start(w, (int)wp);
        if (start < 0 || !lp)
            return 0;
        WORD max = *(WORD *)lp;
        int n = edit_line_length(w, start);
        if (n > max)
            n = max;
        memcpy((WCHAR *)lp, w->text + start, (size_t)n * sizeof(WCHAR));
        return n;
    }
    case EM_LIMITTEXT: c->limit = wp ? (int)wp : 0x7ffffffe; return 0;
    case EM_GETLIMITTEXT: return c->limit;
    case EM_GETMODIFY: return c->modified;
    case EM_SETMODIFY: c->modified = (int)wp; return 0;
    case EM_SETREADONLY:
        if (wp) w->style |= ES_READONLY; else w->style &= ~ES_READONLY;
        return TRUE;
    case EM_SCROLLCARET: return TRUE;
    case EM_LINESCROLL: return TRUE;
    case EM_SCROLL: return 0;
    case WM_SETTEXT: {
        LRESULT r = win_def_proc(hwnd, msg, wp, lp, 1);
        c->sel_start = c->sel_end = 0;
        c->modified = 0;
        return r;
    }
    case WM_CHAR:
        if (w->style & ES_READONLY)
            return 0;
        if (wp == 8) {
            edit_clamp_sel(w, c);
            if (c->sel_start == c->sel_end && c->sel_start > 0)
                c->sel_start--;
            edit_replace(w, c, (LPCWSTR)u"");
        } else if (wp >= 32 || wp == '\t') {
            WCHAR s[2] = { (WCHAR)wp, 0 };
            edit_replace(w, c, s);
        }
        notify_parent(w, 0x300 /* EN_CHANGE */);
        return 0;
    case WM_GETDLGCODE: return 0x81; /* DLGC_WANTARROWS | DLGC_HASSETSEL */
    case WM_SETFONT: w->font = (HFONT)wp; return 0;
    case WM_GETFONT: return (LRESULT)w->font;
    case WM_CUT: case WM_COPY: case WM_PASTE: case WM_CLEAR: case WM_UNDO:
        return 0;
    }
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

/* ---- List box and combo box ---- */

static int list_has_strings(struct win *w, int combo)
{
    /* Owner-draw lists without HASSTRINGS store only item data. */
    DWORD od = combo ? 0x30 : 0x30, hs = combo ? 0x200 : 0x40;
    return !(w->style & od) || (w->style & hs);
}

static int list_insert(struct win *w, struct ctl *c, int at, LPARAM lp, int combo, int sorted)
{
    if (c->count == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 16;
        c->items = realloc(c->items, (size_t)c->cap * sizeof *c->items);
    }
    struct ctl_item it = { NULL, 0, 0 };
    if (list_has_strings(w, combo))
        it.text = rl_wcsdup(lp ? (LPCWSTR)lp : (LPCWSTR)u"");
    else
        it.data = (ULONG_PTR)lp;
    if (sorted && it.text) {
        at = 0;
        while (at < c->count && c->items[at].text && rl_wcsicmp(c->items[at].text, it.text) <= 0)
            at++;
    } else if (at < 0 || at > c->count) {
        at = c->count;
    }
    memmove(&c->items[at + 1], &c->items[at], (size_t)(c->count - at) * sizeof *c->items);
    c->items[at] = it;
    c->count++;
    if (c->cur >= at)
        c->cur++;
    return at;
}

static int prefix_ieq(const WCHAR *t, const WCHAR *prefix)
{
    for (; *prefix; t++, prefix++)
        if (!*t || rl_towupper(*t) != rl_towupper(*prefix))
            return 0;
    return 1;
}

/* LB_FINDSTRING searches from the item after start and wraps around. */
static int list_find(struct ctl *c, int start, LPCWSTR s, int exact)
{
    if (!s)
        return LB_ERR;
    for (int k = 0; k < c->count; k++) {
        int i = start < 0 ? k : (start + 1 + k) % c->count;
        const WCHAR *t = c->items[i].text;
        if (t && (exact ? !rl_wcsicmp(t, s) : prefix_ieq(t, s)))
            return i;
    }
    return LB_ERR;
}

static void combo_sync_text(struct win *w, struct ctl *c)
{
    LPCWSTR t = c->cur >= 0 && c->cur < c->count && c->items[c->cur].text ? c->items[c->cur].text : (LPCWSTR)u"";
    win_set_text(w, t);
}

static LRESULT list_common(HWND hwnd, struct win *w, struct ctl *c, UINT msg, WPARAM wp, LPARAM lp, int combo)
{
    /* Combo messages are the list messages with other numbers; map them. */
    int sorted = (w->style & (combo ? CBS_SORT : LBS_SORT)) != 0;
    switch (msg) {
    case LB_ADDSTRING:
        return list_insert(w, c, -1, lp, combo, sorted);
    case LB_INSERTSTRING:
        return list_insert(w, c, (int)wp, lp, combo, 0);
    case LB_DELETESTRING: {
        int i = (int)wp;
        if (i < 0 || i >= c->count)
            return LB_ERR;
        free(c->items[i].text);
        memmove(&c->items[i], &c->items[i + 1], (size_t)(c->count - i - 1) * sizeof *c->items);
        c->count--;
        if (c->cur == i)
            c->cur = -1;
        else if (c->cur > i)
            c->cur--;
        return c->count;
    }
    case LB_RESETCONTENT:
        for (int i = 0; i < c->count; i++)
            free(c->items[i].text);
        c->count = 0;
        c->cur = -1;
        if (combo)
            win_set_text(w, (LPCWSTR)u"");
        return 0;
    case LB_GETCOUNT:
        return c->count;
    case LB_GETCURSEL:
        return c->cur;
    case LB_SETCURSEL:
        if ((int)wp < 0 || (int)wp >= c->count) {
            c->cur = -1;
            if (combo)
                combo_sync_text(w, c);
            return (int)wp == -1 && !combo ? 0 : LB_ERR;
        }
        c->cur = (int)wp;
        if (combo)
            combo_sync_text(w, c);
        return c->cur;
    case LB_SETSEL:
        if ((int)lp == -1) {
            for (int i = 0; i < c->count; i++)
                c->items[i].sel = (int)wp;
        } else if ((int)lp >= 0 && (int)lp < c->count) {
            c->items[lp].sel = (int)wp;
        } else {
            return LB_ERR;
        }
        return 0;
    case LB_GETSEL:
        return (int)wp >= 0 && (int)wp < c->count ? (c->items[wp].sel || (int)wp == c->cur) : LB_ERR;
    case LB_GETSELCOUNT: {
        int n = 0;
        for (int i = 0; i < c->count; i++)
            n += c->items[i].sel;
        return n;
    }
    case LB_GETTEXT:
        if ((int)wp < 0 || (int)wp >= c->count)
            return LB_ERR;
        if (!c->items[wp].text) {
            if (lp) *(ULONG_PTR *)lp = c->items[wp].data;
            return 4;
        }
        if (lp)
            rl_wcscpy((WCHAR *)lp, c->items[wp].text);
        return (LRESULT)rl_wcslen(c->items[wp].text);
    case LB_GETTEXTLEN:
        if ((int)wp < 0 || (int)wp >= c->count)
            return LB_ERR;
        return c->items[wp].text ? (LRESULT)rl_wcslen(c->items[wp].text) : 4;
    case LB_GETITEMDATA:
        if ((int)wp < 0 || (int)wp >= c->count)
            return LB_ERR;
        return (LRESULT)c->items[wp].data;
    case LB_SETITEMDATA:
        if ((int)wp < 0 || (int)wp >= c->count)
            return LB_ERR;
        c->items[wp].data = (ULONG_PTR)lp;
        return TRUE;
    case LB_FINDSTRING:
        return list_find(c, (int)wp, (LPCWSTR)lp, 0);
    case LB_FINDSTRINGEXACT:
        return list_find(c, (int)wp, (LPCWSTR)lp, 1);
    case LB_SELECTSTRING: {
        int i = list_find(c, (int)wp, (LPCWSTR)lp, 0);
        if (i >= 0) {
            c->cur = i;
            if (combo)
                combo_sync_text(w, c);
        }
        return i;
    }
    case LB_GETTOPINDEX: return c->top;
    case LB_SETTOPINDEX: c->top = (int)wp; return 0;
    case LB_GETCARETINDEX: return c->cur < 0 ? 0 : c->cur;
    case LB_SETCARETINDEX: return 0;
    case LB_GETITEMHEIGHT: return c->item_height;
    case LB_SETITEMHEIGHT: c->item_height = LOWORD(lp); return 0;
    case LB_GETITEMRECT:
        if ((int)wp < 0 || (int)wp >= c->count || !lp)
            return LB_ERR;
        {
            RECT *r = (RECT *)lp;
            int cx, cy;
            win_client_size(w, &cx, &cy);
            r->left = 0;
            r->right = cx;
            r->top = ((int)wp - c->top) * c->item_height;
            r->bottom = r->top + c->item_height;
        }
        return 1;
    case LB_ITEMFROMPOINT: {
        int i = c->top + (SHORT)HIWORD(lp) / (c->item_height ? c->item_height : 1);
        return i >= 0 && i < c->count ? i : MAKELONG(c->count, 1);
    }
    case LB_GETSELITEMS: {
        int n = 0;
        for (int i = 0; i < c->count && n < (int)wp; i++)
            if (c->items[i].sel)
                ((int *)lp)[n++] = i;
        return n;
    }
    case WM_SETFONT: w->font = (HFONT)wp; return 0;
    case WM_GETFONT: return (LRESULT)w->font;
    case WM_GETDLGCODE: return 1; /* DLGC_WANTARROWS */
    }
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

static LRESULT CALLBACK listbox_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w;
    struct ctl *c = ctl_get(hwnd, &w, CTL_LIST);
    if (!c)
        return 0;
    return list_common(hwnd, w, c, msg, wp, lp, 0);
}

static LRESULT CALLBACK combo_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w;
    struct ctl *c = ctl_get(hwnd, &w, CTL_COMBO);
    if (!c)
        return 0;
    switch (msg) {
    case CB_ADDSTRING: msg = LB_ADDSTRING; break;
    case CB_DELETESTRING: msg = LB_DELETESTRING; break;
    case CB_GETCOUNT: msg = LB_GETCOUNT; break;
    case CB_GETCURSEL: msg = LB_GETCURSEL; break;
    case CB_GETLBTEXT: msg = LB_GETTEXT; break;
    case CB_GETLBTEXTLEN: msg = LB_GETTEXTLEN; break;
    case CB_INSERTSTRING: msg = LB_INSERTSTRING; break;
    case CB_RESETCONTENT: msg = LB_RESETCONTENT; break;
    case CB_FINDSTRING: msg = LB_FINDSTRING; break;
    case CB_FINDSTRINGEXACT: msg = LB_FINDSTRINGEXACT; break;
    case CB_SELECTSTRING: msg = LB_SELECTSTRING; break;
    case CB_SETCURSEL: msg = LB_SETCURSEL; break;
    case CB_GETITEMDATA: msg = LB_GETITEMDATA; break;
    case CB_SETITEMDATA: msg = LB_SETITEMDATA; break;
    case CB_GETITEMHEIGHT: msg = LB_GETITEMHEIGHT; break;
    case CB_SETITEMHEIGHT: msg = LB_SETITEMHEIGHT; break;
    case CB_SHOWDROPDOWN: c->dropped = (int)wp; return TRUE;
    case CB_GETDROPPEDSTATE: return c->dropped;
    case CB_LIMITTEXT: return TRUE;
    case CB_GETEDITSEL: return 0;
    case CB_SETEDITSEL: return TRUE;
    /* The list box numbers mean something else for combo boxes. */
    case LB_ADDSTRING: case LB_INSERTSTRING: case LB_DELETESTRING: case LB_RESETCONTENT:
    case LB_SETCURSEL: case LB_GETCURSEL: case LB_GETTEXT: case LB_GETTEXTLEN: case LB_GETCOUNT:
    case LB_FINDSTRING: case LB_SELECTSTRING: case LB_GETITEMDATA: case LB_SETITEMDATA:
        return win_def_proc(hwnd, msg, wp, lp, 1);
    default:
        if (msg >= WM_USER)
            return win_def_proc(hwnd, msg, wp, lp, 1);
        break;
    }
    return list_common(hwnd, w, c, msg, wp, lp, 1);
}

/* ---- Trackbar and progress bar (comctl32) ---- */

static LRESULT CALLBACK trackbar_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w;
    struct ctl *c = ctl_get(hwnd, &w, CTL_RANGE);
    if (!c)
        return 0;
    switch (msg) {
    case TBM_GETPOS: return c->pos;
    case TBM_GETRANGEMIN: return c->min;
    case TBM_GETRANGEMAX: return c->max;
    case TBM_SETPOS:
        c->pos = (int)lp < c->min ? c->min : (int)lp > c->max ? c->max : (int)lp;
        return 0;
    case TBM_SETRANGE: c->min = (SHORT)LOWORD(lp); c->max = (SHORT)HIWORD(lp); return 0;
    case TBM_SETRANGEMIN: c->min = (int)lp; return 0;
    case TBM_SETRANGEMAX: c->max = (int)lp; return 0;
    case TBM_SETTICFREQ: return 0;
    }
    if (msg > WM_USER && msg < WM_USER + 64)
        return 0;
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

static LRESULT CALLBACK progress_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w;
    struct ctl *c = ctl_get(hwnd, &w, CTL_RANGE);
    if (!c)
        return 0;
    int old = c->pos;
    switch (msg) {
    case PBM_SETRANGE: {
        LRESULT r = MAKELONG(c->min, c->max);
        c->min = LOWORD(lp);
        c->max = HIWORD(lp);
        return r;
    }
    case PBM_SETRANGE32: {
        LRESULT r = MAKELONG(c->min, c->max);
        c->min = (int)wp;
        c->max = (int)lp;
        return r;
    }
    case PBM_SETPOS: c->pos = (int)wp; return old;
    case PBM_DELTAPOS: c->pos += (int)wp; return old;
    case PBM_SETSTEP: { int s = c->step; c->step = (int)wp; return s; }
    case PBM_STEPIT:
        c->pos += c->step;
        if (c->pos > c->max)
            c->pos = c->min + (c->pos - c->max);
        return old;
    case PBM_GETPOS: return c->pos;
    case PBM_GETRANGE:
        if (lp) { ((int *)lp)[0] = c->min; ((int *)lp)[1] = c->max; }
        return wp ? c->min : c->max;
    }
    if (msg > WM_USER && msg < WM_USER + 64)
        return 0;
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

/* Other common controls only keep their text. */
static LRESULT CALLBACK generic_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg >= WM_USER && msg < 0x8000)
        return 0;
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

static LRESULT CALLBACK desktop_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

static const WNDPROC builtin_procs[] = {
    button_proc, static_proc, edit_proc, listbox_proc, combo_proc, trackbar_proc,
    progress_proc, generic_proc, desktop_proc, dlg_default_proc,
};

int class_is_builtin_proc(WNDPROC proc)
{
    for (size_t i = 0; i < sizeof builtin_procs / sizeof builtin_procs[0]; i++)
        if (builtin_procs[i] == proc)
            return 1;
    return 0;
}

void class_init(void)
{
    static int done;
    if (done)
        return;
    done = 1;
    struct { const WCHAR *name; WNDPROC proc; ATOM atom; int extra; UINT style; } sys[] = {
        { (const WCHAR *)u"Button", button_proc, 0x0080, 0, CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW | 0x80 /* CS_PARENTDC */ },
        { (const WCHAR *)u"Edit", edit_proc, 0x0081, 6, CS_DBLCLKS | 0x80 },
        { (const WCHAR *)u"Static", static_proc, 0x0082, 6, CS_DBLCLKS | 0x80 },
        { (const WCHAR *)u"ListBox", listbox_proc, 0x0083, 0, CS_DBLCLKS },
        { (const WCHAR *)u"ScrollBar", generic_proc, 0x0084, 0, CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW | 0x80 },
        { (const WCHAR *)u"ComboBox", combo_proc, 0x0085, 0, CS_DBLCLKS | 0x80 | CS_HREDRAW | CS_VREDRAW },
        { (const WCHAR *)u"#32769", desktop_proc, 0x8001, 0, CS_DBLCLKS },
        { (const WCHAR *)u"#32770", dlg_default_proc, DIALOG_CLASS_ATOM, DLGWINDOWEXTRA, 0x0800 /* CS_SAVEBITS */ | CS_DBLCLKS },
        { (const WCHAR *)u"ComboLBox", listbox_proc, 0, 0, CS_DBLCLKS | 0x800 },
        { (const WCHAR *)u"MDIClient", generic_proc, 0, 0, 0 },
        { (const WCHAR *)u"msctls_trackbar32", trackbar_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"msctls_progress32", progress_proc, 0, 0, CS_GLOBALCLASS | CS_HREDRAW | CS_VREDRAW },
        { (const WCHAR *)u"msctls_updown32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"msctls_statusbar32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"SysTabControl32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"SysListView32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"SysTreeView32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"SysHeader32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"ToolbarWindow32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"tooltips_class32", generic_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"RICHEDIT", edit_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"RichEdit20W", edit_proc, 0, 0, CS_GLOBALCLASS },
        { (const WCHAR *)u"RichEdit20A", edit_proc, 0, 0, CS_GLOBALCLASS },
    };
    for (size_t i = 0; i < sizeof sys / sizeof sys[0]; i++) {
        struct wclass *c = class_add(sys[i].name, sys[i].style, sys[i].proc, 1, 0, sys[i].extra, NULL,
                                     sys[i].atom);
        c->system = 1;
        c->cursor = NULL;
    }
}
