/* user32 odds and ends: menus (real item lists, loaded from RT_MENU when
 * the module has the resource, else empty), icons and cursors (stand-in
 * objects), LoadString/LoadImage/LoadBitmap, the clipboard (in-process),
 * hot keys, SystemParametersInfo, GetSystemMetrics, system colours,
 * monitors, display settings, and wsprintf.
 *
 * The screen everything reports is the host window: 640x480 until the
 * video layer is up (or RL_WINDOW's size), then its drawable size. There
 * is no non-client area, so caption, border and frame metrics are 0. */
#include "gdi32_private.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================================================================== */
/* Menus                                                                 */
/* ==================================================================== */

#define MF_BYPOSITION 0x0400u
#define MF_SEPARATOR 0x0800u
#define MF_POPUP 0x0010u
#define MF_BITMAP 0x0004u
#define MF_OWNERDRAW 0x0100u
#define MF_CHECKED 0x0008u
#define MF_GRAYED 0x0001u
#define MF_DISABLED 0x0002u
#define MF_HILITE 0x0080u
#define MF_DEFAULT 0x1000u
#define MF_END 0x0080u
#define MF_STATE_MASK (MF_CHECKED | MF_GRAYED | MF_DISABLED | MF_HILITE | MF_DEFAULT)
#define MF_TYPE_MASK (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR | 0x20 | 0x40 | 0x200 | 0x2000 | 0x4000)

#define MIIM_STATE 0x01
#define MIIM_ID 0x02
#define MIIM_SUBMENU 0x04
#define MIIM_CHECKMARKS 0x08
#define MIIM_TYPE 0x10
#define MIIM_DATA 0x20
#define MIIM_STRING 0x40
#define MIIM_BITMAP 0x80
#define MIIM_FTYPE 0x100

struct mitem {
    UINT type, state, id;
    HMENU sub;
    ULONG_PTR data;
    WCHAR *text;
    HBITMAP checked, unchecked, bitmap;
};
struct menu {
    int popup;
    int count, cap;
    struct mitem *items;
};

static struct menu *get_menu(HMENU h)
{
    struct menu *m = wh_get(h, WH_MENU);
    if (!m)
        rl_set_last_error(ERROR_INVALID_MENU_HANDLE);
    return m;
}

int menu_is_valid(HMENU h) { return wh_get(h, WH_MENU) != NULL; }

static HMENU new_menu(int popup)
{
    struct menu *m = calloc(1, sizeof *m);
    m->popup = popup;
    return wh_alloc(m, WH_MENU);
}

BOOL menu_destroy(HMENU h)
{
    struct menu *m = get_menu(h);
    if (!m)
        return FALSE;
    wh_free(h);
    for (int i = 0; i < m->count; i++) {
        if (m->items[i].sub)
            menu_destroy(m->items[i].sub);
        free(m->items[i].text);
    }
    free(m->items);
    free(m);
    return TRUE;
}

/* Finds an item by position or (recursively) by command id. */
static struct mitem *find_item(HMENU h, UINT what, UINT flags, struct menu **owner, int *pos)
{
    struct menu *m = wh_get(h, WH_MENU);
    if (!m)
        return NULL;
    if (flags & MF_BYPOSITION) {
        if (what >= (UINT)m->count)
            return NULL;
        if (owner) *owner = m;
        if (pos) *pos = (int)what;
        return &m->items[what];
    }
    for (int i = 0; i < m->count; i++) {
        if (!m->items[i].sub && m->items[i].id == what) {
            if (owner) *owner = m;
            if (pos) *pos = i;
            return &m->items[i];
        }
        if (m->items[i].sub) {
            struct mitem *r = find_item(m->items[i].sub, what, flags, owner, pos);
            if (r)
                return r;
        }
    }
    /* A popup's own id matches last. */
    for (int i = 0; i < m->count; i++)
        if (m->items[i].sub && m->items[i].id == what) {
            if (owner) *owner = m;
            if (pos) *pos = i;
            return &m->items[i];
        }
    return NULL;
}

static struct mitem *insert_item(struct menu *m, int pos)
{
    if (m->count == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 8;
        m->items = realloc(m->items, (size_t)m->cap * sizeof *m->items);
    }
    if (pos < 0 || pos > m->count)
        pos = m->count;
    memmove(&m->items[pos + 1], &m->items[pos], (size_t)(m->count - pos) * sizeof *m->items);
    m->count++;
    memset(&m->items[pos], 0, sizeof m->items[pos]);
    return &m->items[pos];
}

static void set_item(struct mitem *it, UINT flags, UINT_PTR id, LPCWSTR item)
{
    it->type = flags & MF_TYPE_MASK;
    it->state = flags & MF_STATE_MASK;
    if (flags & MF_POPUP) {
        it->sub = (HMENU)id;
        struct menu *s = wh_get(it->sub, WH_MENU);
        if (s)
            s->popup = 1;
        it->id = (UINT)id;
    } else {
        it->sub = NULL;
        it->id = (UINT)id;
    }
    free(it->text);
    it->text = NULL;
    if (flags & (MF_BITMAP))
        it->bitmap = (HBITMAP)item;
    else if (flags & MF_OWNERDRAW)
        it->data = (ULONG_PTR)item;
    else if (!(flags & MF_SEPARATOR) && item)
        it->text = rl_wcsdup(item);
}

static BOOL insert_menu(HMENU h, UINT pos, UINT flags, UINT_PTR id, LPCWSTR item)
{
    struct menu *m = get_menu(h);
    if (!m)
        return FALSE;
    int at = m->count;
    if (pos != (UINT)-1) {
        struct menu *owner = m;
        int p;
        if (find_item(h, pos, flags, &owner, &p)) {
            m = owner;
            at = p;
        }
    }
    set_item(insert_item(m, at), flags & ~MF_BYPOSITION, id, item);
    return TRUE;
}

static WCHAR *menu_text_w(UINT flags, LPCSTR item)
{
    if (flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR))
        return (WCHAR *)item;
    return win_a2w_dup(item);
}

static void free_text_w(UINT flags, WCHAR *w)
{
    if (!(flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR)) && !IS_INTRESOURCE(w))
        free(w);
}

static HMENU WINAPI u_CreateMenu(void) { return new_menu(0); }
RL_EXPORT("user32.dll", "CreateMenu", u_CreateMenu);
static HMENU WINAPI u_CreatePopupMenu(void) { return new_menu(1); }
RL_EXPORT("user32.dll", "CreatePopupMenu", u_CreatePopupMenu);
static BOOL WINAPI u_DestroyMenu(HMENU h) { return menu_destroy(h); }
RL_EXPORT("user32.dll", "DestroyMenu", u_DestroyMenu);
static BOOL WINAPI u_IsMenu(HMENU h) { return menu_is_valid(h); }
RL_EXPORT("user32.dll", "IsMenu", u_IsMenu);

static BOOL WINAPI u_AppendMenuW(HMENU h, UINT flags, UINT_PTR id, LPCWSTR item)
{
    return insert_menu(h, (UINT)-1, flags, id, item);
}
RL_EXPORT("user32.dll", "AppendMenuW", u_AppendMenuW);

static BOOL WINAPI u_AppendMenuA(HMENU h, UINT flags, UINT_PTR id, LPCSTR item)
{
    WCHAR *w = menu_text_w(flags, item);
    BOOL r = insert_menu(h, (UINT)-1, flags, id, w);
    free_text_w(flags, w);
    return r;
}
RL_EXPORT("user32.dll", "AppendMenuA", u_AppendMenuA);

static BOOL WINAPI u_InsertMenuW(HMENU h, UINT pos, UINT flags, UINT_PTR id, LPCWSTR item)
{
    return insert_menu(h, pos, flags, id, item);
}
RL_EXPORT("user32.dll", "InsertMenuW", u_InsertMenuW);

static BOOL WINAPI u_InsertMenuA(HMENU h, UINT pos, UINT flags, UINT_PTR id, LPCSTR item)
{
    WCHAR *w = menu_text_w(flags, item);
    BOOL r = insert_menu(h, pos, flags, id, w);
    free_text_w(flags, w);
    return r;
}
RL_EXPORT("user32.dll", "InsertMenuA", u_InsertMenuA);

static BOOL WINAPI u_ModifyMenuW(HMENU h, UINT pos, UINT flags, UINT_PTR id, LPCWSTR item)
{
    struct mitem *it = find_item(h, pos, flags, NULL, NULL);
    if (!it)
        return FALSE;
    set_item(it, flags & ~MF_BYPOSITION, id, item);
    return TRUE;
}
RL_EXPORT("user32.dll", "ModifyMenuW", u_ModifyMenuW);

static BOOL WINAPI u_ModifyMenuA(HMENU h, UINT pos, UINT flags, UINT_PTR id, LPCSTR item)
{
    WCHAR *w = menu_text_w(flags, item);
    BOOL r = u_ModifyMenuW(h, pos, flags, id, w);
    free_text_w(flags, w);
    return r;
}
RL_EXPORT("user32.dll", "ModifyMenuA", u_ModifyMenuA);

static BOOL remove_menu(HMENU h, UINT pos, UINT flags, int destroy)
{
    struct menu *owner;
    int p;
    struct mitem *it = find_item(h, pos, flags, &owner, &p);
    if (!it)
        return FALSE;
    if (destroy && it->sub)
        menu_destroy(it->sub);
    free(it->text);
    memmove(&owner->items[p], &owner->items[p + 1], (size_t)(owner->count - p - 1) * sizeof *it);
    owner->count--;
    return TRUE;
}

static BOOL WINAPI u_DeleteMenu(HMENU h, UINT pos, UINT flags) { return remove_menu(h, pos, flags, 1); }
RL_EXPORT("user32.dll", "DeleteMenu", u_DeleteMenu);
static BOOL WINAPI u_RemoveMenu(HMENU h, UINT pos, UINT flags) { return remove_menu(h, pos, flags, 0); }
RL_EXPORT("user32.dll", "RemoveMenu", u_RemoveMenu);

