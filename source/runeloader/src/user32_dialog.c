/* user32 dialogs: dialog templates (DLGTEMPLATE and DLGTEMPLATEEX),
 * DialogBoxParam, CreateDialogParam, the dialog class procedure
 * (DefDlgProc), dialog item helpers, and MessageBox.
 *
 * Nothing is shown and nobody can click, so a modal dialog runs its
 * creation (WM_SETFONT, controls, WM_INITDIALOG) and is then closed: the
 * result is what the dialog procedure passed to EndDialog during
 * WM_INITDIALOG, else IDCANCEL (RL_DIALOG_RESULT=<n> overrides). The
 * dialogs the game opens at startup are Engine.dll's WConfigWizard pages
 * (-safe, -changevideo, or "recovery mode" after a crash), shown through
 * WDialog::DoModal: a result of 0 makes the launcher quit and anything
 * else continues with the current settings, so IDCANCEL starts the game
 * normally. (Unlike UT there is no first-run wizard: Engine.dll only
 * raises [FirstRun] FirstRun to 111, so the shipped FirstRun=110 opens no
 * dialog.) Message boxes are logged with their full text and answered
 * like a user who accepts (IDOK/IDYES), except that retry/cancel boxes
 * get IDCANCEL so retry loops end (RL_MSGBOX_RESULT=<n> overrides). */
#include "user32_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================================================================== */
/* Templates                                                             */
/* ==================================================================== */

struct dlg_item {
    DWORD style, exstyle, id;
    short x, y, cx, cy;
    LPCWSTR cls, text;   /* strings, or IS_INTRESOURCE ordinals */
    const void *data;
};

struct dlg_tmpl {
    DWORD style, exstyle;
    int count;
    short x, y, cx, cy;
    LPCWSTR menu, cls, title, font;
    WORD point;
    WORD weight;
    BYTE italic;
    const BYTE *items;
    int ex;
};

/* A template string: 0 = none, 0xFFFF + WORD = ordinal, else a string. */
static const BYTE *tmpl_string(const BYTE *p, LPCWSTR *out)
{
    WORD w;
    memcpy(&w, p, 2);
    if (w == 0) {
        *out = NULL;
        return p + 2;
    }
    if (w == 0xffff) {
        WORD ord;
        memcpy(&ord, p + 2, 2);
        *out = WIN_RES(ord);
        return p + 4;
    }
    *out = (LPCWSTR)p;
    while (memcpy(&w, p, 2), w)
        p += 2;
    return p + 2;
}

static const BYTE *align4(const BYTE *base, const BYTE *p)
{
    return base + (((p - base) + 3) & ~3);
}

static int parse_template(const void *data, struct dlg_tmpl *t)
{
    const BYTE *p = data;
    memset(t, 0, sizeof *t);
    WORD ver, sig;
    memcpy(&ver, p, 2);
    memcpy(&sig, p + 2, 2);
    t->ex = ver == 1 && sig == 0xffff;
    if (t->ex) {
        memcpy(&t->exstyle, p + 8, 4);
        memcpy(&t->style, p + 12, 4);
        WORD n;
        memcpy(&n, p + 16, 2);
        t->count = n;
        memcpy(&t->x, p + 18, 2); memcpy(&t->y, p + 20, 2);
        memcpy(&t->cx, p + 22, 2); memcpy(&t->cy, p + 24, 2);
        p += 26;
    } else {
        memcpy(&t->style, p, 4);
        memcpy(&t->exstyle, p + 4, 4);
        WORD n;
        memcpy(&n, p + 8, 2);
        t->count = n;
        memcpy(&t->x, p + 10, 2); memcpy(&t->y, p + 12, 2);
        memcpy(&t->cx, p + 14, 2); memcpy(&t->cy, p + 16, 2);
        p += 18;
    }
    p = tmpl_string(p, &t->menu);
    p = tmpl_string(p, &t->cls);
    p = tmpl_string(p, &t->title);
    if (t->style & DS_SETFONT) {
        memcpy(&t->point, p, 2);
        p += 2;
        if (t->ex) {
            memcpy(&t->weight, p, 2);
            t->italic = p[2];
            p += 4;
        }
        p = tmpl_string(p, &t->font);
    }
    t->items = p;
    return 1;
}

static const BYTE *parse_item(const BYTE *base, const BYTE *p, int ex, struct dlg_item *it)
{
    p = align4(base, p);
    memset(it, 0, sizeof *it);
    if (ex) {
        memcpy(&it->exstyle, p + 4, 4);
        memcpy(&it->style, p + 8, 4);
        memcpy(&it->x, p + 12, 2); memcpy(&it->y, p + 14, 2);
        memcpy(&it->cx, p + 16, 2); memcpy(&it->cy, p + 18, 2);
        memcpy(&it->id, p + 20, 4);
        p += 24;
    } else {
        memcpy(&it->style, p, 4);
        memcpy(&it->exstyle, p + 4, 4);
        memcpy(&it->x, p + 8, 2); memcpy(&it->y, p + 10, 2);
        memcpy(&it->cx, p + 12, 2); memcpy(&it->cy, p + 14, 2);
        WORD id;
        memcpy(&id, p + 16, 2);
        it->id = (SHORT)id == -1 ? 0xffffffffu : id;
        p += 18;
    }
    p = tmpl_string(p, &it->cls);
    p = tmpl_string(p, &it->text);
    WORD extra;
    memcpy(&extra, p, 2);
    p += 2;
    it->data = extra ? p : NULL;
    return p + extra;
}

static LPCWSTR builtin_class_name(LPCWSTR cls)
{
    switch ((uintptr_t)cls) {
    case 0x80: return (LPCWSTR)u"Button";
    case 0x81: return (LPCWSTR)u"Edit";
    case 0x82: return (LPCWSTR)u"Static";
    case 0x83: return (LPCWSTR)u"ListBox";
    case 0x84: return (LPCWSTR)u"ScrollBar";
    case 0x85: return (LPCWSTR)u"ComboBox";
    }
    return cls;
}

/* Dialog base units of the template font. */
static void base_units(const struct dlg_tmpl *t, int *bx, int *by)
{
    if (t->style & DS_SETFONT) {
        *bx = 6;
        *by = 13;
    } else {
        *bx = GDI_CHAR_W;
        *by = GDI_CHAR_H;
    }
}

/* ==================================================================== */
/* The dialog class procedure                                            */
/* ==================================================================== */

#define DM_GETDEFID (WM_USER + 0)
#define DM_SETDEFID (WM_USER + 1)
#define DC_HASDEFID 0x534B
#define WM_NEXTDLGCTL 0x0028
#define WM_COMPAREITEM 0x0039
#define WM_VKEYTOITEM 0x002E
#define WM_CHARTOITEM 0x002F
#define WM_QUERYDRAGICON 0x0037

static DLGPROC dlg_proc_of(struct win *w)
{
    DLGPROC p = NULL;
    if (w->extra && w->extra_size >= DWL_DLGPROC + 4)
        memcpy(&p, w->extra + DWL_DLGPROC, 4);
    return p;
}

static void set_msg_result(struct win *w, LONG v)
{
    if (w->extra && w->extra_size >= 4)
        memcpy(w->extra + DWL_MSGRESULT, &v, 4);
}

static LONG msg_result(struct win *w)
{
    LONG v = 0;
    if (w->extra && w->extra_size >= 4)
        memcpy(&v, w->extra + DWL_MSGRESULT, 4);
    return v;
}