static DWORD WINAPI u_CheckMenuItem(HMENU h, UINT id, UINT flags)
{
    struct mitem *it = find_item(h, id, flags, NULL, NULL);
    if (!it)
        return (DWORD)-1;
    DWORD old = it->state & MF_CHECKED;
    if (flags & MF_CHECKED)
        it->state |= MF_CHECKED;
    else
        it->state &= ~MF_CHECKED;
    return old;
}
RL_EXPORT("user32.dll", "CheckMenuItem", u_CheckMenuItem);

static BOOL WINAPI u_EnableMenuItem(HMENU h, UINT id, UINT flags)
{
    struct mitem *it = find_item(h, id, flags, NULL, NULL);
    if (!it)
        return -1;
    BOOL old = (BOOL)(it->state & (MF_GRAYED | MF_DISABLED));
    it->state = (it->state & ~(MF_GRAYED | MF_DISABLED)) | (flags & (MF_GRAYED | MF_DISABLED));
    return old;
}
RL_EXPORT("user32.dll", "EnableMenuItem", u_EnableMenuItem);

static BOOL WINAPI u_CheckMenuRadioItem(HMENU h, UINT first, UINT last, UINT check, UINT flags)
{
    for (UINT i = first; i <= last; i++) {
        struct mitem *it = find_item(h, i, flags, NULL, NULL);
        if (!it)
            continue;
        if (i == check)
            it->state |= MF_CHECKED;
        else
            it->state &= ~MF_CHECKED;
        it->type |= 0x200; /* MFT_RADIOCHECK */
    }
    return TRUE;
}
RL_EXPORT("user32.dll", "CheckMenuRadioItem", u_CheckMenuRadioItem);

static UINT WINAPI u_GetMenuState(HMENU h, UINT id, UINT flags)
{
    struct mitem *it = find_item(h, id, flags, NULL, NULL);
    if (!it)
        return (UINT)-1;
    if (it->sub) {
        struct menu *s = wh_get(it->sub, WH_MENU);
        return ((s ? (UINT)s->count : 0) << 8) | ((it->state | it->type | MF_POPUP) & 0xff);
    }
    return it->state | it->type;
}
RL_EXPORT("user32.dll", "GetMenuState", u_GetMenuState);

static int WINAPI u_GetMenuItemCount(HMENU h)
{
    struct menu *m = get_menu(h);
    return m ? m->count : -1;
}
RL_EXPORT("user32.dll", "GetMenuItemCount", u_GetMenuItemCount);

static UINT WINAPI u_GetMenuItemID(HMENU h, int pos)
{
    struct mitem *it = find_item(h, (UINT)pos, MF_BYPOSITION, NULL, NULL);
    return it && !it->sub ? it->id : (UINT)-1;
}
RL_EXPORT("user32.dll", "GetMenuItemID", u_GetMenuItemID);

static HMENU WINAPI u_GetSubMenu(HMENU h, int pos)
{
    struct mitem *it = find_item(h, (UINT)pos, MF_BYPOSITION, NULL, NULL);
    return it ? it->sub : NULL;
}
RL_EXPORT("user32.dll", "GetSubMenu", u_GetSubMenu);

static int menu_string(HMENU h, UINT id, void *buf, int max, UINT flags, int unicode)
{
    struct mitem *it = find_item(h, id, flags, NULL, NULL);
    if (!it)
        return 0;
    LPCWSTR t = it->text ? it->text : (LPCWSTR)u"";
    if (!buf)
        return (int)rl_wcslen(t);
    if (max <= 0)
        return 0;
    if (unicode) {
        rl_wcsncpy_z(buf, t, (size_t)max);
        return (int)rl_wcslen(buf);
    }
    return (int)rl_w2a(t, -1, buf, (size_t)max);
}

static int WINAPI u_GetMenuStringW(HMENU h, UINT id, LPWSTR b, int n, UINT f) { return menu_string(h, id, b, n, f, 1); }
RL_EXPORT("user32.dll", "GetMenuStringW", u_GetMenuStringW);
static int WINAPI u_GetMenuStringA(HMENU h, UINT id, LPSTR b, int n, UINT f) { return menu_string(h, id, b, n, f, 0); }
RL_EXPORT("user32.dll", "GetMenuStringA", u_GetMenuStringA);