LRESULT CALLBACK dlg_default_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct win *w = win_get_quiet(hwnd);
    if (!w)
        return 0;
    DLGPROC proc = dlg_proc_of(w);
    if (proc) {
        set_msg_result(w, 0);
        win_addref(w);
        LRESULT r = win_call_proc(hwnd, (WNDPROC)proc, winproc_is_unicode((WNDPROC)proc, w->dlg_unicode), 1, msg,
                                  wp, lp);
        int gone = w->destroyed;
        LONG mr = gone ? 0 : msg_result(w);
        win_release(w);
        if (gone)
            return r;
        switch (msg) {
        case WM_INITDIALOG: case WM_COMPAREITEM: case WM_VKEYTOITEM: case WM_CHARTOITEM:
        case WM_QUERYDRAGICON: case WM_CTLCOLORMSGBOX: case 0x0133: case 0x0134: case 0x0135: case 0x0136:
        case 0x0137: case WM_CTLCOLORSTATIC:
            if (r)
                return r;
            break;
        default:
            if (r)
                return mr;
            break;
        }
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_SETFONT:
        w->font = (HFONT)wp;
        return 0;
    case WM_GETFONT:
        return (LRESULT)w->font;
    case WM_ACTIVATE: case WM_SETFOCUS: case WM_NEXTDLGCTL:
        /* Dialogs never take the game's focus. */
        return 0;
    case DM_SETDEFID:
        w->dlg_defid = (int)wp;
        return TRUE;
    case DM_GETDEFID:
        return w->dlg_defid ? MAKELONG(w->dlg_defid, DC_HASDEFID) : 0;
    case WM_CLOSE: {
        struct win *c = dlg_find_item(w, IDCANCEL);
        win_post(hwnd, WM_COMMAND, MAKEWPARAM(IDCANCEL, 0), (LPARAM)(c ? c->hwnd : NULL));
        return 0;
    }
    case WM_GETDLGCODE:
        return 0;
    case WM_INITDIALOG:
        return 0;
    }
    return win_def_proc(hwnd, msg, wp, lp, 1);
}

static LRESULT WINAPI u_DefDlgProcW(HWND h, UINT m, WPARAM w, LPARAM l)
{
    return win_call_proc(h, dlg_default_proc, 1, 1, m, w, l);
}
RL_EXPORT("user32.dll", "DefDlgProcW", u_DefDlgProcW);

static LRESULT WINAPI u_DefDlgProcA(HWND h, UINT m, WPARAM w, LPARAM l)
{
    return win_call_proc(h, dlg_default_proc, 1, 0, m, w, l);
}
RL_EXPORT("user32.dll", "DefDlgProcA", u_DefDlgProcA);

/* ==================================================================== */
/* Creation                                                              */
/* ==================================================================== */

static HFONT dialog_font(const struct dlg_tmpl *t)
{
    typedef HFONT (WINAPI *cf_t)(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD,
                                 LPCWSTR);
    if (!(t->style & DS_SETFONT))
        return NULL;
    const struct rl_export *e = rl_builtin_lookup("gdi32.dll", "CreateFontW", 0);
    if (!e)
        return gdi_default_font();
    int height = -(t->point * 96 + 36) / 72;
    return ((cf_t)e->addr)(height, 0, 0, 0, t->weight ? t->weight : 400, t->italic, 0, 0, 1, 0, 0, 0, 0,
                           IS_INTRESOURCE(t->font) ? NULL : t->font);
}

static HWND create_dialog(HINSTANCE hinst, const void *data, HWND owner, DLGPROC proc, LPARAM param, int unicode,
                          int modal)
{
    struct dlg_tmpl t;
    if (!data || !parse_template(data, &t)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    int bx, by;
    base_units(&t, &bx, &by);
    int x = t.x * bx / 4, y = t.y * by / 8, cx = t.cx * bx / 4, cy = t.cy * by / 8;
    struct win *ow = win_get_quiet(owner);
    if (ow && !(t.style & WS_CHILD) && !(t.style & 0x1 /* DS_ABSALIGN */)) {
        POINT o = { x, y };
        win_client_to_screen(ow, &o);
        x = o.x;
        y = o.y;
    }
    LPCWSTR cls = t.cls ? t.cls : WIN_RES(DIALOG_CLASS_ATOM);
    HMENU menu = NULL;
    if (t.menu) {
        typedef HMENU (WINAPI *lm_t)(HINSTANCE, LPCWSTR);
        const struct rl_export *e = rl_builtin_lookup("user32.dll", "LoadMenuW", 0);
        if (e && !(t.style & WS_CHILD))
            menu = ((lm_t)e->addr)(hinst, t.menu);
    }
    DWORD style = t.style & ~WS_VISIBLE;
    HWND hwnd = win_create(t.exstyle, cls, t.title, style, x, y, cx, cy, owner, menu, hinst, (LPVOID)param, 1);
    if (!hwnd) {
        WARN("dialog window creation failed");
        return NULL;
    }
    struct win *w = win_get_quiet(hwnd);
    win_addref(w);
    w->is_dialog = 1;
    w->dlg_unicode = unicode;
    w->dlg_modal = modal;
    if (w->extra && w->extra_size >= DWL_DLGPROC + 4) {
        memcpy(w->extra + DWL_DLGPROC, &proc, 4);
        winproc_set_unicode((WNDPROC)proc, unicode);
    } else if (proc) {
        FIXME("dialog class without DLGWINDOWEXTRA");
    }
    HFONT font = dialog_font(&t);
    if (font) {
        w->font = font;
        win_send(hwnd, WM_SETFONT, (WPARAM)font, 0, 1);
    }

    const BYTE *p = t.items;
    HWND first_tab = NULL;
    for (int i = 0; i < t.count && !w->destroyed; i++) {
        struct dlg_item it;
        p = parse_item(data, p, t.ex, &it);
        LPCWSTR icls = builtin_class_name(it.cls);
        if (!icls)
            continue;
        LPCWSTR text = it.text && !IS_INTRESOURCE(it.text) ? it.text : NULL;
        HWND c = win_create(it.exstyle | 0x4 /* WS_EX_NOPARENTNOTIFY */, icls, text, it.style | WS_CHILD,
                            it.x * bx / 4, it.y * by / 8, it.cx * bx / 4, it.cy * by / 8, hwnd,
                            (HMENU)(uintptr_t)it.id, hinst, (LPVOID)it.data, 1);
        if (!c) {
            char name[64];
            if (IS_INTRESOURCE(icls))
                snprintf(name, sizeof name, "#%u", (unsigned)(uintptr_t)icls);
            else
                rl_w2utf8(icls, name, sizeof name);
            WARN("dialog control %u of class %s not created", (unsigned)it.id, name);
            continue;
        }
        if (font)
            win_send(c, WM_SETFONT, (WPARAM)font, 0, 1);
        if (!first_tab && (it.style & WS_TABSTOP))
            first_tab = c;
    }
    if (!w->destroyed)
        win_send(hwnd, WM_INITDIALOG, (WPARAM)first_tab, param, 1);
    int gone = w->destroyed;
    win_release(w);
    return gone ? NULL : hwnd;
}

static const void *find_template(HINSTANCE hinst, LPCWSTR name)
{
    const void *data = win_find_resource(hinst, WIN_RES(RT_DIALOG_), name, NULL);
    if (!data) {
        char n[64];
        if (IS_INTRESOURCE(name))
            snprintf(n, sizeof n, "%u", (unsigned)(uintptr_t)name);
        else
            rl_w2utf8(name, n, sizeof n);
        WARN("dialog template %s not found in module %p", n, hinst);
        rl_set_last_error(ERROR_RESOURCE_NAME_NOT_FOUND);
    }
    return data;
}

static INT_PTR modal_result(HWND hwnd, const char *what)
{
    struct win *w = win_get_quiet(hwnd);
    INT_PTR r;
    if (w && w->dlg_ended) {
        r = w->dlg_result;
    } else {
        const char *env = getenv("RL_DIALOG_RESULT");
        r = env && *env ? atoi(env) : IDCANCEL;
    }
    INFO("modal dialog %s (no UI): result %d", what, (int)r);
    if (w)
        win_destroy(hwnd);
    return r;
}

static void template_label(LPCWSTR name, char *out, size_t size)
{
    if (IS_INTRESOURCE(name))
        snprintf(out, size, "%u", (unsigned)(uintptr_t)name);
    else
        rl_w2utf8(name, out, size);
}

static INT_PTR dialog_box(HINSTANCE hinst, LPCWSTR name, HWND owner, DLGPROC proc, LPARAM param, int unicode)
{
    char label[80];
    template_label(name, label, sizeof label);
    const void *data = find_template(hinst, name);
    if (!data)
        return -1;
    HWND h = create_dialog(hinst, data, owner, proc, param, unicode, 1);
    if (!h) {
        INFO("modal dialog %s ended during creation", label);
        return -1;
    }
    return modal_result(h, label);
}

static INT_PTR WINAPI u_DialogBoxParamW(HINSTANCE hinst, LPCWSTR name, HWND owner, DLGPROC proc, LPARAM param)
{
    return dialog_box(hinst, name, owner, proc, param, 1);
}
RL_EXPORT("user32.dll", "DialogBoxParamW", u_DialogBoxParamW);

static INT_PTR WINAPI u_DialogBoxParamA(HINSTANCE hinst, LPCSTR name, HWND owner, DLGPROC proc, LPARAM param)
{
    WCHAR *w = win_a2w_dup(name);
    INT_PTR r = dialog_box(hinst, w, owner, proc, param, 0);
    if (!IS_INTRESOURCE(w))
        free(w);
    return r;
}
RL_EXPORT("user32.dll", "DialogBoxParamA", u_DialogBoxParamA);

static INT_PTR WINAPI u_DialogBoxIndirectParamW(HINSTANCE hinst, const void *tmpl, HWND owner, DLGPROC proc, LPARAM param)
{
    HWND h = create_dialog(hinst, tmpl, owner, proc, param, 1, 1);
    return h ? modal_result(h, "(indirect)") : -1;
}
RL_EXPORT("user32.dll", "DialogBoxIndirectParamW", u_DialogBoxIndirectParamW);

static INT_PTR WINAPI u_DialogBoxIndirectParamA(HINSTANCE hinst, const void *tmpl, HWND owner, DLGPROC proc, LPARAM param)
{
    HWND h = create_dialog(hinst, tmpl, owner, proc, param, 0, 1);
    return h ? modal_result(h, "(indirect)") : -1;
}
RL_EXPORT("user32.dll", "DialogBoxIndirectParamA", u_DialogBoxIndirectParamA);

static HWND create_dialog_named(HINSTANCE hinst, LPCWSTR name, HWND owner, DLGPROC proc, LPARAM param, int unicode)
{
    const void *data = find_template(hinst, name);
    if (!data)
        return NULL;
    char label[80];
    template_label(name, label, sizeof label);
    HWND h = create_dialog(hinst, data, owner, proc, param, unicode, 0);
    DEBUG("CreateDialogParam(%s) -> %p", label, h);
    return h;
}

static HWND WINAPI u_CreateDialogParamW(HINSTANCE hinst, LPCWSTR name, HWND owner, DLGPROC proc, LPARAM param)
{
    return create_dialog_named(hinst, name, owner, proc, param, 1);
}
RL_EXPORT("user32.dll", "CreateDialogParamW", u_CreateDialogParamW);

static HWND WINAPI u_CreateDialogParamA(HINSTANCE hinst, LPCSTR name, HWND owner, DLGPROC proc, LPARAM param)
{
    WCHAR *w = win_a2w_dup(name);
    HWND h = create_dialog_named(hinst, w, owner, proc, param, 0);
    if (!IS_INTRESOURCE(w))
        free(w);
    return h;
}
RL_EXPORT("user32.dll", "CreateDialogParamA", u_CreateDialogParamA);

static HWND WINAPI u_CreateDialogIndirectParamW(HINSTANCE hinst, const void *tmpl, HWND owner, DLGPROC proc, LPARAM param)
{
    return create_dialog(hinst, tmpl, owner, proc, param, 1, 0);
}
RL_EXPORT("user32.dll", "CreateDialogIndirectParamW", u_CreateDialogIndirectParamW);

static HWND WINAPI u_CreateDialogIndirectParamA(HINSTANCE hinst, const void *tmpl, HWND owner, DLGPROC proc, LPARAM param)
{
    return create_dialog(hinst, tmpl, owner, proc, param, 0, 0);
}
RL_EXPORT("user32.dll", "CreateDialogIndirectParamA", u_CreateDialogIndirectParamA);

static BOOL WINAPI u_EndDialog(HWND hwnd, INT_PTR result)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    w->dlg_ended = 1;
    w->dlg_result = result;
    if (!w->dlg_modal && (w->style & WS_VISIBLE)) {
        typedef BOOL (WINAPI *sw_t)(HWND, int);
        ((sw_t)rl_builtin_lookup("user32.dll", "ShowWindow", 0)->addr)(hwnd, SW_HIDE);
    }
    return TRUE;
}
RL_EXPORT("user32.dll", "EndDialog", u_EndDialog);