static BOOL get_item_info(HMENU h, UINT item, BOOL bypos, MENUITEMINFOW *mi, int unicode)
{
    if (!mi || (mi->cbSize != sizeof(MENUITEMINFOW) && mi->cbSize != 44)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    struct mitem *it = find_item(h, item, bypos ? MF_BYPOSITION : 0, NULL, NULL);
    if (!it) {
        rl_set_last_error(1456 /* ERROR_MENU_ITEM_NOT_FOUND */);
        return FALSE;
    }
    if (mi->fMask & (MIIM_TYPE | MIIM_FTYPE))
        mi->fType = it->type;
    if (mi->fMask & MIIM_STATE)
        mi->fState = it->state;
    if (mi->fMask & MIIM_ID)
        mi->wID = it->id;
    if (mi->fMask & MIIM_SUBMENU)
        mi->hSubMenu = it->sub;
    if (mi->fMask & MIIM_CHECKMARKS) {
        mi->hbmpChecked = it->checked;
        mi->hbmpUnchecked = it->unchecked;
    }
    if (mi->fMask & MIIM_DATA)
        mi->dwItemData = it->data;
    if ((mi->fMask & MIIM_BITMAP) && mi->cbSize >= sizeof(MENUITEMINFOW))
        mi->hbmpItem = it->bitmap;
    if (mi->fMask & (MIIM_TYPE | MIIM_STRING)) {
        if ((mi->fMask & MIIM_TYPE) && (it->type & (MF_BITMAP | MF_SEPARATOR | MF_OWNERDRAW))) {
            if (it->type & MF_BITMAP)
                mi->dwTypeData = (LPWSTR)it->bitmap;
        } else {
            LPCWSTR t = it->text ? it->text : (LPCWSTR)u"";
            size_t len = rl_wcslen(t);
            if (!mi->dwTypeData || !mi->cch) {
                mi->cch = (UINT)len;
            } else if (unicode) {
                rl_wcsncpy_z(mi->dwTypeData, t, mi->cch);
                mi->cch = (UINT)rl_wcslen(mi->dwTypeData);
            } else {
                mi->cch = (UINT)rl_w2a(t, -1, (char *)mi->dwTypeData, mi->cch);
            }
        }
    }
    return TRUE;
}

static void apply_info(struct mitem *it, const MENUITEMINFOW *mi, int unicode)
{
    if (mi->fMask & (MIIM_TYPE | MIIM_FTYPE))
        it->type = mi->fType;
    if (mi->fMask & MIIM_STATE)
        it->state = mi->fState;
    if (mi->fMask & MIIM_ID)
        it->id = mi->wID;
    if (mi->fMask & MIIM_SUBMENU)
        it->sub = mi->hSubMenu;
    if (mi->fMask & MIIM_CHECKMARKS) {
        it->checked = mi->hbmpChecked;
        it->unchecked = mi->hbmpUnchecked;
    }
    if (mi->fMask & MIIM_DATA)
        it->data = mi->dwItemData;
    if ((mi->fMask & MIIM_BITMAP) && mi->cbSize >= sizeof(MENUITEMINFOW))
        it->bitmap = mi->hbmpItem;
    int text = (mi->fMask & MIIM_STRING) ||
               ((mi->fMask & MIIM_TYPE) && !(mi->fType & (MF_BITMAP | MF_SEPARATOR | MF_OWNERDRAW)));
    if (text) {
        free(it->text);
        it->text = NULL;
        if (mi->dwTypeData)
            it->text = unicode ? rl_wcsdup(mi->dwTypeData) : win_a2w_dup((LPCSTR)mi->dwTypeData);
    }
}

static int info_size_ok(const MENUITEMINFOW *mi)
{
    if (!mi || (mi->cbSize != sizeof(MENUITEMINFOW) && mi->cbSize != 44)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return 1;
}

static BOOL set_item_info(HMENU h, UINT item, BOOL bypos, const MENUITEMINFOW *mi, int unicode)
{
    if (!info_size_ok(mi))
        return FALSE;
    struct mitem *it = find_item(h, item, bypos ? MF_BYPOSITION : 0, NULL, NULL);
    if (!it) {
        rl_set_last_error(1456);
        return FALSE;
    }
    apply_info(it, mi, unicode);
    return TRUE;
}

static BOOL WINAPI u_GetMenuItemInfoW(HMENU h, UINT i, BOOL p, MENUITEMINFOW *mi) { return get_item_info(h, i, p, mi, 1); }
RL_EXPORT("user32.dll", "GetMenuItemInfoW", u_GetMenuItemInfoW);
static BOOL WINAPI u_GetMenuItemInfoA(HMENU h, UINT i, BOOL p, MENUITEMINFOA *mi) { return get_item_info(h, i, p, (MENUITEMINFOW *)mi, 0); }
RL_EXPORT("user32.dll", "GetMenuItemInfoA", u_GetMenuItemInfoA);
static BOOL WINAPI u_SetMenuItemInfoW(HMENU h, UINT i, BOOL p, const MENUITEMINFOW *mi) { return set_item_info(h, i, p, mi, 1); }
RL_EXPORT("user32.dll", "SetMenuItemInfoW", u_SetMenuItemInfoW);
static BOOL WINAPI u_SetMenuItemInfoA(HMENU h, UINT i, BOOL p, const MENUITEMINFOA *mi) { return set_item_info(h, i, p, (const MENUITEMINFOW *)mi, 0); }
RL_EXPORT("user32.dll", "SetMenuItemInfoA", u_SetMenuItemInfoA);

static BOOL insert_item_info(HMENU h, UINT item, BOOL bypos, const MENUITEMINFOW *mi, int unicode)
{
    struct menu *m = get_menu(h);
    if (!m || !info_size_ok(mi))
        return FALSE;
    int at = m->count;
    struct menu *owner = m;
    int p;
    if (item != (UINT)-1 && find_item(h, item, bypos ? MF_BYPOSITION : 0, &owner, &p)) {
        m = owner;
        at = p;
    }
    apply_info(insert_item(m, at), mi, unicode);
    return TRUE;
}

static BOOL WINAPI u_InsertMenuItemW(HMENU h, UINT i, BOOL p, const MENUITEMINFOW *mi) { return insert_item_info(h, i, p, mi, 1); }
RL_EXPORT("user32.dll", "InsertMenuItemW", u_InsertMenuItemW);
static BOOL WINAPI u_InsertMenuItemA(HMENU h, UINT i, BOOL p, const MENUITEMINFOA *mi) { return insert_item_info(h, i, p, (const MENUITEMINFOW *)mi, 0); }
RL_EXPORT("user32.dll", "InsertMenuItemA", u_InsertMenuItemA);

static BOOL WINAPI u_SetMenu(HWND hwnd, HMENU menu)
{
    struct win *w = win_get(hwnd);
    if (!w)
        return FALSE;
    if (w->style & WS_CHILD) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (menu && !get_menu(menu))
        return FALSE;
    w->id = (UINT_PTR)menu;
    return TRUE;
}
RL_EXPORT("user32.dll", "SetMenu", u_SetMenu);

static HMENU WINAPI u_GetMenu(HWND hwnd)
{
    struct win *w = win_get(hwnd);
    if (!w || (w->style & WS_CHILD))
        return NULL;
    return menu_is_valid((HMENU)w->id) ? (HMENU)w->id : NULL;
}
RL_EXPORT("user32.dll", "GetMenu", u_GetMenu);

static HMENU WINAPI u_GetSystemMenu(HWND hwnd, BOOL revert)
{
    static HMENU sys;
    if (!win_get(hwnd))
        return NULL;
    if (!sys || !menu_is_valid(sys))
        sys = new_menu(1);
    return revert ? NULL : sys;
}
RL_EXPORT("user32.dll", "GetSystemMenu", u_GetSystemMenu);

static BOOL WINAPI u_DrawMenuBar(HWND hwnd) { return win_get(hwnd) != NULL; }
RL_EXPORT("user32.dll", "DrawMenuBar", u_DrawMenuBar);

/* No menu can be clicked: TrackPopupMenu always reports no selection. */
static BOOL WINAPI u_TrackPopupMenu(HMENU h, UINT flags, int x, int y, int r, HWND hwnd, const RECT *rc)
{
    FIXME("TrackPopupMenu: no menu UI, nothing selected");
    return 0;
}
RL_EXPORT("user32.dll", "TrackPopupMenu", u_TrackPopupMenu);

static BOOL WINAPI u_TrackPopupMenuEx(HMENU h, UINT flags, int x, int y, HWND hwnd, void *p)
{
    return u_TrackPopupMenu(h, flags, x, y, 0, hwnd, NULL);
}
RL_EXPORT("user32.dll", "TrackPopupMenuEx", u_TrackPopupMenuEx);

static BOOL WINAPI u_SetMenuDefaultItem(HMENU h, UINT item, UINT bypos) { return menu_is_valid(h); }
RL_EXPORT("user32.dll", "SetMenuDefaultItem", u_SetMenuDefaultItem);
static UINT WINAPI u_GetMenuDefaultItem(HMENU h, UINT bypos, UINT flags) { return (UINT)-1; }
RL_EXPORT("user32.dll", "GetMenuDefaultItem", u_GetMenuDefaultItem);
static BOOL WINAPI u_HiliteMenuItem(HWND hwnd, HMENU h, UINT item, UINT flags) { return TRUE; }
RL_EXPORT("user32.dll", "HiliteMenuItem", u_HiliteMenuItem);
static BOOL WINAPI u_SetMenuItemBitmaps(HMENU h, UINT pos, UINT f, HBITMAP u, HBITMAP c) { return menu_is_valid(h); }
RL_EXPORT("user32.dll", "SetMenuItemBitmaps", u_SetMenuItemBitmaps);
static LONG WINAPI u_GetMenuCheckMarkDimensions(void) { return MAKELONG(13, 13); }
RL_EXPORT("user32.dll", "GetMenuCheckMarkDimensions", u_GetMenuCheckMarkDimensions);

/* Menu templates: the standard format (MF_END marks the last item of a
 * level) and MENUEX. */
static const BYTE *parse_menu_std(const BYTE *p, const BYTE *end, HMENU menu)
{
    for (;;) {
        if (p + 2 > end)
            return end;
        WORD flags;
        memcpy(&flags, p, 2);
        p += 2;
        WORD id = 0;
        if (!(flags & MF_POPUP)) {
            memcpy(&id, p, 2);
            p += 2;
        }
        const WCHAR *text = (const WCHAR *)p;
        WCHAR c;
        while (p + 2 <= end && (memcpy(&c, p, 2), c))
            p += 2;
        p += 2;
        UINT f = flags & ~MF_END & ~MF_POPUP;
        if (flags & MF_POPUP) {
            HMENU sub = new_menu(1);
            p = parse_menu_std(p, end, sub);
            insert_menu(menu, (UINT)-1, f | MF_POPUP, (UINT_PTR)sub, text);
        } else {
            if (!id && !*text && !(flags & ~MF_END))
                f |= MF_SEPARATOR;
            insert_menu(menu, (UINT)-1, f, id, text);
        }
        if (flags & MF_END)
            return p;
    }
}

static const BYTE *parse_menu_ex(const BYTE *base, const BYTE *p, const BYTE *end, HMENU menu)
{
    for (;;) {
        if (p + 14 > end)
            return end;
        DWORD type, state, id;
        WORD res;
        memcpy(&type, p, 4);
        memcpy(&state, p + 4, 4);
        memcpy(&id, p + 8, 4);
        memcpy(&res, p + 12, 2);
        p += 14;
        const WCHAR *text = (const WCHAR *)p;
        WCHAR c;
        while (p + 2 <= end && (memcpy(&c, p, 2), c))
            p += 2;
        p += 2;
        p = base + (((p - base) + 3) & ~3);
        MENUITEMINFOW mi = { sizeof mi, MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING, type, state, id };
        mi.dwTypeData = (LPWSTR)text;
        if (res & 1) {
            p += 4;   /* help id */
            HMENU sub = new_menu(1);
            p = parse_menu_ex(base, p, end, sub);
            mi.fMask |= MIIM_SUBMENU;
            mi.hSubMenu = sub;
        }
        insert_item_info(menu, (UINT)-1, FALSE, &mi, 1);
        if (res & 0x80)
            return p;
    }
}

static HMENU load_menu_template(const void *data, DWORD size)
{
    const BYTE *p = data, *end = p + size;
    WORD ver, off;
    memcpy(&ver, p, 2);
    memcpy(&off, p + 2, 2);
    HMENU menu = new_menu(0);
    if (ver == 0)
        parse_menu_std(p + 4 + off, end, menu);
    else if (ver == 1)
        parse_menu_ex(p, p + 4 + off, end, menu);
    return menu;
}

static HMENU WINAPI u_LoadMenuW(HINSTANCE hinst, LPCWSTR name)
{
    DWORD size;
    const void *data = win_find_resource(hinst, WIN_RES(RT_MENU_), name, &size);
    if (!data) {
        DEBUG("LoadMenu: no resource, returning an empty menu");
        return new_menu(0);
    }
    return load_menu_template(data, size);
}
RL_EXPORT("user32.dll", "LoadMenuW", u_LoadMenuW);

static HMENU WINAPI u_LoadMenuA(HINSTANCE hinst, LPCSTR name)
{
    WCHAR *w = win_a2w_dup(name);
    HMENU m = u_LoadMenuW(hinst, w);
    if (!IS_INTRESOURCE(w))
        free(w);
    return m;
}
RL_EXPORT("user32.dll", "LoadMenuA", u_LoadMenuA);

static HMENU WINAPI u_LoadMenuIndirectW(const void *tmpl) { return tmpl ? load_menu_template(tmpl, 1u << 20) : NULL; }
RL_EXPORT("user32.dll", "LoadMenuIndirectW", u_LoadMenuIndirectW);
RL_EXPORT("user32.dll", "LoadMenuIndirectA", u_LoadMenuIndirectW);

/* ==================================================================== */
/* Icons and cursors                                                     */
/* ==================================================================== */

struct icon {
    int cursor, shared;
    HINSTANCE inst;
    uintptr_t id;
    WCHAR *name;
    int w, h;
    POINT hot;
};

static HICON find_or_load_icon(HINSTANCE inst, LPCWSTR name, int cursor, int cx, int cy, int shared)
{
    if (!name)
        return NULL;
    if (shared) {
        void *obj;
        HANDLE h;
        for (int i = wh_next(WH_ICON, 0, &obj, &h); i > 0; i = wh_next(WH_ICON, i, &obj, &h)) {
            struct icon *ic = obj;
            if (ic->shared && ic->cursor == cursor && ic->inst == inst &&
                (IS_INTRESOURCE(name) ? ic->id == (uintptr_t)name : ic->name && !rl_wcsicmp(ic->name, name)))
                return h;
        }
    }
    struct icon *ic = calloc(1, sizeof *ic);
    ic->cursor = cursor;
    ic->shared = shared;
    ic->inst = inst;
    if (IS_INTRESOURCE(name))
        ic->id = (uintptr_t)name;
    else
        ic->name = rl_wcsdup(name);
    ic->w = cx > 0 ? cx : 32;
    ic->h = cy > 0 ? cy : 32;
    return wh_alloc(ic, WH_ICON);
}

static HICON WINAPI u_LoadIconW(HINSTANCE inst, LPCWSTR name) { return find_or_load_icon(inst, name, 0, 32, 32, 1); }
RL_EXPORT("user32.dll", "LoadIconW", u_LoadIconW);

static HICON WINAPI u_LoadIconA(HINSTANCE inst, LPCSTR name)
{
    WCHAR *w = win_a2w_dup(name);
    HICON h = find_or_load_icon(inst, w, 0, 32, 32, 1);
    if (!IS_INTRESOURCE(w))
        free(w);
    return h;
}
RL_EXPORT("user32.dll", "LoadIconA", u_LoadIconA);

static HCURSOR WINAPI u_LoadCursorW(HINSTANCE inst, LPCWSTR name) { return find_or_load_icon(inst, name, 1, 32, 32, 1); }
RL_EXPORT("user32.dll", "LoadCursorW", u_LoadCursorW);

static HCURSOR WINAPI u_LoadCursorA(HINSTANCE inst, LPCSTR name)
{
    WCHAR *w = win_a2w_dup(name);
    HCURSOR h = find_or_load_icon(inst, w, 1, 32, 32, 1);
    if (!IS_INTRESOURCE(w))
        free(w);
    return h;
}
RL_EXPORT("user32.dll", "LoadCursorA", u_LoadCursorA);

static HCURSOR WINAPI u_LoadCursorFromFileW(LPCWSTR name) { return find_or_load_icon(NULL, name, 1, 32, 32, 0); }
RL_EXPORT("user32.dll", "LoadCursorFromFileW", u_LoadCursorFromFileW);

static HICON WINAPI u_CreateIcon(HINSTANCE inst, int w, int h, BYTE planes, BYTE bpp, const BYTE *and_bits, const BYTE *xor_bits)
{
    return find_or_load_icon(inst, WIN_RES(1), 0, w, h, 0);
}
RL_EXPORT("user32.dll", "CreateIcon", u_CreateIcon);

static HCURSOR WINAPI u_CreateCursor(HINSTANCE inst, int hx, int hy, int w, int h, const void *and_bits, const void *xor_bits)
{
    HCURSOR c = find_or_load_icon(inst, WIN_RES(1), 1, w, h, 0);
    struct icon *ic = wh_get(c, WH_ICON);
    if (ic)
        ic->hot = (POINT){ hx, hy };
    return c;
}
RL_EXPORT("user32.dll", "CreateCursor", u_CreateCursor);

typedef struct { BOOL fIcon; DWORD xHotspot, yHotspot; HBITMAP hbmMask, hbmColor; } ICONINFO;

static HICON WINAPI u_CreateIconIndirect(const ICONINFO *ii)
{
    if (!ii)
        return NULL;
    struct gdi_bitmap *b = gdi_get_bitmap(ii->hbmColor ? ii->hbmColor : ii->hbmMask);
    HICON h = find_or_load_icon(NULL, WIN_RES(1), !ii->fIcon, b ? b->width : 32, b ? b->height : 32, 0);
    struct icon *ic = wh_get(h, WH_ICON);
    if (ic)
        ic->hot = (POINT){ (LONG)ii->xHotspot, (LONG)ii->yHotspot };
    return h;
}
RL_EXPORT("user32.dll", "CreateIconIndirect", u_CreateIconIndirect);

static BOOL WINAPI u_GetIconInfo(HICON h, ICONINFO *ii)
{
    struct icon *ic = wh_get(h, WH_ICON);
    if (!ic || !ii) {
        rl_set_last_error(ERROR_INVALID_CURSOR_HANDLE);
        return FALSE;
    }
    typedef HBITMAP (WINAPI *cb_t)(int, int, UINT, UINT, const void *);
    cb_t cb = (cb_t)rl_builtin_lookup("gdi32.dll", "CreateBitmap", 0)->addr;
    ii->fIcon = !ic->cursor;
    ii->xHotspot = ic->cursor ? (DWORD)ic->hot.x : (DWORD)ic->w / 2;
    ii->yHotspot = ic->cursor ? (DWORD)ic->hot.y : (DWORD)ic->h / 2;
    ii->hbmMask = cb(ic->w, ic->h, 1, 1, NULL);
    ii->hbmColor = cb(ic->w, ic->h, 1, 32, NULL);
    return TRUE;
}
RL_EXPORT("user32.dll", "GetIconInfo", u_GetIconInfo);

static BOOL WINAPI u_DestroyIcon(HICON h)
{
    struct icon *ic = wh_get(h, WH_ICON);
    if (!ic) {
        rl_set_last_error(ERROR_INVALID_CURSOR_HANDLE);
        return FALSE;
    }
    if (!ic->shared) {
        wh_free(h);
        free(ic->name);
        free(ic);
    }
    return TRUE;
}
RL_EXPORT("user32.dll", "DestroyIcon", u_DestroyIcon);
RL_EXPORT("user32.dll", "DestroyCursor", u_DestroyIcon);

static HICON WINAPI u_CopyIcon(HICON h)
{
    struct icon *ic = wh_get(h, WH_ICON);
    if (!ic)
        return NULL;
    HICON c = find_or_load_icon(ic->inst, WIN_RES(1), ic->cursor, ic->w, ic->h, 0);
    struct icon *n = wh_get(c, WH_ICON);
    if (n)
        n->hot = ic->hot;
    return c;
}
RL_EXPORT("user32.dll", "CopyIcon", u_CopyIcon);

static BOOL WINAPI u_DrawIcon(HDC hdc, int x, int y, HICON h) { return wh_get(h, WH_ICON) != NULL; }
RL_EXPORT("user32.dll", "DrawIcon", u_DrawIcon);
static BOOL WINAPI u_DrawIconEx(HDC hdc, int x, int y, HICON h, int cx, int cy, UINT step, HBRUSH b, UINT f)
{
    return wh_get(h, WH_ICON) != NULL;
}
RL_EXPORT("user32.dll", "DrawIconEx", u_DrawIconEx);
static BOOL WINAPI u_SetSystemCursor(HCURSOR c, DWORD id) { return TRUE; }
RL_EXPORT("user32.dll", "SetSystemCursor", u_SetSystemCursor);

/* ---- Images ---- */

#define IMAGE_BITMAP 0
#define IMAGE_ICON 1
#define IMAGE_CURSOR 2
#define LR_LOADFROMFILE 0x0010
#define LR_SHARED 0x8000

static HBITMAP load_bitmap_file(LPCWSTR path)
{
    char host[1024];
    if (rl_path_to_host_w(path, host, sizeof host))
        return NULL;
    FILE *f = fopen(host, "rb");
    if (!f) {
        rl_set_last_error(ERROR_FILE_NOT_FOUND);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    HBITMAP h = NULL;
    if (n > 14 + 40) {
        BYTE *data = malloc((size_t)n);
        if (fread(data, 1, (size_t)n, f) == (size_t)n && data[0] == 'B' && data[1] == 'M') {
            DWORD off;
            memcpy(&off, data + 10, 4);
            const BITMAPINFO *bmi = (const BITMAPINFO *)(data + 14);
            /* gdi_create_dib_from_packed expects the bits right after the
             * colour table, which is where the file's bfOffBits points in
             * practice. */
            (void)off;
            h = gdi_create_dib_from_packed(bmi, (DWORD)n - 14);
        }
        free(data);
    }
    fclose(f);
    return h;
}

static HANDLE load_image(HINSTANCE inst, LPCWSTR name, UINT type, int cx, int cy, UINT flags)
{
    switch (type) {
    case IMAGE_BITMAP: {
        if (flags & LR_LOADFROMFILE)
            return load_bitmap_file(name);
        DWORD size;
        const void *data = inst ? win_find_resource(inst, WIN_RES(RT_BITMAP_), name, &size) : NULL;
        if (data)
            return gdi_create_dib_from_packed(data, size);
        if (!inst) {
            /* OBM_* system bitmaps: a small stand-in. */
            typedef HBITMAP (WINAPI *cb_t)(int, int, UINT, UINT, const void *);
            return ((cb_t)rl_builtin_lookup("gdi32.dll", "CreateBitmap", 0)->addr)(16, 16, 1, 32, NULL);
        }
        return NULL;
    }
    case IMAGE_ICON: case IMAGE_CURSOR:
        return find_or_load_icon(inst, name, type == IMAGE_CURSOR, cx, cy, (flags & LR_SHARED) != 0 || !inst);
    }
    rl_set_last_error(ERROR_INVALID_PARAMETER);
    return NULL;
}

static HANDLE WINAPI u_LoadImageW(HINSTANCE inst, LPCWSTR name, UINT type, int cx, int cy, UINT flags)
{
    return load_image(inst, name, type, cx, cy, flags);
}
RL_EXPORT("user32.dll", "LoadImageW", u_LoadImageW);

static HANDLE WINAPI u_LoadImageA(HINSTANCE inst, LPCSTR name, UINT type, int cx, int cy, UINT flags)
{
    WCHAR *w = win_a2w_dup(name);
    HANDLE h = load_image(inst, w, type, cx, cy, flags);
    if (!IS_INTRESOURCE(w))
        free(w);
    return h;
}
RL_EXPORT("user32.dll", "LoadImageA", u_LoadImageA);

static HBITMAP WINAPI u_LoadBitmapW(HINSTANCE inst, LPCWSTR name) { return load_image(inst, name, IMAGE_BITMAP, 0, 0, 0); }
RL_EXPORT("user32.dll", "LoadBitmapW", u_LoadBitmapW);

static HBITMAP WINAPI u_LoadBitmapA(HINSTANCE inst, LPCSTR name)
{
    WCHAR *w = win_a2w_dup(name);
    HBITMAP h = load_image(inst, w, IMAGE_BITMAP, 0, 0, 0);
    if (!IS_INTRESOURCE(w))
        free(w);
    return h;
}
RL_EXPORT("user32.dll", "LoadBitmapA", u_LoadBitmapA);

/* ---- Strings ---- */

static int load_string(HINSTANCE inst, UINT id, LPCWSTR *out)
{
    DWORD size;
    const BYTE *block = win_find_resource(inst, WIN_RES(RT_STRING_), WIN_RES((id >> 4) + 1), &size);
    if (!block)
        return -1;
    const BYTE *p = block, *end = block + size;
    for (UINT i = 0; i < (id & 15); i++) {
        if (p + 2 > end)
            return -1;
        WORD n;
        memcpy(&n, p, 2);
        p += 2 + 2u * n;
    }
    if (p + 2 > end)
        return -1;
    WORD n;
    memcpy(&n, p, 2);
    if (p + 2 + 2u * n > end)
        return -1;
    *out = (LPCWSTR)(p + 2);
    return n;
}

static int WINAPI u_LoadStringW(HINSTANCE inst, UINT id, LPWSTR buf, int max)
{
    LPCWSTR s;
    int n = load_string(inst, id, &s);
    if (!buf)
        return 0;
    if (max == 0) {
        /* The buffer receives a pointer to the read-only resource. */
        if (n <= 0)
            return 0;
        *(LPCWSTR *)buf = s;
        return n;
    }
    if (n <= 0) {
        buf[0] = 0;
        if (n < 0)
            rl_set_last_error(ERROR_RESOURCE_NAME_NOT_FOUND);
        return 0;
    }
    if (n > max - 1)
        n = max - 1;
    memcpy(buf, s, (size_t)n * sizeof(WCHAR));
    buf[n] = 0;
    return n;
}
RL_EXPORT("user32.dll", "LoadStringW", u_LoadStringW);

static int WINAPI u_LoadStringA(HINSTANCE inst, UINT id, LPSTR buf, int max)
{
    LPCWSTR s;
    int n = load_string(inst, id, &s);
    if (!buf || max <= 0)
        return 0;
    if (n <= 0) {
        buf[0] = 0;
        return 0;
    }
    return (int)rl_w2a(s, n, buf, (size_t)max);
}
RL_EXPORT("user32.dll", "LoadStringA", u_LoadStringA);

/* ==================================================================== */
/* Clipboard                                                             */
/* ==================================================================== */

#define CF_TEXT 1
#define CF_OEMTEXT 7
#define CF_UNICODETEXT 13
#define GMEM_MOVEABLE 2

static int clip_open;
static HWND clip_owner, clip_opener;
static struct { UINT fmt; HANDLE h; } clips[32];
static int nclips;
static DWORD clip_seq;

typedef HANDLE (WINAPI *galloc_t)(UINT, SIZE_T);
typedef void *(WINAPI *glock_t)(HANDLE);
typedef BOOL (WINAPI *gunlock_t)(HANDLE);
typedef HANDLE (WINAPI *gfree_t)(HANDLE);

static void *k32(const char *name)
{
    const struct rl_export *e = rl_builtin_lookup("kernel32.dll", name, 0);
    return e ? e->addr : NULL;
}

static BOOL WINAPI u_OpenClipboard(HWND hwnd)
{
    if (clip_open && clip_opener != hwnd) {
        rl_set_last_error(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    clip_open = 1;
    clip_opener = hwnd;
    return TRUE;
}
RL_EXPORT("user32.dll", "OpenClipboard", u_OpenClipboard);

static BOOL WINAPI u_CloseClipboard(void)
{
    if (!clip_open) {
        rl_set_last_error(ERROR_CLIPBOARD_NOT_OPEN);
        return FALSE;
    }
    clip_open = 0;
    clip_opener = NULL;
    return TRUE;
}
RL_EXPORT("user32.dll", "CloseClipboard", u_CloseClipboard);

static BOOL WINAPI u_EmptyClipboard(void)
{
    if (!clip_open) {
        rl_set_last_error(ERROR_CLIPBOARD_NOT_OPEN);
        return FALSE;
    }
    gfree_t gf = (gfree_t)k32("GlobalFree");
    for (int i = 0; i < nclips; i++)
        if (gf && clips[i].h)
            gf(clips[i].h);
    nclips = 0;
    clip_owner = clip_opener;
    clip_seq++;
    return TRUE;
}
RL_EXPORT("user32.dll", "EmptyClipboard", u_EmptyClipboard);

static int clip_find(UINT fmt)
{
    for (int i = 0; i < nclips; i++)
        if (clips[i].fmt == fmt)
            return i;
    return -1;
}

static HANDLE WINAPI u_SetClipboardData(UINT fmt, HANDLE h)
{
    if (!clip_open) {
        rl_set_last_error(ERROR_CLIPBOARD_NOT_OPEN);
        return NULL;
    }
    int i = clip_find(fmt);
    if (i < 0) {
        if (nclips == 32)
            return NULL;
        i = nclips++;
    } else {
        gfree_t gf = (gfree_t)k32("GlobalFree");
        if (gf && clips[i].h && clips[i].h != h)
            gf(clips[i].h);
    }
    clips[i].fmt = fmt;
    clips[i].h = h;
    /* The other text format is derived again on demand. */
    int other = clip_find(fmt == CF_UNICODETEXT ? CF_TEXT : fmt == CF_TEXT ? CF_UNICODETEXT : 0);
    if (other >= 0 && (fmt == CF_TEXT || fmt == CF_UNICODETEXT)) {
        gfree_t gf = (gfree_t)k32("GlobalFree");
        if (gf && clips[other].h)
            gf(clips[other].h);
        clips[other] = clips[--nclips];
    }
    clip_seq++;
    return h;
}
RL_EXPORT("user32.dll", "SetClipboardData", u_SetClipboardData);

static HANDLE synth_text(UINT want)
{
    galloc_t ga = (galloc_t)k32("GlobalAlloc");
    glock_t gl = (glock_t)k32("GlobalLock");
    gunlock_t gu = (gunlock_t)k32("GlobalUnlock");
    if (!ga || !gl || !gu)
        return NULL;
    if (want == CF_TEXT || want == CF_OEMTEXT) {
        int i = clip_find(CF_UNICODETEXT);
        if (i < 0)
            return NULL;
        const WCHAR *w = gl(clips[i].h);
        if (!w)
            return NULL;
        size_t n = rl_wcslen(w);
        HANDLE h = ga(GMEM_MOVEABLE, n * 2 + 1);
        char *a = h ? gl(h) : NULL;
        if (a)
            rl_w2a(w, (int)n, a, n * 2 + 1);
        gu(clips[i].h);
        if (h)
            gu(h);
        return h;
    }
    int i = clip_find(CF_TEXT);
    if (i < 0)
        i = clip_find(CF_OEMTEXT);
    if (i < 0)
        return NULL;
    const char *a = gl(clips[i].h);
    if (!a)
        return NULL;
    size_t n = strlen(a);
    HANDLE h = ga(GMEM_MOVEABLE, (n + 1) * sizeof(WCHAR));
    WCHAR *w = h ? gl(h) : NULL;
    if (w)
        rl_a2w(a, (int)n, w, n + 1);
    gu(clips[i].h);
    if (h)
        gu(h);
    return h;
}

static HANDLE WINAPI u_GetClipboardData(UINT fmt)
{
    if (!clip_open) {
        rl_set_last_error(ERROR_CLIPBOARD_NOT_OPEN);
        return NULL;
    }
    int i = clip_find(fmt);
    if (i >= 0)
        return clips[i].h;
    if (fmt == CF_TEXT || fmt == CF_OEMTEXT || fmt == CF_UNICODETEXT) {
        HANDLE h = synth_text(fmt);
        if (h && nclips < 32) {
            clips[nclips].fmt = fmt;
            clips[nclips++].h = h;
        }
        return h;
    }
    return NULL;
}
RL_EXPORT("user32.dll", "GetClipboardData", u_GetClipboardData);

static BOOL WINAPI u_IsClipboardFormatAvailable(UINT fmt)
{
    if (clip_find(fmt) >= 0)
        return TRUE;
    if (fmt == CF_TEXT || fmt == CF_OEMTEXT)
        return clip_find(CF_UNICODETEXT) >= 0;
    if (fmt == CF_UNICODETEXT)
        return clip_find(CF_TEXT) >= 0;
    return FALSE;
}
RL_EXPORT("user32.dll", "IsClipboardFormatAvailable", u_IsClipboardFormatAvailable);

static int WINAPI u_CountClipboardFormats(void) { return nclips; }
RL_EXPORT("user32.dll", "CountClipboardFormats", u_CountClipboardFormats);

static UINT WINAPI u_EnumClipboardFormats(UINT fmt)
{
    if (!clip_open) {
        rl_set_last_error(ERROR_CLIPBOARD_NOT_OPEN);
        return 0;
    }
    rl_set_last_error(ERROR_SUCCESS);
    if (!fmt)
        return nclips ? clips[0].fmt : 0;
    int i = clip_find(fmt);
    return i >= 0 && i + 1 < nclips ? clips[i + 1].fmt : 0;
}
RL_EXPORT("user32.dll", "EnumClipboardFormats", u_EnumClipboardFormats);

static HWND WINAPI u_GetClipboardOwner(void) { return clip_owner; }
RL_EXPORT("user32.dll", "GetClipboardOwner", u_GetClipboardOwner);
static HWND WINAPI u_GetOpenClipboardWindow(void) { return clip_open ? clip_opener : NULL; }
RL_EXPORT("user32.dll", "GetOpenClipboardWindow", u_GetOpenClipboardWindow);
static DWORD WINAPI u_GetClipboardSequenceNumber(void) { return clip_seq; }
RL_EXPORT("user32.dll", "GetClipboardSequenceNumber", u_GetClipboardSequenceNumber);

static UINT WINAPI u_RegisterClipboardFormatW(LPCWSTR name) { return name ? win_atom_add(name) : 0; }
RL_EXPORT("user32.dll", "RegisterClipboardFormatW", u_RegisterClipboardFormatW);

static UINT WINAPI u_RegisterClipboardFormatA(LPCSTR name)
{
    WCHAR *w = win_a2w_dup(name);
    UINT r = w ? win_atom_add(w) : 0;
    free(w);
    return r;
}
RL_EXPORT("user32.dll", "RegisterClipboardFormatA", u_RegisterClipboardFormatA);

static int WINAPI u_GetClipboardFormatNameW(UINT fmt, LPWSTR buf, int max)
{
    LPCWSTR n = win_atom_name((ATOM)fmt);
    if (!n || !buf || max <= 0)
        return 0;
    rl_wcsncpy_z(buf, n, (size_t)max);
    return (int)rl_wcslen(buf);
}
RL_EXPORT("user32.dll", "GetClipboardFormatNameW", u_GetClipboardFormatNameW);

static int WINAPI u_GetClipboardFormatNameA(UINT fmt, LPSTR buf, int max)
{
    LPCWSTR n = win_atom_name((ATOM)fmt);
    if (!n || !buf || max <= 0)
        return 0;
    return (int)rl_w2a(n, -1, buf, (size_t)max);
}
RL_EXPORT("user32.dll", "GetClipboardFormatNameA", u_GetClipboardFormatNameA);

/* ==================================================================== */
/* Hot keys                                                              */
/* ==================================================================== */

static BOOL WINAPI u_RegisterHotKey(HWND hwnd, int id, UINT mods, UINT vk)
{
    TRACE("RegisterHotKey(%p, %d, %#x, %#x)", hwnd, id, mods, vk);
    return TRUE;
}
RL_EXPORT("user32.dll", "RegisterHotKey", u_RegisterHotKey);

static BOOL WINAPI u_UnregisterHotKey(HWND hwnd, int id) { return TRUE; }
RL_EXPORT("user32.dll", "UnregisterHotKey", u_UnregisterHotKey);

/* ==================================================================== */
/* System metrics and parameters                                         */
/* ==================================================================== */

static int WINAPI u_GetSystemMetrics(int index)
{
    int sw, sh;
    win_screen_size(&sw, &sh);
    switch (index) {
    case 0: /* SM_CXSCREEN */ case 16: /* SM_CXFULLSCREEN */ case 61: /* SM_CXMAXIMIZED */
    case 78: /* SM_CXVIRTUALSCREEN */
        return sw;
    case 1: /* SM_CYSCREEN */ case 17: /* SM_CYFULLSCREEN */ case 62: /* SM_CYMAXIMIZED */
    case 79: /* SM_CYVIRTUALSCREEN */
        return sh;
    case 59: /* SM_CXMAXTRACK */ return sw + 12;
    case 60: /* SM_CYMAXTRACK */ return sh + 12;
    case 76: case 77: /* SM_X/YVIRTUALSCREEN */ return 0;
    case 2: /* SM_CXVSCROLL */ case 3: /* SM_CYHSCROLL */ case 20: case 21: case 9: case 10:
        return 16;
    case 4: /* SM_CYCAPTION */ case 5: case 6: /* SM_CX/CYBORDER */ case 7: case 8: /* DLGFRAME */
    case 15: /* SM_CYMENU */ case 32: case 33: /* SM_CX/CYFRAME */ case 45: case 46: /* EDGE */
    case 51: /* SM_CYSMCAPTION */ case 18: /* SM_CYKANJIWINDOW */
        return 0;
    case 11: case 12: /* SM_CXICON */ case 13: case 14: /* SM_CXCURSOR */ return 32;
    case 49: case 50: /* SM_CXSMICON */ return 16;
    case 19: /* SM_MOUSEPRESENT */ return 1;
    case 22: /* SM_DEBUG */ case 23: /* SM_SWAPBUTTON */ return 0;
    case 28: case 29: /* SM_CXMIN, SM_CYMIN */ return 1;
    case 34: case 35: /* SM_CXMINTRACK */ return 1;
    case 36: case 37: /* SM_CXDOUBLECLK */ return 4;
    case 38: case 39: /* SM_CXICONSPACING */ return 75;
    case 42: /* SM_DBCSENABLED */ case 74: /* SM_MIDEASTENABLED */ case 73: /* SM_SLOWMACHINE */ return 0;
    case 43: /* SM_CMOUSEBUTTONS */ return 3;
    case 47: case 48: /* SM_CXMINSPACING */ return 160;
    case 52: case 53: /* SM_CXSMSIZE */ return 16;
    case 54: case 55: /* SM_CXMENUSIZE */ return 18;
    case 56: /* SM_ARRANGE */ return 8;
    case 57: /* SM_CXMINIMIZED */ return 160;
    case 58: /* SM_CYMINIMIZED */ return 24;
    case 63: /* SM_NETWORK */ return 3;
    case 67: /* SM_CLEANBOOT */ return 0;
    case 68: case 69: /* SM_CXDRAG */ return 4;
    case 70: /* SM_SHOWSOUNDS */ return 0;
    case 71: case 72: /* SM_CXMENUCHECK */ return 13;
    case 75: /* SM_MOUSEWHEELPRESENT */ return 1;
    case 80: /* SM_CMONITORS */ return 1;
    case 81: /* SM_SAMEDISPLAYFORMAT */ return 1;
    case 0x1000: /* SM_REMOTESESSION */ return 0;
    }
    return 0;
}
RL_EXPORT("user32.dll", "GetSystemMetrics", u_GetSystemMetrics);

#define SPI_GETMOUSE 0x0003
#define SPI_SETMOUSE 0x0004
#define SPI_GETKEYBOARDSPEED 0x000A
#define SPI_GETSCREENSAVETIMEOUT 0x000E
#define SPI_SETSCREENSAVETIMEOUT 0x000F
#define SPI_GETSCREENSAVEACTIVE 0x0010
#define SPI_SETSCREENSAVEACTIVE 0x0011
#define SPI_GETKEYBOARDDELAY 0x0016
#define SPI_GETICONTITLELOGFONT 0x001F
#define SPI_GETDRAGFULLWINDOWS 0x0026
#define SPI_GETNONCLIENTMETRICS 0x0029
#define SPI_GETWORKAREA 0x0030
#define SPI_GETFILTERKEYS 0x0032
#define SPI_SETFILTERKEYS 0x0033
#define SPI_GETTOGGLEKEYS 0x0034
#define SPI_SETTOGGLEKEYS 0x0035
#define SPI_GETSTICKYKEYS 0x003A
#define SPI_SETSTICKYKEYS 0x003B
#define SPI_GETLOWPOWERACTIVE 0x0053
#define SPI_GETPOWEROFFACTIVE 0x0054
#define SPI_SETLOWPOWERACTIVE 0x0055
#define SPI_SETPOWEROFFACTIVE 0x0056
#define SPI_GETWHEELSCROLLLINES 0x0068
#define SPI_GETMENUSHOWDELAY 0x006A
#define SPI_GETMOUSESPEED 0x0070
#define SPI_SETMOUSESPEED 0x0071
#define SPI_GETSCREENREADER 0x0046
#define SPI_GETFOREGROUNDLOCKTIMEOUT 0x2000
#define SPI_SETFOREGROUNDLOCKTIMEOUT 0x2001

static int mouse_params[3] = { 6, 10, 1 };
static int mouse_speed = 10;
static BOOL screensaver_active = FALSE;
static DWORD sticky_flags = 0x1fe, toggle_flags = 0x1fe, filter_flags = 0x7e;

static BOOL spi(UINT action, UINT uparam, void *pv, UINT winini, int unicode)
{
    int sw, sh;
    switch (action) {
    case SPI_GETMOUSE:
        if (!pv) return FALSE;
        memcpy(pv, mouse_params, sizeof mouse_params);
        return TRUE;
    case SPI_SETMOUSE:
        if (!pv) return FALSE;
        memcpy(mouse_params, pv, sizeof mouse_params);
        return TRUE;
    case SPI_GETMOUSESPEED:
        if (!pv) return FALSE;
        *(int *)pv = mouse_speed;
        return TRUE;
    case SPI_SETMOUSESPEED:
        mouse_speed = (int)(uintptr_t)pv;
        return TRUE;
    case SPI_GETSCREENSAVEACTIVE:
        if (!pv) return FALSE;
        *(BOOL *)pv = screensaver_active;
        return TRUE;
    case SPI_SETSCREENSAVEACTIVE:
        screensaver_active = uparam != 0;
        return TRUE;
    case SPI_GETSCREENSAVETIMEOUT:
        if (!pv) return FALSE;
        *(int *)pv = 0;
        return TRUE;
    case SPI_SETSCREENSAVETIMEOUT: case SPI_SETLOWPOWERACTIVE: case SPI_SETPOWEROFFACTIVE:
    case SPI_SETFOREGROUNDLOCKTIMEOUT:
        return TRUE;
    case SPI_GETLOWPOWERACTIVE: case SPI_GETPOWEROFFACTIVE: case SPI_GETSCREENREADER:
        if (!pv) return FALSE;
        *(BOOL *)pv = FALSE;
        return TRUE;
    case SPI_GETKEYBOARDSPEED:
        if (!pv) return FALSE;
        *(int *)pv = 31;
        return TRUE;
    case SPI_GETKEYBOARDDELAY:
        if (!pv) return FALSE;
        *(int *)pv = 1;
        return TRUE;
    case SPI_GETWHEELSCROLLLINES:
        if (!pv) return FALSE;
        *(UINT *)pv = 3;
        return TRUE;
    case SPI_GETMENUSHOWDELAY:
        if (!pv) return FALSE;
        *(int *)pv = 400;
        return TRUE;
    case SPI_GETDRAGFULLWINDOWS:
        if (!pv) return FALSE;
        *(BOOL *)pv = TRUE;
        return TRUE;
    case SPI_GETFOREGROUNDLOCKTIMEOUT:
        if (!pv) return FALSE;
        *(DWORD *)pv = 0;
        return TRUE;
    case SPI_GETWORKAREA:
        if (!pv) return FALSE;
        win_screen_size(&sw, &sh);
        *(RECT *)pv = (RECT){ 0, 0, sw, sh };
        return TRUE;
    case SPI_GETSTICKYKEYS: case SPI_GETTOGGLEKEYS:
        if (!pv) return FALSE;
        ((DWORD *)pv)[1] = action == SPI_GETSTICKYKEYS ? sticky_flags : toggle_flags;
        return TRUE;
    case SPI_SETSTICKYKEYS: case SPI_SETTOGGLEKEYS:
        if (!pv) return FALSE;
        if (action == SPI_SETSTICKYKEYS)
            sticky_flags = ((DWORD *)pv)[1];
        else
            toggle_flags = ((DWORD *)pv)[1];
        return TRUE;
    case SPI_GETFILTERKEYS:
        if (!pv) return FALSE;
        memset((DWORD *)pv + 1, 0, 20);
        ((DWORD *)pv)[1] = filter_flags;
        return TRUE;
    case SPI_SETFILTERKEYS:
        if (!pv) return FALSE;
        filter_flags = ((DWORD *)pv)[1];
        return TRUE;
    case SPI_GETICONTITLELOGFONT: {
        if (!pv) return FALSE;
        HFONT f = gdi_default_font();
        typedef int (WINAPI *go_t)(HGDIOBJ, int, void *);
        go_t go = (go_t)rl_builtin_lookup("gdi32.dll", unicode ? "GetObjectW" : "GetObjectA", 0)->addr;
        go(f, unicode ? (int)sizeof(LOGFONTW) : (int)sizeof(LOGFONTA), pv);
        return TRUE;
    }
    case SPI_GETNONCLIENTMETRICS: {
        if (!pv) return FALSE;
        UINT size = *(UINT *)pv;
        memset((BYTE *)pv + 4, 0, size > 4 ? size - 4 : 0);
        return TRUE;
    }
    }
    FIXME("SystemParametersInfo action %#x", action);
    rl_set_last_error(ERROR_INVALID_PARAMETER);
    return FALSE;
}

static BOOL WINAPI u_SystemParametersInfoW(UINT a, UINT u, void *pv, UINT w) { return spi(a, u, pv, w, 1); }
RL_EXPORT("user32.dll", "SystemParametersInfoW", u_SystemParametersInfoW);
static BOOL WINAPI u_SystemParametersInfoA(UINT a, UINT u, void *pv, UINT w) { return spi(a, u, pv, w, 0); }
RL_EXPORT("user32.dll", "SystemParametersInfoA", u_SystemParametersInfoA);

/* ---- System colours (the Windows 2000 "Standard" scheme) ---- */

static const COLORREF sys_colors[31] = {
    0xc8d0d4, 0xa56e3a, 0x6a240a, 0x808080, 0xc8d0d4, 0xffffff, 0x000000, 0x000000, 0x000000, 0xffffff,
    0xc8d0d4, 0xc8d0d4, 0x808080, 0x6a240a, 0xffffff, 0xc8d0d4, 0x808080, 0x808080, 0x000000, 0xc8d0d4,
    0xffffff, 0x404040, 0xc8d0d4, 0x000000, 0xe1ffff, 0xb5b5b5, 0x800000, 0xf0caa6, 0xc0c0c0, 0x6a240a,
    0xc8d0d4,
};

static DWORD WINAPI u_GetSysColor(int i) { return i >= 0 && i < 31 ? sys_colors[i] : 0; }
RL_EXPORT("user32.dll", "GetSysColor", u_GetSysColor);

static HBRUSH WINAPI u_GetSysColorBrush(int i)
{
    static HBRUSH brushes[31];
    if (i < 0 || i >= 31)
        return NULL;
    if (!brushes[i]) {
        typedef HBRUSH (WINAPI *csb_t)(COLORREF);
        brushes[i] = ((csb_t)rl_builtin_lookup("gdi32.dll", "CreateSolidBrush", 0)->addr)(sys_colors[i]);
        struct gdi_hdr *h = wh_get(brushes[i], WH_BRUSH);
        if (h)
            h->stock = 1;
    }
    return brushes[i];
}
RL_EXPORT("user32.dll", "GetSysColorBrush", u_GetSysColorBrush);

static BOOL WINAPI u_SetSysColors(int n, const int *idx, const COLORREF *vals) { return TRUE; }
RL_EXPORT("user32.dll", "SetSysColors", u_SetSysColors);

/* ==================================================================== */
/* Monitors and display settings                                         */
/* ==================================================================== */

/* Index 0 of the handle table is never used, so this cannot collide. */
#define PRIMARY_MONITOR ((HMONITOR)(uintptr_t)0x00010000)

static HMONITOR WINAPI u_MonitorFromWindow(HWND hwnd, DWORD flags) { return PRIMARY_MONITOR; }
RL_EXPORT("user32.dll", "MonitorFromWindow", u_MonitorFromWindow);
static HMONITOR WINAPI u_MonitorFromPoint(POINT pt, DWORD flags) { return PRIMARY_MONITOR; }
RL_EXPORT("user32.dll", "MonitorFromPoint", u_MonitorFromPoint);
static HMONITOR WINAPI u_MonitorFromRect(const RECT *r, DWORD flags) { return PRIMARY_MONITOR; }
RL_EXPORT("user32.dll", "MonitorFromRect", u_MonitorFromRect);

static BOOL monitor_info(HMONITOR mon, MONITORINFO *mi, int unicode)
{
    if (mon != PRIMARY_MONITOR || !mi) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    int sw, sh;
    win_screen_size(&sw, &sh);
    DWORD size = mi->cbSize;
    if (size != sizeof(MONITORINFO) && size != (unicode ? sizeof(MONITORINFOEXW) : sizeof(MONITORINFOEXA))) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    mi->rcMonitor = mi->rcWork = (RECT){ 0, 0, sw, sh };
    mi->dwFlags = 1; /* MONITORINFOF_PRIMARY */
    if (size > sizeof(MONITORINFO)) {
        if (unicode)
            rl_utf82w("\\\\.\\DISPLAY1", ((MONITORINFOEXW *)mi)->szDevice, 32);
        else
            snprintf(((MONITORINFOEXA *)mi)->szDevice, 32, "\\\\.\\DISPLAY1");
    }
    return TRUE;
}

static BOOL WINAPI u_GetMonitorInfoW(HMONITOR m, MONITORINFO *mi) { return monitor_info(m, mi, 1); }
RL_EXPORT("user32.dll", "GetMonitorInfoW", u_GetMonitorInfoW);
static BOOL WINAPI u_GetMonitorInfoA(HMONITOR m, MONITORINFO *mi) { return monitor_info(m, mi, 0); }
RL_EXPORT("user32.dll", "GetMonitorInfoA", u_GetMonitorInfoA);

typedef BOOL (CALLBACK *MONITORENUMPROC)(HMONITOR, HDC, LPRECT, LPARAM);
static BOOL WINAPI u_EnumDisplayMonitors(HDC hdc, const RECT *clip, MONITORENUMPROC proc, LPARAM lp)
{
    if (!proc)
        return FALSE;
    int sw, sh;
    win_screen_size(&sw, &sh);
    RECT r = { 0, 0, sw, sh };
    proc(PRIMARY_MONITOR, hdc, &r, lp);
    return TRUE;
}
RL_EXPORT("user32.dll", "EnumDisplayMonitors", u_EnumDisplayMonitors);

/* The display reports one mode, the host window, at 32 and 16 bpp. */
static BOOL fill_mode(DWORD num, DWORD *bpp, int *w, int *h)
{
    win_screen_size(w, h);
    if (num == ENUM_CURRENT_SETTINGS || num == ENUM_REGISTRY_SETTINGS || num == 0) {
        *bpp = 32;
        return TRUE;
    }
    if (num == 1) {
        *bpp = 16;
        return TRUE;
    }
    return FALSE;
}

static BOOL WINAPI u_EnumDisplaySettingsW(LPCWSTR dev, DWORD num, DEVMODEW *dm)
{
    DWORD bpp;
    int w, h;
    if (!dm || !fill_mode(num, &bpp, &w, &h))
        return FALSE;
    WORD extra = dm->dmDriverExtra;
    memset(dm, 0, sizeof *dm);
    rl_utf82w("runeloader", dm->dmDeviceName, 32);
    dm->dmSpecVersion = 0x0401;
    dm->dmSize = sizeof *dm;
    dm->dmDriverExtra = extra;
    dm->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY;
    dm->dmBitsPerPel = bpp;
    dm->dmPelsWidth = (DWORD)w;
    dm->dmPelsHeight = (DWORD)h;
    dm->dmDisplayFrequency = 60;
    return TRUE;
}
RL_EXPORT("user32.dll", "EnumDisplaySettingsW", u_EnumDisplaySettingsW);

static BOOL WINAPI u_EnumDisplaySettingsA(LPCSTR dev, DWORD num, DEVMODEA *dm)
{
    DWORD bpp;
    int w, h;
    if (!dm || !fill_mode(num, &bpp, &w, &h))
        return FALSE;
    WORD extra = dm->dmDriverExtra;
    memset(dm, 0, sizeof *dm);
    snprintf(dm->dmDeviceName, 32, "runeloader");
    dm->dmSpecVersion = 0x0401;
    dm->dmSize = sizeof *dm;
    dm->dmDriverExtra = extra;
    dm->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY;
    dm->dmBitsPerPel = bpp;
    dm->dmPelsWidth = (DWORD)w;
    dm->dmPelsHeight = (DWORD)h;
    dm->dmDisplayFrequency = 60;
    return TRUE;
}
RL_EXPORT("user32.dll", "EnumDisplaySettingsA", u_EnumDisplaySettingsA);

static BOOL WINAPI u_EnumDisplaySettingsExW(LPCWSTR dev, DWORD num, DEVMODEW *dm, DWORD flags)
{
    return u_EnumDisplaySettingsW(dev, num, dm);
}
RL_EXPORT("user32.dll", "EnumDisplaySettingsExW", u_EnumDisplaySettingsExW);

static BOOL WINAPI u_EnumDisplaySettingsExA(LPCSTR dev, DWORD num, DEVMODEA *dm, DWORD flags)
{
    return u_EnumDisplaySettingsA(dev, num, dm);
}
RL_EXPORT("user32.dll", "EnumDisplaySettingsExA", u_EnumDisplaySettingsExA);

/* Mode changes are accepted: the game's frames are scaled to the host
 * window whatever their size. */
static LONG change_display(DWORD w, DWORD h, DWORD bpp, DWORD fields)
{
    if (fields)
        INFO("ChangeDisplaySettings %ux%u %u bpp: keeping the host mode", w, h, bpp);
    return DISP_CHANGE_SUCCESSFUL;
}

static LONG WINAPI u_ChangeDisplaySettingsW(DEVMODEW *dm, DWORD flags)
{
    return dm ? change_display(dm->dmPelsWidth, dm->dmPelsHeight, dm->dmBitsPerPel, dm->dmFields) : 0;
}
RL_EXPORT("user32.dll", "ChangeDisplaySettingsW", u_ChangeDisplaySettingsW);

static LONG WINAPI u_ChangeDisplaySettingsA(DEVMODEA *dm, DWORD flags)
{
    return dm ? change_display(dm->dmPelsWidth, dm->dmPelsHeight, dm->dmBitsPerPel, dm->dmFields) : 0;
}
RL_EXPORT("user32.dll", "ChangeDisplaySettingsA", u_ChangeDisplaySettingsA);

static LONG WINAPI u_ChangeDisplaySettingsExW(LPCWSTR dev, DEVMODEW *dm, HWND hwnd, DWORD flags, void *p)
{
    return u_ChangeDisplaySettingsW(dm, flags);
}
RL_EXPORT("user32.dll", "ChangeDisplaySettingsExW", u_ChangeDisplaySettingsExW);

static LONG WINAPI u_ChangeDisplaySettingsExA(LPCSTR dev, DEVMODEA *dm, HWND hwnd, DWORD flags, void *p)
{
    return u_ChangeDisplaySettingsA(dm, flags);
}
RL_EXPORT("user32.dll", "ChangeDisplaySettingsExA", u_ChangeDisplaySettingsExA);

typedef struct {
    DWORD cb;
    WCHAR DeviceName[32], DeviceString[128];
    DWORD StateFlags;
    WCHAR DeviceID[128], DeviceKey[128];
} DISPLAY_DEVICEW;
typedef struct {
    DWORD cb;
    CHAR DeviceName[32], DeviceString[128];
    DWORD StateFlags;
    CHAR DeviceID[128], DeviceKey[128];
} DISPLAY_DEVICEA;
_Static_assert(sizeof(DISPLAY_DEVICEW) == 840 && sizeof(DISPLAY_DEVICEA) == 424, "DISPLAY_DEVICE");

static BOOL WINAPI u_EnumDisplayDevicesW(LPCWSTR dev, DWORD i, DISPLAY_DEVICEW *dd, DWORD flags)
{
    if (i || !dd || dd->cb < sizeof *dd)
        return FALSE;
    memset((BYTE *)dd + 4, 0, sizeof *dd - 4);
    rl_utf82w("\\\\.\\DISPLAY1", dd->DeviceName, 32);
    rl_utf82w("runeloader display", dd->DeviceString, 128);
    dd->StateFlags = 1 | 4; /* ATTACHED_TO_DESKTOP | PRIMARY_DEVICE */
    return TRUE;
}
RL_EXPORT("user32.dll", "EnumDisplayDevicesW", u_EnumDisplayDevicesW);

static BOOL WINAPI u_EnumDisplayDevicesA(LPCSTR dev, DWORD i, DISPLAY_DEVICEA *dd, DWORD flags)
{
    if (i || !dd || dd->cb < sizeof *dd)
        return FALSE;
    memset((BYTE *)dd + 4, 0, sizeof *dd - 4);
    snprintf(dd->DeviceName, 32, "\\\\.\\DISPLAY1");
    snprintf(dd->DeviceString, 128, "runeloader display");
    dd->StateFlags = 1 | 4;
    return TRUE;
}
RL_EXPORT("user32.dll", "EnumDisplayDevicesA", u_EnumDisplayDevicesA);

/* ==================================================================== */
/* Miscellaneous                                                         */
/* ==================================================================== */

static BOOL WINAPI u_FlashWindow(HWND hwnd, BOOL invert) { return FALSE; }
RL_EXPORT("user32.dll", "FlashWindow", u_FlashWindow);
static BOOL WINAPI u_ExitWindowsEx(UINT flags, DWORD reason) { return FALSE; }
RL_EXPORT("user32.dll", "ExitWindowsEx", u_ExitWindowsEx);

/* ==================================================================== */
/* wsprintf                                                              */
/* ==================================================================== */

/* The wsprintf subset: %[-][#][0][width][.precision][h|l|I64]type with
 * types c C d i u x X p s S %; no floats, no '*'. In the W version %s and
 * %c are wide and %S/%C narrow (the reverse in the A version); h forces
 * narrow, l wide. The output is limited to 1024 characters. */
struct out_buf {
    void *buf;
    int wide;
    int n;
};

static void out_ch(struct out_buf *o, unsigned c)
{
    if (o->n >= 1023)
        return;
    if (o->wide) {
        ((WCHAR *)o->buf)[o->n++] = (WCHAR)c;
    } else {
        int b = c < 0x80 ? (int)c : rl_wc_to_cp1252((WCHAR)c);
        ((char *)o->buf)[o->n++] = (char)(b < 0 ? '?' : b);
    }
}

static int wvsprintf_impl(void *buf, const void *fmt, int wide, va_list ap)
{
    struct out_buf o = { buf, wide, 0 };
    int i = 0;
#define FMT(k) (wide ? ((const WCHAR *)fmt)[k] : (unsigned)((const unsigned char *)fmt)[k])
    while (FMT(i)) {
        unsigned c = FMT(i++);
        if (c != '%') {
            out_ch(&o, c);
            continue;
        }
        int left = 0, alt = 0, zero = 0, width = 0, prec = -1, size = 0; /* 1 h, 2 l, 3 I64 */
        for (;; i++) {
            if (FMT(i) == '-') left = 1;
            else if (FMT(i) == '#') alt = 1;
            else if (FMT(i) == '0') zero = 1;
            else break;
        }
        while (FMT(i) >= '0' && FMT(i) <= '9')
            width = width * 10 + (int)(FMT(i++) - '0');
        if (FMT(i) == '.') {
            i++;
            prec = 0;
            while (FMT(i) >= '0' && FMT(i) <= '9')
                prec = prec * 10 + (int)(FMT(i++) - '0');
        }
        if (FMT(i) == 'h') { size = 1; i++; }
        else if (FMT(i) == 'l') { size = 2; i++; }
        else if (FMT(i) == 'I' && FMT(i + 1) == '6' && FMT(i + 2) == '4') { size = 3; i += 3; }
        unsigned t = FMT(i);
        if (!t)
            break;
        i++;
        char num[40];
        int len = 0, neg = 0;
        const void *str = NULL;
        const char *prefix = "";
        int str_wide = 0;
        unsigned single = 0;
        switch (t) {
        case 'c': case 'C': {
            int w_char = size == 2 || (size != 1 && ((t == 'c') == (wide != 0)));
            unsigned v = (unsigned)va_arg(ap, int);
            single = w_char ? (WCHAR)v : rl_cp1252_to_wc((unsigned char)v);
            len = 1;
            break;
        }
        case 's': case 'S': {
            str_wide = size == 2 || (size != 1 && ((t == 's') == (wide != 0)));
            str = va_arg(ap, const void *);
            if (!str) {
                str = "(null)";
                str_wide = 0;
            }
            len = str_wide ? (int)rl_wcslen(str) : (int)strlen(str);
            if (prec >= 0 && len > prec)
                len = prec;
            break;
        }
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'p': {
            uint64_t v;
            if (t == 'p') {
                v = (uint32_t)(uintptr_t)va_arg(ap, void *);
                t = 'X';
                if (prec < 0)
                    prec = 8;
            } else if (size == 3) {
                v = va_arg(ap, uint64_t);
                if ((t == 'd' || t == 'i') && (int64_t)v < 0) {
                    neg = 1;
                    v = (uint64_t)(-(int64_t)v);
                }
            } else {
                uint32_t u = va_arg(ap, uint32_t);
                if (size == 1)
                    u = (t == 'd' || t == 'i') ? (uint32_t)(int32_t)(SHORT)u : (WORD)u;
                if ((t == 'd' || t == 'i') && (int32_t)u < 0) {
                    neg = 1;
                    u = (uint32_t)(-(int64_t)(int32_t)u);
                }
                v = u;
            }
            const char *digits = t == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            unsigned base = (t == 'x' || t == 'X') ? 16 : 10;
            char tmp[32];
            int n = 0;
            do {
                tmp[n++] = digits[v % base];
                v /= base;
            } while (v);
            while (n < prec && n < 30)
                tmp[n++] = '0';
            for (int k = 0; k < n; k++)
                num[k] = tmp[n - 1 - k];
            len = n;
            num[len] = 0;
            if (alt && base == 16 && (n > 1 || num[0] != '0'))
                prefix = t == 'X' ? "0X" : "0x";
            break;
        }
        default:
            /* Unknown conversions print the character itself (%% too). */
            out_ch(&o, t);
            continue;
        }
        int total = len + neg + (int)strlen(prefix);
        int pad = width > total ? width - total : 0;
        int zeros = zero && !left && (t != 's' && t != 'S' && t != 'c' && t != 'C');
        if (!left && !zeros)
            for (int k = 0; k < pad; k++)
                out_ch(&o, ' ');
        if (neg)
            out_ch(&o, '-');
        for (const char *q = prefix; *q; q++)
            out_ch(&o, (unsigned char)*q);
        if (zeros)
            for (int k = 0; k < pad; k++)
                out_ch(&o, '0');
        if (t == 'c' || t == 'C') {
            out_ch(&o, single);
        } else if (t == 's' || t == 'S') {
            for (int k = 0; k < len; k++)
                out_ch(&o, str_wide ? ((const WCHAR *)str)[k] : rl_cp1252_to_wc(((const unsigned char *)str)[k]));
        } else {
            for (int k = 0; k < len; k++)
                out_ch(&o, (unsigned char)num[k]);
        }
        if (left)
            for (int k = 0; k < pad; k++)
                out_ch(&o, ' ');
    }
#undef FMT
    if (wide)
        ((WCHAR *)buf)[o.n] = 0;
    else
        ((char *)buf)[o.n] = 0;
    return o.n;
}

static int WINAPI u_wvsprintfW(LPWSTR buf, LPCWSTR fmt, va_list ap)
{
    if (!buf || !fmt)
        return -1;
    return wvsprintf_impl(buf, fmt, 1, ap);
}
RL_EXPORT("user32.dll", "wvsprintfW", u_wvsprintfW);

static int WINAPI u_wvsprintfA(LPSTR buf, LPCSTR fmt, va_list ap)
{
    if (!buf || !fmt)
        return -1;
    return wvsprintf_impl(buf, fmt, 0, ap);
}
RL_EXPORT("user32.dll", "wvsprintfA", u_wvsprintfA);

static int CDECL u_wsprintfW(LPWSTR buf, LPCWSTR fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = buf && fmt ? wvsprintf_impl(buf, fmt, 1, ap) : -1;
    va_end(ap);
    return r;
}
RL_EXPORT("user32.dll", "wsprintfW", u_wsprintfW);

static int CDECL u_wsprintfA(LPSTR buf, LPCSTR fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = buf && fmt ? wvsprintf_impl(buf, fmt, 0, ap) : -1;
    va_end(ap);
    return r;
}
RL_EXPORT("user32.dll", "wsprintfA", u_wsprintfA);