/* ==================================================================== */
/* Items                                                                 */
/* ==================================================================== */

struct win *dlg_find_item(struct win *dlg, int id)
{
    for (struct win *c = dlg->children; c; c = c->next)
        if ((int)c->id == id)
            return c;
    return NULL;
}

static HWND WINAPI u_GetDlgItem(HWND hdlg, int id)
{
    struct win *d = win_get(hdlg);
    if (!d)
        return NULL;
    struct win *c = dlg_find_item(d, id);
    if (c)
        return c->hwnd;
    if (d->is_dialog) {
        /* Code written against a template we do not have the same: give it
         * a stable, hidden stand-in rather than NULL. */
        DEBUG("GetDlgItem(%p, %d): creating a placeholder control", hdlg, id);
        return win_create(0x4, (LPCWSTR)u"Static", NULL, WS_CHILD, 0, 0, 0, 0, hdlg, (HMENU)(uintptr_t)id, d->hinst,
                          NULL, 1);
    }
    rl_set_last_error(ERROR_CONTROL_ID_NOT_FOUND);
    return NULL;
}
RL_EXPORT("user32.dll", "GetDlgItem", u_GetDlgItem);

static int WINAPI u_GetDlgCtrlID(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return 0;
    if (!(w->style & WS_CHILD)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return (int)w->id;
}
RL_EXPORT("user32.dll", "GetDlgCtrlID", u_GetDlgCtrlID);

static LRESULT WINAPI u_SendDlgItemMessageW(HWND d, int id, UINT m, WPARAM w, LPARAM l)
{
    HWND c = u_GetDlgItem(d, id);
    return c ? win_send(c, m, w, l, 1) : 0;
}
RL_EXPORT("user32.dll", "SendDlgItemMessageW", u_SendDlgItemMessageW);

static LRESULT WINAPI u_SendDlgItemMessageA(HWND d, int id, UINT m, WPARAM w, LPARAM l)
{
    HWND c = u_GetDlgItem(d, id);
    return c ? win_send(c, m, w, l, 0) : 0;
}
RL_EXPORT("user32.dll", "SendDlgItemMessageA", u_SendDlgItemMessageA);

static BOOL WINAPI u_SetDlgItemTextW(HWND d, int id, LPCWSTR s)
{
    HWND c = u_GetDlgItem(d, id);
    return c ? (BOOL)win_send(c, WM_SETTEXT, 0, (LPARAM)s, 1) : FALSE;
}
RL_EXPORT("user32.dll", "SetDlgItemTextW", u_SetDlgItemTextW);

static BOOL WINAPI u_SetDlgItemTextA(HWND d, int id, LPCSTR s)
{
    HWND c = u_GetDlgItem(d, id);
    return c ? (BOOL)win_send(c, WM_SETTEXT, 0, (LPARAM)s, 0) : FALSE;
}
RL_EXPORT("user32.dll", "SetDlgItemTextA", u_SetDlgItemTextA);

static UINT WINAPI u_GetDlgItemTextW(HWND d, int id, LPWSTR buf, int n)
{
    if (buf && n > 0)
        buf[0] = 0;
    HWND c = u_GetDlgItem(d, id);
    return c && buf && n > 0 ? (UINT)win_send(c, WM_GETTEXT, (WPARAM)n, (LPARAM)buf, 1) : 0;
}
RL_EXPORT("user32.dll", "GetDlgItemTextW", u_GetDlgItemTextW);

static UINT WINAPI u_GetDlgItemTextA(HWND d, int id, LPSTR buf, int n)
{
    if (buf && n > 0)
        buf[0] = 0;
    HWND c = u_GetDlgItem(d, id);
    return c && buf && n > 0 ? (UINT)win_send(c, WM_GETTEXT, (WPARAM)n, (LPARAM)buf, 0) : 0;
}
RL_EXPORT("user32.dll", "GetDlgItemTextA", u_GetDlgItemTextA);

static BOOL WINAPI u_SetDlgItemInt(HWND d, int id, UINT v, BOOL is_signed)
{
    char s[16];
    snprintf(s, sizeof s, is_signed ? "%d" : "%u", v);
    return u_SetDlgItemTextA(d, id, s);
}
RL_EXPORT("user32.dll", "SetDlgItemInt", u_SetDlgItemInt);

static UINT WINAPI u_GetDlgItemInt(HWND d, int id, BOOL *ok, BOOL is_signed)
{
    char s[32];
    if (ok)
        *ok = FALSE;
    if (!u_GetDlgItemTextA(d, id, s, sizeof s))
        return 0;
    char *end;
    long v = strtol(s, &end, 10);
    if (end == s || (!is_signed && v < 0))
        return 0;
    if (ok)
        *ok = TRUE;
    return (UINT)v;
}
RL_EXPORT("user32.dll", "GetDlgItemInt", u_GetDlgItemInt);

static BOOL WINAPI u_CheckDlgButton(HWND d, int id, UINT check)
{
    HWND c = u_GetDlgItem(d, id);
    if (!c)
        return FALSE;
    win_send(c, BM_SETCHECK, check, 0, 1);
    return TRUE;
}
RL_EXPORT("user32.dll", "CheckDlgButton", u_CheckDlgButton);

static UINT WINAPI u_IsDlgButtonChecked(HWND d, int id)
{
    HWND c = u_GetDlgItem(d, id);
    return c ? (UINT)win_send(c, BM_GETCHECK, 0, 0, 1) : 0;
}
RL_EXPORT("user32.dll", "IsDlgButtonChecked", u_IsDlgButtonChecked);

static BOOL WINAPI u_CheckRadioButton(HWND d, int first, int last, int check)
{
    for (int id = first; id <= last; id++) {
        struct win *w = win_get_quiet(d);
        struct win *c = w ? dlg_find_item(w, id) : NULL;
        if (c)
            win_send(c->hwnd, BM_SETCHECK, id == check, 0, 1);
    }
    return TRUE;
}
RL_EXPORT("user32.dll", "CheckRadioButton", u_CheckRadioButton);

static HWND WINAPI u_GetNextDlgTabItem(HWND d, HWND ctl, BOOL prev)
{
    struct win *w = win_get(d);
    if (!w)
        return NULL;
    struct win *start = win_get_quiet(ctl), *c;
    if (start && start->parent != w)
        start = NULL;
    for (c = start ? (prev ? start->prev : start->next) : w->children; c; c = prev ? c->prev : c->next)
        if ((c->style & WS_TABSTOP) && (c->style & WS_VISIBLE) && !(c->style & WS_DISABLED))
            return c->hwnd;
    return ctl;
}
RL_EXPORT("user32.dll", "GetNextDlgTabItem", u_GetNextDlgTabItem);
RL_EXPORT("user32.dll", "GetNextDlgGroupItem", u_GetNextDlgTabItem);

static BOOL WINAPI u_MapDialogRect(HWND d, LPRECT r)
{
    if (!win_get(d) || !r)
        return FALSE;
    r->left = r->left * 6 / 4;
    r->right = r->right * 6 / 4;
    r->top = r->top * 13 / 8;
    r->bottom = r->bottom * 13 / 8;
    return TRUE;
}
RL_EXPORT("user32.dll", "MapDialogRect", u_MapDialogRect);

static LONG WINAPI u_GetDialogBaseUnits(void) { return MAKELONG(GDI_CHAR_W, GDI_CHAR_H); }
RL_EXPORT("user32.dll", "GetDialogBaseUnits", u_GetDialogBaseUnits);

/* Keyboard navigation inside dialogs is not emulated. */
static BOOL WINAPI u_IsDialogMessageW(HWND d, MSG *m) { return FALSE; }
RL_EXPORT("user32.dll", "IsDialogMessageW", u_IsDialogMessageW);
RL_EXPORT("user32.dll", "IsDialogMessageA", u_IsDialogMessageW);
RL_EXPORT("user32.dll", "IsDialogMessage", u_IsDialogMessageW);

/* ==================================================================== */
/* Message boxes                                                         */
/* ==================================================================== */

static void log_text(const char *caption, const char *text)
{
    /* One log line per box; line breaks become " | ". Very long texts are
     * split into several lines. */
    size_t n = strlen(text);
    char *flat = malloc(n * 3 + 1);
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (text[i] == '\r')
            continue;
        if (text[i] == '\n') {
            memcpy(flat + o, " | ", 3);
            o += 3;
        } else {
            flat[o++] = text[i];
        }
    }
    flat[o] = 0;
    const size_t chunk = 1800;
    if (o <= chunk) {
        WARN("MessageBox \"%s\": %s", caption, flat);
    } else {
        for (size_t at = 0, part = 1; at < o; at += chunk, part++)
            WARN("MessageBox \"%s\" (part %zu): %.*s", caption, part, (int)(o - at < chunk ? o - at : chunk), flat + at);
    }
    free(flat);
}

static int message_box(const char *caption, const char *text, UINT type)
{
    log_text(caption, text);
    const char *env = getenv("RL_MSGBOX_RESULT");
    if (env && *env)
        return atoi(env);
    switch (type & MB_TYPEMASK) {
    case MB_OK: case MB_OKCANCEL: return IDOK;
    case MB_YESNO: case MB_YESNOCANCEL: return IDYES;
    case MB_ABORTRETRYIGNORE: return IDIGNORE;
    case MB_RETRYCANCEL: return IDCANCEL;
    case MB_CANCELTRYCONTINUE: return IDCONTINUE;
    }
    return IDOK;
}

static int WINAPI u_MessageBoxW(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type)
{
    char *t = rl_w2utf8_dup(text ? text : (LPCWSTR)u"");
    char *c = rl_w2utf8_dup(caption ? caption : (LPCWSTR)u"Error");
    int r = message_box(c, t, type);
    free(t);
    free(c);
    return r;
}
RL_EXPORT("user32.dll", "MessageBoxW", u_MessageBoxW);

static int WINAPI u_MessageBoxA(HWND owner, LPCSTR text, LPCSTR caption, UINT type)
{
    WCHAR *t = win_a2w_dup(text ? text : ""), *c = win_a2w_dup(caption ? caption : "Error");
    int r = u_MessageBoxW(owner, t, c, type);
    free(t);
    free(c);
    return r;
}
RL_EXPORT("user32.dll", "MessageBoxA", u_MessageBoxA);

static int WINAPI u_MessageBoxExW(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type, WORD lang)
{
    return u_MessageBoxW(owner, text, caption, type);
}
RL_EXPORT("user32.dll", "MessageBoxExW", u_MessageBoxExW);

static int WINAPI u_MessageBoxExA(HWND owner, LPCSTR text, LPCSTR caption, UINT type, WORD lang)
{
    return u_MessageBoxA(owner, text, caption, type);
}
RL_EXPORT("user32.dll", "MessageBoxExA", u_MessageBoxExA);

static BOOL WINAPI u_MessageBeep(UINT type) { return TRUE; }
RL_EXPORT("user32.dll", "MessageBeep", u_MessageBeep);
