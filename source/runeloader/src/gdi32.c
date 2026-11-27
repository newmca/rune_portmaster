/* gdi32 objects and device contexts: stock objects, brushes, pens, fonts,
 * regions, palettes, bitmaps (creation, GetObject, DeleteObject), DCs
 * (memory, window and screen), SelectObject, DC attributes, device caps
 * and text. Text and shapes draw nothing on window DCs (only the game's
 * frame blits are shown); on memory DCs fills and lines are drawn, text is
 * not. Text metrics are those of a fixed 8x16 cell font (scaled to the
 * requested height). Pixel work is in gdi32_blit.c. */
#include "gdi32_private.h"

#include <stdlib.h>
#include <string.h>

/* ==================================================================== */
/* Stock objects                                                         */
/* ==================================================================== */

static HGDIOBJ stock[STOCK_LAST + 1];
static HBITMAP default_bitmap;

static HGDIOBJ add_object(void *obj, int type)
{
    ((struct gdi_hdr *)obj)->type = type;
    HGDIOBJ h = wh_alloc(obj, type);
    if (!h)
        free(obj);
    return h;
}

static HBRUSH new_brush(UINT style, COLORREF color, ULONG_PTR hatch)
{
    struct gdi_brush *b = calloc(1, sizeof *b);
    b->lb = (LOGBRUSH){ style, color, hatch };
    return add_object(b, WH_BRUSH);
}

static HPEN new_pen(UINT style, int width, COLORREF color)
{
    struct gdi_pen *p = calloc(1, sizeof *p);
    p->lp = (LOGPEN){ style, { width, 0 }, color };
    return add_object(p, WH_PEN);
}

static HFONT new_font(const LOGFONTW *lf)
{
    struct gdi_font *f = calloc(1, sizeof *f);
    f->lf = *lf;
    return add_object(f, WH_FONT);
}

static HFONT stock_font(const char *face, LONG height, LONG weight, BYTE pitch)
{
    LOGFONTW lf;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = height;
    lf.lfWeight = weight;
    lf.lfCharSet = 0;
    lf.lfPitchAndFamily = pitch;
    rl_utf82w(face, lf.lfFaceName, 32);
    return new_font(&lf);
}

static const BYTE default_palette[20][4] = {
    { 0x00, 0x00, 0x00 }, { 0x80, 0x00, 0x00 }, { 0x00, 0x80, 0x00 }, { 0x80, 0x80, 0x00 },
    { 0x00, 0x00, 0x80 }, { 0x80, 0x00, 0x80 }, { 0x00, 0x80, 0x80 }, { 0xc0, 0xc0, 0xc0 },
    { 0xc0, 0xdc, 0xc0 }, { 0xa6, 0xca, 0xf0 }, { 0xff, 0xfb, 0xf0 }, { 0xa0, 0xa0, 0xa4 },
    { 0x80, 0x80, 0x80 }, { 0xff, 0x00, 0x00 }, { 0x00, 0xff, 0x00 }, { 0xff, 0xff, 0x00 },
    { 0x00, 0x00, 0xff }, { 0xff, 0x00, 0xff }, { 0x00, 0xff, 0xff }, { 0xff, 0xff, 0xff },
};

static void gdi_init(void)
{
    static int done;
    if (done)
        return;
    win_lock();
    if (done) {
        win_unlock();
        return;
    }
    stock[WHITE_BRUSH] = new_brush(BS_SOLID, 0xffffff, 0);
    stock[LTGRAY_BRUSH] = new_brush(BS_SOLID, 0xc0c0c0, 0);
    stock[GRAY_BRUSH] = new_brush(BS_SOLID, 0x808080, 0);
    stock[DKGRAY_BRUSH] = new_brush(BS_SOLID, 0x404040, 0);
    stock[BLACK_BRUSH] = new_brush(BS_SOLID, 0, 0);
    stock[NULL_BRUSH] = new_brush(BS_NULL, 0, 0);
    stock[WHITE_PEN] = new_pen(0, 0, 0xffffff);
    stock[BLACK_PEN] = new_pen(0, 0, 0);
    stock[NULL_PEN] = new_pen(PS_NULL, 0, 0);
    stock[OEM_FIXED_FONT] = stock_font("Terminal", 12, 400, 0x31);
    stock[ANSI_FIXED_FONT] = stock_font("Courier", 12, 400, 0x31);
    stock[ANSI_VAR_FONT] = stock_font("MS Sans Serif", 13, 400, 0x22);
    stock[SYSTEM_FONT] = stock_font("System", 16, 700, 0x22);
    stock[DEVICE_DEFAULT_FONT] = stock_font("System", 16, 700, 0x22);
    stock[SYSTEM_FIXED_FONT] = stock_font("Fixedsys", 15, 400, 0x31);
    stock[DEFAULT_GUI_FONT] = stock_font("MS Shell Dlg", -11, 400, 0x22);
    stock[DC_BRUSH] = new_brush(BS_SOLID, 0xffffff, 0);
    stock[DC_PEN] = new_pen(0, 0, 0);
    struct gdi_palette *pal = calloc(1, sizeof *pal);
    pal->count = 20;
    memcpy(pal->entries, default_palette, sizeof default_palette);
    stock[DEFAULT_PALETTE] = add_object(pal, WH_PALETTE);
    for (int i = 0; i <= STOCK_LAST; i++)
        if (stock[i])
            ((struct gdi_hdr *)wh_get(stock[i], WH_ANY))->stock = 1;
    struct gdi_bitmap *bm = gdi_bitmap_new(1, 1, 1, 1, 0);
    default_bitmap = add_object(bm, WH_BITMAP);
    bm->h.stock = 1;
    done = 1;
    win_unlock();
}

HGDIOBJ gdi_stock_object(int index)
{
    gdi_init();
    return index >= 0 && index <= STOCK_LAST ? stock[index] : NULL;
}

HFONT gdi_default_font(void) { return gdi_stock_object(DEFAULT_GUI_FONT); }
HBITMAP gdi_default_bitmap(void) { gdi_init(); return default_bitmap; }

static HGDIOBJ WINAPI g_GetStockObject(int index)
{
    return gdi_stock_object(index);
}
RL_EXPORT("gdi32.dll", "GetStockObject", g_GetStockObject);

/* ==================================================================== */
/* Lookup                                                                */
/* ==================================================================== */

struct gdi_dc *gdi_get_dc(HDC hdc)
{
    gdi_init();
    struct gdi_dc *dc = wh_get(hdc, WH_DC);
    if (!dc)
        rl_set_last_error(ERROR_INVALID_HANDLE);
    return dc;
}

struct gdi_bitmap *gdi_get_bitmap(HBITMAP h)
{
    gdi_init();
    return wh_get(h, WH_BITMAP);
}

struct gdi_bitmap *gdi_dc_bitmap(struct gdi_dc *dc)
{
    return dc && dc->kind == DC_MEMORY ? gdi_get_bitmap(dc->bitmap) : NULL;
}

/* ==================================================================== */
/* DCs                                                                   */
/* ==================================================================== */

static struct gdi_dc *dc_new(int kind, HWND hwnd)
{
    gdi_init();
    struct gdi_dc *dc = calloc(1, sizeof *dc);
    dc->kind = kind;
    dc->hwnd = hwnd;
    dc->bitmap = kind == DC_MEMORY ? default_bitmap : NULL;
    dc->brush = stock[WHITE_BRUSH];
    dc->pen = stock[BLACK_PEN];
    dc->font = stock[SYSTEM_FONT];
    dc->palette = stock[DEFAULT_PALETTE];
    dc->text_color = 0;
    dc->bk_color = 0xffffff;
    dc->dc_brush_color = 0xffffff;
    dc->dc_pen_color = 0;
    dc->bk_mode = OPAQUE;
    dc->stretch_mode = 1;   /* BLACKONWHITE */
    dc->map_mode = 1;       /* MM_TEXT */
    dc->rop2 = 13;          /* R2_COPYPEN */
    dc->poly_fill = 1;
    dc->gm = 1;
    dc->rel_abs = 1;
    dc->vp_ext = (SIZE){ 1, 1 };
    dc->win_ext = (SIZE){ 1, 1 };
    HGDIOBJ objs[] = { dc->bitmap, dc->brush, dc->pen, dc->font, dc->palette };
    for (size_t i = 0; i < sizeof objs / sizeof objs[0]; i++) {
        struct gdi_hdr *o = wh_get(objs[i], WH_ANY);
        if (o)
            o->selected++;
    }
    return dc;
}

static void object_free(HGDIOBJ h, struct gdi_hdr *o)
{
    wh_free(h);
    switch (o->type) {
    case WH_BITMAP:
        gdi_bitmap_free((struct gdi_bitmap *)o);
        return;
    case WH_BRUSH: {
        struct gdi_brush *b = (struct gdi_brush *)o;
        if (b->pattern)
            gdi_bitmap_free(b->pattern);
        break;
    }
    }
    free(o);
}

static void deselect(HGDIOBJ h)
{
    struct gdi_hdr *o = wh_get(h, WH_ANY);
    if (!o)
        return;
    if (o->selected > 0)
        o->selected--;
    if (!o->selected && o->deleted && !o->stock)
        object_free(h, o);
}

static void select_into(HGDIOBJ h)
{
    struct gdi_hdr *o = wh_get(h, WH_ANY);
    if (o)
        o->selected++;
}

static void dc_free(HDC hdc, struct gdi_dc *dc)
{
    while (dc->saved) {
        struct gdi_dc *s = dc->saved;
        dc->saved = s->saved;
        HGDIOBJ sobjs[] = { s->bitmap, s->brush, s->pen, s->font, s->palette };
        for (size_t i = 0; i < sizeof sobjs / sizeof sobjs[0]; i++)
            deselect(sobjs[i]);
        free(s);
    }
    HGDIOBJ objs[] = { dc->bitmap, dc->brush, dc->pen, dc->font, dc->palette };
    for (size_t i = 0; i < sizeof objs / sizeof objs[0]; i++)
        deselect(objs[i]);
    wh_free(hdc);
    free(dc);
}

HDC gdi_window_dc(HWND hwnd)
{
    struct gdi_dc *dc = dc_new(hwnd ? DC_WINDOW : DC_SCREEN, hwnd);
    return add_object(dc, WH_DC);
}

int gdi_release_dc(HDC hdc)
{
    struct gdi_dc *dc = wh_get(hdc, WH_DC);
    if (!dc || dc->kind == DC_MEMORY)
        return 0;
    dc_free(hdc, dc);
    return 1;
}

static HDC WINAPI g_CreateCompatibleDC(HDC hdc)
{
    if (hdc && !gdi_get_dc(hdc))
        return NULL;
    return add_object(dc_new(DC_MEMORY, NULL), WH_DC);
}
RL_EXPORT("gdi32.dll", "CreateCompatibleDC", g_CreateCompatibleDC);

static HDC WINAPI g_CreateDCW(LPCWSTR driver, LPCWSTR device, LPCWSTR output, const void *init)
{
    return add_object(dc_new(DC_SCREEN, NULL), WH_DC);
}
RL_EXPORT("gdi32.dll", "CreateDCW", g_CreateDCW);
RL_EXPORT("gdi32.dll", "CreateDCA", g_CreateDCW);
RL_EXPORT("gdi32.dll", "CreateICW", g_CreateDCW);
RL_EXPORT("gdi32.dll", "CreateICA", g_CreateDCW);

static BOOL WINAPI g_DeleteDC(HDC hdc)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    dc_free(hdc, dc);
    return TRUE;
}
RL_EXPORT("gdi32.dll", "DeleteDC", g_DeleteDC);

static HWND WINAPI g_WindowFromDC(HDC hdc)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    return dc ? dc->hwnd : NULL;
}
RL_EXPORT("user32.dll", "WindowFromDC", g_WindowFromDC);

static int WINAPI g_SaveDC(HDC hdc)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return 0;
    struct gdi_dc *s = malloc(sizeof *s);
    *s = *dc;
    HGDIOBJ objs[] = { s->bitmap, s->brush, s->pen, s->font, s->palette };
    for (size_t i = 0; i < sizeof objs / sizeof objs[0]; i++)
        select_into(objs[i]);
    dc->saved = s;
    return ++dc->save_level;
}
RL_EXPORT("gdi32.dll", "SaveDC", g_SaveDC);

static BOOL WINAPI g_RestoreDC(HDC hdc, int level)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (level < 0)
        level = dc->save_level + level + 1;
    if (level <= 0 || level > dc->save_level)
        return FALSE;
    while (dc->save_level >= level && dc->saved) {
        struct gdi_dc *s = dc->saved;
        HGDIOBJ objs[] = { dc->bitmap, dc->brush, dc->pen, dc->font, dc->palette };
        for (size_t i = 0; i < sizeof objs / sizeof objs[0]; i++)
            deselect(objs[i]);
        struct gdi_hdr h = dc->h;
        *dc = *s;
        dc->h = h;
        dc->save_level = s->save_level;
        free(s);
    }
    return TRUE;
}
RL_EXPORT("gdi32.dll", "RestoreDC", g_RestoreDC);

/* ==================================================================== */
/* Brushes, pens, fonts                                                  */
/* ==================================================================== */

static HBRUSH WINAPI g_CreateSolidBrush(COLORREF c) { gdi_init(); return new_brush(BS_SOLID, c & 0xffffff, 0); }
RL_EXPORT("gdi32.dll", "CreateSolidBrush", g_CreateSolidBrush);

static HBRUSH WINAPI g_CreateHatchBrush(int hatch, COLORREF c) { gdi_init(); return new_brush(BS_HATCHED, c, (ULONG_PTR)hatch); }
RL_EXPORT("gdi32.dll", "CreateHatchBrush", g_CreateHatchBrush);

static HBRUSH WINAPI g_CreatePatternBrush(HBITMAP hbm)
{
    struct gdi_bitmap *src = gdi_get_bitmap(hbm);
    if (!src) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return NULL;
    }
    struct gdi_bitmap *copy = gdi_bitmap_new(src->width, src->height, src->bpp, src->topdown, 0);
    memcpy(copy->masks, src->masks, sizeof copy->masks);
    memcpy(copy->colors, src->colors, sizeof copy->colors);
    copy->ncolors = src->ncolors;
    memcpy(copy->bits, src->bits, (size_t)src->stride * (size_t)src->height);
    struct gdi_brush *b = calloc(1, sizeof *b);
    b->lb = (LOGBRUSH){ BS_PATTERN, 0, (ULONG_PTR)hbm };
    b->pattern = copy;
    return add_object(b, WH_BRUSH);
}
RL_EXPORT("gdi32.dll", "CreatePatternBrush", g_CreatePatternBrush);

static HBRUSH WINAPI g_CreateBrushIndirect(const LOGBRUSH *lb)
{
    if (!lb)
        return NULL;
    if (lb->lbStyle == BS_PATTERN)
        return g_CreatePatternBrush((HBITMAP)lb->lbHatch);
    gdi_init();
    return new_brush(lb->lbStyle, lb->lbColor, lb->lbHatch);
}
RL_EXPORT("gdi32.dll", "CreateBrushIndirect", g_CreateBrushIndirect);

static HPEN WINAPI g_CreatePen(int style, int width, COLORREF c) { gdi_init(); return new_pen((UINT)style, width, c & 0xffffff); }
RL_EXPORT("gdi32.dll", "CreatePen", g_CreatePen);

static HPEN WINAPI g_CreatePenIndirect(const LOGPEN *lp)
{
    return lp ? g_CreatePen((int)lp->lopnStyle, lp->lopnWidth.x, lp->lopnColor) : NULL;
}
RL_EXPORT("gdi32.dll", "CreatePenIndirect", g_CreatePenIndirect);

static HPEN WINAPI g_ExtCreatePen(DWORD style, DWORD width, const LOGBRUSH *lb, DWORD n, const DWORD *st)
{
    return g_CreatePen((int)(style & 0xf), (int)width, lb ? lb->lbColor : 0);
}
RL_EXPORT("gdi32.dll", "ExtCreatePen", g_ExtCreatePen);

static HFONT WINAPI g_CreateFontIndirectW(const LOGFONTW *lf)
{
    if (!lf) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    gdi_init();
    return new_font(lf);
}
RL_EXPORT("gdi32.dll", "CreateFontIndirectW", g_CreateFontIndirectW);

static HFONT WINAPI g_CreateFontIndirectA(const LOGFONTA *lfa)
{
    if (!lfa) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    LOGFONTW lf;
    memcpy(&lf, lfa, offsetof(LOGFONTA, lfFaceName));
    rl_a2w(lfa->lfFaceName, (int)strnlen(lfa->lfFaceName, 32), lf.lfFaceName, 32);
    return g_CreateFontIndirectW(&lf);
}
RL_EXPORT("gdi32.dll", "CreateFontIndirectA", g_CreateFontIndirectA);

static HFONT WINAPI g_CreateFontW(int h, int w, int esc, int orient, int weight, DWORD italic, DWORD under,
                                  DWORD strike, DWORD charset, DWORD outp, DWORD clipp, DWORD quality, DWORD pitch,
                                  LPCWSTR face)
{
    LOGFONTW lf;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = h;
    lf.lfWidth = w;
    lf.lfEscapement = esc;
    lf.lfOrientation = orient;
    lf.lfWeight = weight;
    lf.lfItalic = (BYTE)italic;
    lf.lfUnderline = (BYTE)under;
    lf.lfStrikeOut = (BYTE)strike;
    lf.lfCharSet = (BYTE)charset;
    lf.lfOutPrecision = (BYTE)outp;
    lf.lfClipPrecision = (BYTE)clipp;
    lf.lfQuality = (BYTE)quality;
    lf.lfPitchAndFamily = (BYTE)pitch;
    if (face)
        rl_wcsncpy_z(lf.lfFaceName, face, 32);
    return g_CreateFontIndirectW(&lf);
}
RL_EXPORT("gdi32.dll", "CreateFontW", g_CreateFontW);

static HFONT WINAPI g_CreateFontA(int h, int w, int esc, int orient, int weight, DWORD italic, DWORD under,
                                  DWORD strike, DWORD charset, DWORD outp, DWORD clipp, DWORD quality, DWORD pitch,
                                  LPCSTR face)
{
    WCHAR wface[32] = { 0 };
    if (face)
        rl_a2w(face, -1, wface, 32);
    return g_CreateFontW(h, w, esc, orient, weight, italic, under, strike, charset, outp, clipp, quality, pitch,
                         face ? wface : NULL);
}
RL_EXPORT("gdi32.dll", "CreateFontA", g_CreateFontA);

/* ==================================================================== */
/* Regions (rectangles only)                                             */
/* ==================================================================== */

#define NULLREGION 1
#define SIMPLEREGION 2
#define RGN_ERROR 0

static HRGN WINAPI g_CreateRectRgn(int l, int t, int r, int b)
{
    gdi_init();
    struct gdi_rgn *g = calloc(1, sizeof *g);
    g->r = (RECT){ l < r ? l : r, t < b ? t : b, l < r ? r : l, t < b ? b : t };
    return add_object(g, WH_RGN);
}
RL_EXPORT("gdi32.dll", "CreateRectRgn", g_CreateRectRgn);

static HRGN WINAPI g_CreateRectRgnIndirect(const RECT *r)
{
    return r ? g_CreateRectRgn(r->left, r->top, r->right, r->bottom) : NULL;
}
RL_EXPORT("gdi32.dll", "CreateRectRgnIndirect", g_CreateRectRgnIndirect);

static int rgn_type(const RECT *r) { return r->right > r->left && r->bottom > r->top ? SIMPLEREGION : NULLREGION; }

static BOOL WINAPI g_SetRectRgn(HRGN h, int l, int t, int r, int b)
{
    struct gdi_rgn *g = wh_get(h, WH_RGN);
    if (!g)
        return FALSE;
    g->r = (RECT){ l, t, r, b };
    return TRUE;
}
RL_EXPORT("gdi32.dll", "SetRectRgn", g_SetRectRgn);

static int WINAPI g_GetRgnBox(HRGN h, LPRECT r)
{
    struct gdi_rgn *g = wh_get(h, WH_RGN);
    if (!g || !r)
        return RGN_ERROR;
    *r = g->r;
    return rgn_type(r);
}
RL_EXPORT("gdi32.dll", "GetRgnBox", g_GetRgnBox);

static int WINAPI g_CombineRgn(HRGN dst, HRGN a, HRGN b, int mode)
{
    struct gdi_rgn *d = wh_get(dst, WH_RGN), *ra = wh_get(a, WH_RGN), *rb = wh_get(b, WH_RGN);
    if (!d || !ra)
        return RGN_ERROR;
    RECT r = ra->r;
    if (mode == 5 /* RGN_COPY */ || !rb) {
        d->r = r;
        return rgn_type(&d->r);
    }
    RECT s = rb->r;
    if (mode == 1 /* RGN_AND */) {
        r.left = r.left > s.left ? r.left : s.left;
        r.top = r.top > s.top ? r.top : s.top;
        r.right = r.right < s.right ? r.right : s.right;
        r.bottom = r.bottom < s.bottom ? r.bottom : s.bottom;
        if (r.right <= r.left || r.bottom <= r.top)
            r = (RECT){ 0, 0, 0, 0 };
    } else if (mode == 4 /* RGN_DIFF */) {
        /* Rectangles only: keep a; exact only when b misses a. */
    } else {
        if (rgn_type(&s) == SIMPLEREGION) {
            if (rgn_type(&r) != SIMPLEREGION)
                r = s;
            else {
                if (s.left < r.left) r.left = s.left;
                if (s.top < r.top) r.top = s.top;
                if (s.right > r.right) r.right = s.right;
                if (s.bottom > r.bottom) r.bottom = s.bottom;
            }
        }
    }
    d->r = r;
    return rgn_type(&r);
}
RL_EXPORT("gdi32.dll", "CombineRgn", g_CombineRgn);

static int WINAPI g_OffsetRgn(HRGN h, int x, int y)
{
    struct gdi_rgn *g = wh_get(h, WH_RGN);
    if (!g)
        return RGN_ERROR;
    g->r.left += x; g->r.right += x; g->r.top += y; g->r.bottom += y;
    return rgn_type(&g->r);
}
RL_EXPORT("gdi32.dll", "OffsetRgn", g_OffsetRgn);

static BOOL WINAPI g_PtInRegion(HRGN h, int x, int y)
{
    struct gdi_rgn *g = wh_get(h, WH_RGN);
    return g && x >= g->r.left && x < g->r.right && y >= g->r.top && y < g->r.bottom;
}
RL_EXPORT("gdi32.dll", "PtInRegion", g_PtInRegion);

static int WINAPI g_SelectClipRgn(HDC hdc, HRGN h)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return RGN_ERROR;
    struct gdi_rgn *g = wh_get(h, WH_RGN);
    if (!g) {
        dc->has_clip = 0;
        return SIMPLEREGION;
    }
    dc->has_clip = 1;
    dc->clip = g->r;
    return rgn_type(&g->r);
}
RL_EXPORT("gdi32.dll", "SelectClipRgn", g_SelectClipRgn);

static void dc_bounds(struct gdi_dc *dc, RECT *r)
{
    struct gdi_bitmap *b = gdi_dc_bitmap(dc);
    if (b) {
        *r = (RECT){ 0, 0, b->width, b->height };
    } else if (dc->kind == DC_WINDOW) {
        struct win *w = win_get_quiet(dc->hwnd);
        int cx = 0, cy = 0;
        if (w)
            win_client_size(w, &cx, &cy);
        *r = (RECT){ 0, 0, cx, cy };
    } else {
        int sw, sh;
        win_screen_size(&sw, &sh);
        *r = (RECT){ 0, 0, sw, sh };
    }
}

static int WINAPI g_GetClipBox(HDC hdc, LPRECT r)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !r)
        return RGN_ERROR;
    dc_bounds(dc, r);
    if (dc->has_clip) {
        if (dc->clip.left > r->left) r->left = dc->clip.left;
        if (dc->clip.top > r->top) r->top = dc->clip.top;
        if (dc->clip.right < r->right) r->right = dc->clip.right;
        if (dc->clip.bottom < r->bottom) r->bottom = dc->clip.bottom;
    }
    return rgn_type(r);
}
RL_EXPORT("gdi32.dll", "GetClipBox", g_GetClipBox);

static int WINAPI g_IntersectClipRect(HDC hdc, int l, int t, int r, int b)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return RGN_ERROR;
    RECT c;
    g_GetClipBox(hdc, &c);
    if (l > c.left) c.left = l;
    if (t > c.top) c.top = t;
    if (r < c.right) c.right = r;
    if (b < c.bottom) c.bottom = b;
    dc->has_clip = 1;
    dc->clip = c;
    return rgn_type(&c);
}
RL_EXPORT("gdi32.dll", "IntersectClipRect", g_IntersectClipRect);

static int WINAPI g_ExcludeClipRect(HDC hdc, int l, int t, int r, int b) { return gdi_get_dc(hdc) ? SIMPLEREGION : RGN_ERROR; }
RL_EXPORT("gdi32.dll", "ExcludeClipRect", g_ExcludeClipRect);

/* ==================================================================== */
/* Palettes                                                              */
/* ==================================================================== */

static HPALETTE WINAPI g_CreatePalette(const LOGPALETTE *lp)
{
    if (!lp || !lp->palNumEntries || lp->palNumEntries > 256)
        return NULL;
    gdi_init();
    struct gdi_palette *p = calloc(1, sizeof *p);
    p->count = lp->palNumEntries;
    memcpy(p->entries, lp->palPalEntry, (size_t)p->count * 4);
    return add_object(p, WH_PALETTE);
}
RL_EXPORT("gdi32.dll", "CreatePalette", g_CreatePalette);

static HPALETTE WINAPI g_SelectPalette(HDC hdc, HPALETTE pal, BOOL bg)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !wh_get(pal, WH_PALETTE))
        return NULL;
    HPALETTE old = dc->palette;
    select_into(pal);
    dc->palette = pal;
    deselect(old);
    return old;
}
RL_EXPORT("gdi32.dll", "SelectPalette", g_SelectPalette);

static UINT WINAPI g_RealizePalette(HDC hdc) { return gdi_get_dc(hdc) ? 0 : (UINT)-1; }
RL_EXPORT("gdi32.dll", "RealizePalette", g_RealizePalette);

static UINT WINAPI g_GetPaletteEntries(HPALETTE pal, UINT start, UINT n, BYTE *out)
{
    struct gdi_palette *p = wh_get(pal, WH_PALETTE);
    if (!p)
        return 0;
    if (!out)
        return (UINT)p->count;
    if (start >= (UINT)p->count)
        return 0;
    if (start + n > (UINT)p->count)
        n = (UINT)p->count - start;
    memcpy(out, p->entries[start], n * 4);
    return n;
}
RL_EXPORT("gdi32.dll", "GetPaletteEntries", g_GetPaletteEntries);

static UINT WINAPI g_SetPaletteEntries(HPALETTE pal, UINT start, UINT n, const BYTE *in)
{
    struct gdi_palette *p = wh_get(pal, WH_PALETTE);
    if (!p || !in || start >= (UINT)p->count)
        return 0;
    if (start + n > (UINT)p->count)
        n = (UINT)p->count - start;
    memcpy(p->entries[start], in, n * 4);
    return n;
}
RL_EXPORT("gdi32.dll", "SetPaletteEntries", g_SetPaletteEntries);

static UINT WINAPI g_GetSystemPaletteEntries(HDC hdc, UINT start, UINT n, BYTE *out)
{
    if (!out)
        return 0;   /* a true colour display has no system palette */
    for (UINT i = 0; i < n; i++) {
        UINT k = start + i;
        const BYTE *e = k < 10 ? default_palette[k] : k >= 246 && k < 256 ? default_palette[k - 236] : default_palette[0];
        memcpy(out + 4 * i, e, 3);
        out[4 * i + 3] = 0;
    }
    return 0;
}
RL_EXPORT("gdi32.dll", "GetSystemPaletteEntries", g_GetSystemPaletteEntries);

static COLORREF WINAPI g_GetNearestColor(HDC hdc, COLORREF c) { return c & 0xffffff; }
RL_EXPORT("gdi32.dll", "GetNearestColor", g_GetNearestColor);

/* ==================================================================== */
/* Bitmaps                                                               */
/* ==================================================================== */

static HBITMAP make_bitmap(int w, int h, int bpp, const void *bits, int bits_stride)
{
    if (w <= 0 || h <= 0)
        return gdi_default_bitmap();
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    struct gdi_bitmap *b = gdi_bitmap_new(w, h, bpp, 1, 0);
    if (!b) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    if (bits)
        for (int y = 0; y < h; y++)
            memcpy(b->bits + (size_t)y * b->stride, (const uint8_t *)bits + (size_t)y * bits_stride,
                   (size_t)(bits_stride < b->stride ? bits_stride : b->stride));
    return add_object(b, WH_BITMAP);
}

static HBITMAP WINAPI g_CreateBitmap(int w, int h, UINT planes, UINT bpp, const void *bits)
{
    gdi_init();
    int depth = (int)(planes * bpp);
    int stride = ((w * depth + 15) / 16) * 2;   /* DDB rows are WORD aligned */
    return make_bitmap(w, h, depth, bits, stride);
}
RL_EXPORT("gdi32.dll", "CreateBitmap", g_CreateBitmap);

static HBITMAP WINAPI g_CreateBitmapIndirect(const BITMAP *bm)
{
    if (!bm)
        return NULL;
    gdi_init();
    return make_bitmap(bm->bmWidth, bm->bmHeight, bm->bmPlanes * bm->bmBitsPixel, bm->bmBits, bm->bmWidthBytes);
}
RL_EXPORT("gdi32.dll", "CreateBitmapIndirect", g_CreateBitmapIndirect);

/* Depth of bitmaps compatible with a DC: a memory DC's current bitmap
 * (1 bpp for a fresh memory DC, as on Windows), else the screen's. */
static int compatible_bpp(HDC hdc)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    struct gdi_bitmap *b = gdi_dc_bitmap(dc);
    return b ? b->bpp : 32;
}

static HBITMAP WINAPI g_CreateCompatibleBitmap(HDC hdc, int w, int h)
{
    gdi_init();
    if (!gdi_get_dc(hdc))
        return NULL;
    return make_bitmap(w, h, compatible_bpp(hdc), NULL, 0);
}
RL_EXPORT("gdi32.dll", "CreateCompatibleBitmap", g_CreateCompatibleBitmap);
RL_EXPORT("gdi32.dll", "CreateDiscardableBitmap", g_CreateCompatibleBitmap);

int gdi_set_dib_bits(struct gdi_bitmap *b, UINT start, UINT lines, const void *bits, const BITMAPINFO *bmi, UINT usage);

static HBITMAP WINAPI g_CreateDIBitmap(HDC hdc, const BITMAPINFOHEADER *bih, DWORD init, const void *bits,
                                       const BITMAPINFO *bmi, UINT usage)
{
    gdi_init();
    if (!bih) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    int w = bih->biWidth, h = bih->biHeight < 0 ? -bih->biHeight : bih->biHeight;
    int bpp = hdc ? compatible_bpp(hdc) : 32;
    HBITMAP hbm = make_bitmap(w, h, bpp, NULL, 0);
    if (hbm && (init & 4 /* CBM_INIT */) && bits && bmi) {
        struct gdi_bitmap *b = gdi_get_bitmap(hbm);
        if (b && !b->h.stock)
            gdi_set_dib_bits(b, 0, (UINT)h, bits, bmi, usage);
    }
    return hbm;
}
RL_EXPORT("gdi32.dll", "CreateDIBitmap", g_CreateDIBitmap);

static HBITMAP WINAPI g_CreateDIBSection(HDC hdc, const BITMAPINFO *bmi, UINT usage, void **bits, HANDLE section,
                                         DWORD offset)
{
    gdi_init();
    if (bits)
        *bits = NULL;
    if (!bmi || bmi->bmiHeader.biSize < sizeof(BITMAPINFOHEADER) || bmi->bmiHeader.biWidth <= 0 ||
        !bmi->bmiHeader.biHeight || bmi->bmiHeader.biPlanes != 1) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    const BITMAPINFOHEADER *h = &bmi->bmiHeader;
    int height = h->biHeight < 0 ? -h->biHeight : h->biHeight;
    struct gdi_bitmap *b = gdi_bitmap_new(h->biWidth, height, h->biBitCount, h->biHeight < 0, 1);
    if (!b) {
        rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    if (!gdi_bitmap_format(b, bmi, usage)) {
        gdi_bitmap_free(b);
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (section)
        FIXME("CreateDIBSection with a file mapping: using private memory");
    b->section = section;
    b->offset = offset;
    b->bih = *h;
    b->bih.biSize = sizeof(BITMAPINFOHEADER);
    if (!b->bih.biSizeImage)
        b->bih.biSizeImage = (DWORD)(b->stride * height);
    HBITMAP hbm = add_object(b, WH_BITMAP);
    if (hbm && bits)
        *bits = b->bits;
    TRACE("CreateDIBSection %dx%d %d bpp %s -> %p", b->width, b->height, b->bpp, b->topdown ? "top-down" : "bottom-up", hbm);
    return hbm;
}
RL_EXPORT("gdi32.dll", "CreateDIBSection", g_CreateDIBSection);

static LONG WINAPI g_GetBitmapBits(HBITMAP hbm, LONG count, void *bits)
{
    struct gdi_bitmap *b = gdi_get_bitmap(hbm);
    if (!b)
        return 0;
    int ddb_stride = ((b->width * b->bpp + 15) / 16) * 2;
    LONG total = ddb_stride * b->height;
    if (!bits)
        return total;
    if (count > total)
        count = total;
    for (LONG done = 0, y = 0; done < count; y++) {
        LONG n = count - done < ddb_stride ? count - done : ddb_stride;
        const uint8_t *row = b->bits + (size_t)(b->topdown ? y : b->height - 1 - y) * b->stride;
        memcpy((uint8_t *)bits + done, row, (size_t)n);
        done += n;
    }
    return count;
}
RL_EXPORT("gdi32.dll", "GetBitmapBits", g_GetBitmapBits);

static LONG WINAPI g_SetBitmapBits(HBITMAP hbm, DWORD count, const void *bits)
{
    struct gdi_bitmap *b = gdi_get_bitmap(hbm);
    if (!b || !bits)
        return 0;
    int ddb_stride = ((b->width * b->bpp + 15) / 16) * 2;
    DWORD total = (DWORD)(ddb_stride * b->height);
    if (count > total)
        count = total;
    for (DWORD done = 0, y = 0; done < count; y++) {
        DWORD n = count - done < (DWORD)ddb_stride ? count - done : (DWORD)ddb_stride;
        uint8_t *row = b->bits + (size_t)(b->topdown ? y : (DWORD)b->height - 1 - y) * b->stride;
        memcpy(row, (const uint8_t *)bits + done, n);
        done += n;
    }
    return (LONG)count;
}
RL_EXPORT("gdi32.dll", "SetBitmapBits", g_SetBitmapBits);

static BOOL WINAPI g_GetBitmapDimensionEx(HBITMAP hbm, SIZE *sz)
{
    if (!gdi_get_bitmap(hbm) || !sz)
        return FALSE;
    *sz = (SIZE){ 0, 0 };
    return TRUE;
}
RL_EXPORT("gdi32.dll", "GetBitmapDimensionEx", g_GetBitmapDimensionEx);

/* ==================================================================== */
/* Objects                                                               */
/* ==================================================================== */

#define OBJ_PEN 1
#define OBJ_BRUSH 2
#define OBJ_DC 3
#define OBJ_PAL 5
#define OBJ_FONT 6
#define OBJ_BITMAP 7
#define OBJ_REGION 8
#define OBJ_MEMDC 10

static DWORD WINAPI g_GetObjectType(HGDIOBJ h)
{
    gdi_init();
    switch (wh_type(h)) {
    case WH_PEN: return OBJ_PEN;
    case WH_BRUSH: return OBJ_BRUSH;
    case WH_DC: {
        struct gdi_dc *dc = wh_get(h, WH_DC);
        return dc->kind == DC_MEMORY ? OBJ_MEMDC : OBJ_DC;
    }
    case WH_PALETTE: return OBJ_PAL;
    case WH_FONT: return OBJ_FONT;
    case WH_BITMAP: return OBJ_BITMAP;
    case WH_RGN: return OBJ_REGION;
    }
    rl_set_last_error(ERROR_INVALID_HANDLE);
    return 0;
}
RL_EXPORT("gdi32.dll", "GetObjectType", g_GetObjectType);

static int get_object(HGDIOBJ h, int size, void *out, int unicode)
{
    gdi_init();
    void *o = wh_get(h, WH_ANY);
    int type = wh_type(h);
    switch (type) {
    case WH_BITMAP: {
        struct gdi_bitmap *b = o;
        DIBSECTION ds;
        memset(&ds, 0, sizeof ds);
        ds.dsBm.bmType = 0;
        ds.dsBm.bmWidth = b->width;
        ds.dsBm.bmHeight = b->height;
        ds.dsBm.bmWidthBytes = b->dib ? b->stride : ((b->width * b->bpp + 15) / 16) * 2;
        ds.dsBm.bmPlanes = 1;
        ds.dsBm.bmBitsPixel = (WORD)b->bpp;
        ds.dsBm.bmBits = b->dib ? b->bits : NULL;
        if (!out)
            return b->dib ? (int)sizeof(DIBSECTION) : (int)sizeof(BITMAP);
        if (b->dib && size >= (int)sizeof(DIBSECTION)) {
            ds.dsBmih = b->bih;
            memcpy(ds.dsBitfields, b->masks, sizeof ds.dsBitfields);
            ds.dshSection = b->section;
            ds.dsOffset = b->offset;
            memcpy(out, &ds, sizeof ds);
            return sizeof ds;
        }
        if (size < (int)sizeof(BITMAP))
            return 0;
        memcpy(out, &ds.dsBm, sizeof(BITMAP));
        return sizeof(BITMAP);
    }
    case WH_BRUSH: {
        if (!out)
            return sizeof(LOGBRUSH);
        int n = size < (int)sizeof(LOGBRUSH) ? size : (int)sizeof(LOGBRUSH);
        memcpy(out, &((struct gdi_brush *)o)->lb, (size_t)n);
        return n;
    }
    case WH_PEN: {
        if (!out)
            return sizeof(LOGPEN);
        int n = size < (int)sizeof(LOGPEN) ? size : (int)sizeof(LOGPEN);
        memcpy(out, &((struct gdi_pen *)o)->lp, (size_t)n);
        return n;
    }
    case WH_FONT: {
        const LOGFONTW *lf = &((struct gdi_font *)o)->lf;
        if (unicode) {
            if (!out)
                return sizeof(LOGFONTW);
            int n = size < (int)sizeof(LOGFONTW) ? size : (int)sizeof(LOGFONTW);
            memcpy(out, lf, (size_t)n);
            return n;
        }
        LOGFONTA a;
        memcpy(&a, lf, offsetof(LOGFONTA, lfFaceName));
        rl_w2a(lf->lfFaceName, -1, a.lfFaceName, 32);
        if (!out)
            return sizeof(LOGFONTA);
        int n = size < (int)sizeof(LOGFONTA) ? size : (int)sizeof(LOGFONTA);
        memcpy(out, &a, (size_t)n);
        return n;
    }
    case WH_PALETTE:
        if (!out || size < 2)
            return 2;
        *(WORD *)out = (WORD)((struct gdi_palette *)o)->count;
        return 2;
    }
    rl_set_last_error(ERROR_INVALID_HANDLE);
    return 0;
}

static int WINAPI g_GetObjectW(HGDIOBJ h, int size, void *out) { return get_object(h, size, out, 1); }
static int WINAPI g_GetObjectA(HGDIOBJ h, int size, void *out) { return get_object(h, size, out, 0); }
RL_EXPORT("gdi32.dll", "GetObjectW", g_GetObjectW);
RL_EXPORT("gdi32.dll", "GetObjectA", g_GetObjectA);

static BOOL WINAPI g_DeleteObject(HGDIOBJ h)
{
    gdi_init();
    int type = wh_type(h);
    struct gdi_hdr *o = wh_get(h, WH_ANY);
    if (!o || type == WH_WINDOW || type == WH_MENU || type == WH_ICON || type == WH_DC || type == WH_HOOK) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (o->stock)
        return TRUE;
    if (o->selected) {
        o->deleted = 1;
        return TRUE;
    }
    object_free(h, o);
    return TRUE;
}
RL_EXPORT("gdi32.dll", "DeleteObject", g_DeleteObject);

static HGDIOBJ WINAPI g_SelectObject(HDC hdc, HGDIOBJ h)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return NULL;
    struct gdi_hdr *o = wh_get(h, WH_ANY);
    HGDIOBJ *slot = NULL;
    switch (wh_type(h)) {
    case WH_BITMAP:
        if (dc->kind != DC_MEMORY) {
            rl_set_last_error(ERROR_INVALID_PARAMETER);
            return NULL;
        }
        if (dc->bitmap == h)
            return h;
        if (o->selected && !o->stock) {
            /* A bitmap can be selected into one DC at a time. */
            rl_set_last_error(ERROR_INVALID_PARAMETER);
            return NULL;
        }
        slot = &dc->bitmap;
        break;
    case WH_BRUSH: slot = &dc->brush; break;
    case WH_PEN: slot = &dc->pen; break;
    case WH_FONT: slot = &dc->font; break;
    case WH_RGN: {
        struct gdi_rgn *g = (struct gdi_rgn *)o;
        dc->has_clip = 1;
        dc->clip = g->r;
        return (HGDIOBJ)(uintptr_t)rgn_type(&g->r);
    }
    default:
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return NULL;
    }
    HGDIOBJ old = *slot;
    if (old == h)
        return old;
    select_into(h);
    *slot = h;
    deselect(old);
    return old;
}
RL_EXPORT("gdi32.dll", "SelectObject", g_SelectObject);

static HGDIOBJ WINAPI g_GetCurrentObject(HDC hdc, UINT type)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return NULL;
    switch (type) {
    case OBJ_PEN: return dc->pen;
    case OBJ_BRUSH: return dc->brush;
    case OBJ_PAL: return dc->palette;
    case OBJ_FONT: return dc->font;
    case OBJ_BITMAP: return dc->kind == DC_MEMORY ? dc->bitmap : NULL;
    }
    return NULL;
}
RL_EXPORT("gdi32.dll", "GetCurrentObject", g_GetCurrentObject);

/* ==================================================================== */
/* DC attributes                                                         */
/* ==================================================================== */

#define DC_ATTR(name, field, type, err)                                  \
    static type WINAPI g_Set##name(HDC hdc, type v)                       \
    {                                                                    \
        struct gdi_dc *dc = gdi_get_dc(hdc);                              \
        if (!dc)                                                         \
            return err;                                                  \
        type old = (type)dc->field;                                      \
        dc->field = v;                                                   \
        return old;                                                      \
    }                                                                    \
    static type WINAPI g_Get##name(HDC hdc)                              \
    {                                                                    \
        struct gdi_dc *dc = gdi_get_dc(hdc);                              \
        return dc ? (type)dc->field : err;                               \
    }                                                                    \
    RL_EXPORT("gdi32.dll", "Set" #name, g_Set##name);                     \
    RL_EXPORT("gdi32.dll", "Get" #name, g_Get##name);

DC_ATTR(BkColor, bk_color, COLORREF, CLR_INVALID)
DC_ATTR(TextColor, text_color, COLORREF, CLR_INVALID)
DC_ATTR(BkMode, bk_mode, int, 0)
DC_ATTR(StretchBltMode, stretch_mode, int, 0)
DC_ATTR(ROP2, rop2, int, 0)
DC_ATTR(PolyFillMode, poly_fill, int, 0)
DC_ATTR(GraphicsMode, gm, int, 0)
DC_ATTR(DCBrushColor, dc_brush_color, COLORREF, CLR_INVALID)
DC_ATTR(DCPenColor, dc_pen_color, COLORREF, CLR_INVALID)
DC_ATTR(Layout, layout, DWORD, (DWORD)-1)

static UINT WINAPI g_SetTextAlign(HDC hdc, UINT a)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return (UINT)-1;
    UINT old = (UINT)dc->text_align;
    dc->text_align = (int)a;
    return old;
}
RL_EXPORT("gdi32.dll", "SetTextAlign", g_SetTextAlign);

static UINT WINAPI g_GetTextAlign(HDC hdc)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    return dc ? (UINT)dc->text_align : (UINT)-1;
}
RL_EXPORT("gdi32.dll", "GetTextAlign", g_GetTextAlign);

static int WINAPI g_SetMapMode(HDC hdc, int mode)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || mode < 1 || mode > 8)
        return 0;
    int old = dc->map_mode;
    dc->map_mode = mode;
    return old;
}
RL_EXPORT("gdi32.dll", "SetMapMode", g_SetMapMode);

static int WINAPI g_GetMapMode(HDC hdc)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    return dc ? dc->map_mode : 0;
}
RL_EXPORT("gdi32.dll", "GetMapMode", g_GetMapMode);

#define ORG_FUNC(name, field)                                            \
    static BOOL WINAPI g_Set##name(HDC hdc, int x, int y, POINT *old)     \
    {                                                                    \
        struct gdi_dc *dc = gdi_get_dc(hdc);                              \
        if (!dc)                                                         \
            return FALSE;                                                \
        if (old)                                                         \
            *old = dc->field;                                            \
        dc->field = (POINT){ x, y };                                     \
        return TRUE;                                                     \
    }                                                                    \
    static BOOL WINAPI g_Get##name(HDC hdc, POINT *p)                    \
    {                                                                    \
        struct gdi_dc *dc = gdi_get_dc(hdc);                              \
        if (!dc || !p)                                                   \
            return FALSE;                                                \
        *p = dc->field;                                                  \
        return TRUE;                                                     \
    }                                                                    \
    RL_EXPORT("gdi32.dll", "Set" #name, g_Set##name);                     \
    RL_EXPORT("gdi32.dll", "Get" #name, g_Get##name);

ORG_FUNC(ViewportOrgEx, vp_org)
ORG_FUNC(WindowOrgEx, win_org)
ORG_FUNC(BrushOrgEx, brush_org)

static BOOL WINAPI g_OffsetViewportOrgEx(HDC hdc, int x, int y, POINT *old)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (old)
        *old = dc->vp_org;
    dc->vp_org.x += x;
    dc->vp_org.y += y;
    return TRUE;
}
RL_EXPORT("gdi32.dll", "OffsetViewportOrgEx", g_OffsetViewportOrgEx);

static BOOL WINAPI g_OffsetWindowOrgEx(HDC hdc, int x, int y, POINT *old)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (old)
        *old = dc->win_org;
    dc->win_org.x += x;
    dc->win_org.y += y;
    return TRUE;
}
RL_EXPORT("gdi32.dll", "OffsetWindowOrgEx", g_OffsetWindowOrgEx);

static BOOL WINAPI g_SetViewportExtEx(HDC hdc, int x, int y, SIZE *old)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (old)
        *old = dc->vp_ext;
    dc->vp_ext = (SIZE){ x, y };
    return TRUE;
}
RL_EXPORT("gdi32.dll", "SetViewportExtEx", g_SetViewportExtEx);

static BOOL WINAPI g_SetWindowExtEx(HDC hdc, int x, int y, SIZE *old)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (old)
        *old = dc->win_ext;
    dc->win_ext = (SIZE){ x, y };
    return TRUE;
}
RL_EXPORT("gdi32.dll", "SetWindowExtEx", g_SetWindowExtEx);

static BOOL WINAPI g_DPtoLP(HDC hdc, POINT *p, int n) { return gdi_get_dc(hdc) != NULL; }
RL_EXPORT("gdi32.dll", "DPtoLP", g_DPtoLP);
RL_EXPORT("gdi32.dll", "LPtoDP", g_DPtoLP);

static BOOL WINAPI g_GdiFlush(void) { return TRUE; }
RL_EXPORT("gdi32.dll", "GdiFlush", g_GdiFlush);
static DWORD WINAPI g_GdiSetBatchLimit(DWORD n) { return 1; }
RL_EXPORT("gdi32.dll", "GdiSetBatchLimit", g_GdiSetBatchLimit);
static DWORD WINAPI g_GdiGetBatchLimit(void) { return 1; }
RL_EXPORT("gdi32.dll", "GdiGetBatchLimit", g_GdiGetBatchLimit);

/* ==================================================================== */
/* Device caps                                                           */
/* ==================================================================== */

#define HORZSIZE 4
#define VERTSIZE 6
#define HORZRES 8
#define VERTRES 10
#define BITSPIXEL 12
#define PLANES 14
#define NUMCOLORS 24
#define RASTERCAPS 38
#define LOGPIXELSX 88
#define LOGPIXELSY 90
#define SIZEPALETTE 104
#define NUMRESERVED 106
#define COLORRES 108
#define PHYSICALWIDTH 110
#define PHYSICALHEIGHT 111
#define VREFRESH 116
#define DESKTOPVERTRES 117
#define DESKTOPHORZRES 118

static int WINAPI g_GetDeviceCaps(HDC hdc, int index)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return 0;
    int sw, sh;
    win_screen_size(&sw, &sh);
    switch (index) {
    case 0 /* DRIVERVERSION */: return 0x4000;
    case 2 /* TECHNOLOGY */: return 1;   /* DT_RASDISPLAY */
    case HORZSIZE: return sw * 254 / 960;
    case VERTSIZE: return sh * 254 / 960;
    case HORZRES: case DESKTOPHORZRES: return sw;
    case VERTRES: case DESKTOPVERTRES: return sh;
    case BITSPIXEL: return 32;
    case PLANES: return 1;
    case 16 /* NUMBRUSHES */: case 18 /* NUMPENS */: return -1;
    case 22 /* NUMFONTS */: return 0;
    case NUMCOLORS: return -1;
    case 26 /* PDEVICESIZE */: return 0;
    case 28 /* CURVECAPS */: return 0xff;
    case 30 /* LINECAPS */: return 0xfe;
    case 32 /* POLYGONALCAPS */: return 0xff;
    case 34 /* TEXTCAPS */: return 0x7807;
    case 36 /* CLIPCAPS */: return 1;
    case RASTERCAPS: return 0x7e99;   /* BITBLT|BITMAP64|GDI20_OUTPUT|DI_BITMAP|DIBTODEV|BIGFONT|STRETCHBLT|FLOODFILL|STRETCHDIB|DEVBITS */
    case 40 /* ASPECTX */: case 42 /* ASPECTY */: return 36;
    case 44 /* ASPECTXY */: return 51;
    case LOGPIXELSX: case LOGPIXELSY: return 96;
    case SIZEPALETTE: return 0;
    case NUMRESERVED: return 20;
    case COLORRES: return 24;
    case PHYSICALWIDTH: case PHYSICALHEIGHT: case 112: case 113: case 114: case 115: return 0;
    case VREFRESH: return 60;
    case 119 /* BLTALIGNMENT */: return 0;
    case 120 /* SHADEBLENDCAPS */: return 0;
    case 121 /* COLORMGMTCAPS */: return 0;
    }
    return 0;
}
RL_EXPORT("gdi32.dll", "GetDeviceCaps", g_GetDeviceCaps);

/* ==================================================================== */
/* Text                                                                  */
/* ==================================================================== */

static void cell_size(struct gdi_dc *dc, int *cw, int *ch)
{
    struct gdi_font *f = dc ? wh_get(dc->font, WH_FONT) : NULL;
    int h = f ? (f->lf.lfHeight < 0 ? -f->lf.lfHeight : f->lf.lfHeight) : 0;
    if (!h || h == 16) {
        *cw = GDI_CHAR_W;
        *ch = GDI_CHAR_H;
        return;
    }
    *ch = h;
    *cw = f->lf.lfWidth > 0 ? f->lf.lfWidth : (h + 1) / 2;
    if (*cw < 1)
        *cw = 1;
}

static BOOL WINAPI g_GetTextExtentPoint32W(HDC hdc, LPCWSTR s, int n, SIZE *sz)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !sz || n < 0) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    int cw, ch;
    cell_size(dc, &cw, &ch);
    sz->cx = n * cw;
    sz->cy = ch;
    return TRUE;
}
RL_EXPORT("gdi32.dll", "GetTextExtentPoint32W", g_GetTextExtentPoint32W);
RL_EXPORT("gdi32.dll", "GetTextExtentPointW", g_GetTextExtentPoint32W);

static BOOL WINAPI g_GetTextExtentPoint32A(HDC hdc, LPCSTR s, int n, SIZE *sz)
{
    return g_GetTextExtentPoint32W(hdc, NULL, n, sz);
}
RL_EXPORT("gdi32.dll", "GetTextExtentPoint32A", g_GetTextExtentPoint32A);
RL_EXPORT("gdi32.dll", "GetTextExtentPointA", g_GetTextExtentPoint32A);

static BOOL WINAPI g_GetTextExtentExPointW(HDC hdc, LPCWSTR s, int n, int max, int *fit, int *dx, SIZE *sz)
{
    if (!g_GetTextExtentPoint32W(hdc, s, n, sz))
        return FALSE;
    int cw = n ? sz->cx / n : GDI_CHAR_W;
    if (fit)
        *fit = cw ? (max / cw < n ? max / cw : n) : n;
    if (dx)
        for (int i = 0; i < n; i++)
            dx[i] = (i + 1) * cw;
    return TRUE;
}
RL_EXPORT("gdi32.dll", "GetTextExtentExPointW", g_GetTextExtentExPointW);

static BOOL text_metrics(HDC hdc, TEXTMETRICW *tm)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !tm)
        return FALSE;
    int cw, ch;
    cell_size(dc, &cw, &ch);
    struct gdi_font *f = wh_get(dc->font, WH_FONT);
    memset(tm, 0, sizeof *tm);
    tm->tmHeight = ch;
    tm->tmAscent = ch * 13 / 16;
    tm->tmDescent = ch - tm->tmAscent;
    tm->tmAveCharWidth = cw;
    tm->tmMaxCharWidth = cw;
    tm->tmWeight = f && f->lf.lfWeight ? f->lf.lfWeight : 400;
    tm->tmDigitizedAspectX = tm->tmDigitizedAspectY = 96;
    tm->tmFirstChar = 0x20;
    tm->tmLastChar = 0xff;
    tm->tmDefaultChar = '?';
    tm->tmBreakChar = ' ';
    tm->tmItalic = f ? f->lf.lfItalic : 0;
    tm->tmUnderlined = f ? f->lf.lfUnderline : 0;
    tm->tmStruckOut = f ? f->lf.lfStrikeOut : 0;
    tm->tmPitchAndFamily = 0x30;   /* FF_MODERN, fixed pitch */
    tm->tmCharSet = 0;
    return TRUE;
}

static BOOL WINAPI g_GetTextMetricsW(HDC hdc, TEXTMETRICW *tm) { return text_metrics(hdc, tm); }
RL_EXPORT("gdi32.dll", "GetTextMetricsW", g_GetTextMetricsW);

static BOOL WINAPI g_GetTextMetricsA(HDC hdc, TEXTMETRICA *tm)
{
    TEXTMETRICW w;
    if (!tm || !text_metrics(hdc, &w))
        return FALSE;
    memcpy(tm, &w, offsetof(TEXTMETRICA, tmFirstChar));
    tm->tmFirstChar = (BYTE)w.tmFirstChar;
    tm->tmLastChar = (BYTE)w.tmLastChar;
    tm->tmDefaultChar = (BYTE)w.tmDefaultChar;
    tm->tmBreakChar = (BYTE)w.tmBreakChar;
    tm->tmItalic = w.tmItalic;
    tm->tmUnderlined = w.tmUnderlined;
    tm->tmStruckOut = w.tmStruckOut;
    tm->tmPitchAndFamily = w.tmPitchAndFamily;
    tm->tmCharSet = w.tmCharSet;
    return TRUE;
}
RL_EXPORT("gdi32.dll", "GetTextMetricsA", g_GetTextMetricsA);

static BOOL WINAPI g_GetCharWidth32W(HDC hdc, UINT first, UINT last, int *out)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !out || last < first)
        return FALSE;
    int cw, ch;
    cell_size(dc, &cw, &ch);
    for (UINT c = first; c <= last; c++)
        out[c - first] = cw;
    return TRUE;
}
RL_EXPORT("gdi32.dll", "GetCharWidth32W", g_GetCharWidth32W);
RL_EXPORT("gdi32.dll", "GetCharWidth32A", g_GetCharWidth32W);
RL_EXPORT("gdi32.dll", "GetCharWidthW", g_GetCharWidth32W);
RL_EXPORT("gdi32.dll", "GetCharWidthA", g_GetCharWidth32W);

static int WINAPI g_GetTextFaceW(HDC hdc, int n, LPWSTR out)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    struct gdi_font *f = dc ? wh_get(dc->font, WH_FONT) : NULL;
    if (!f)
        return 0;
    if (!out)
        return (int)rl_wcslen(f->lf.lfFaceName) + 1;
    rl_wcsncpy_z(out, f->lf.lfFaceName, (size_t)n);
    return (int)rl_wcslen(out) + 1;
}
RL_EXPORT("gdi32.dll", "GetTextFaceW", g_GetTextFaceW);

static int WINAPI g_GetTextFaceA(HDC hdc, int n, LPSTR out)
{
    WCHAR w[32];
    if (!g_GetTextFaceW(hdc, 32, w))
        return 0;
    if (!out)
        return (int)rl_wcslen(w) + 1;
    rl_w2a(w, -1, out, (size_t)n);
    return (int)strlen(out) + 1;
}
RL_EXPORT("gdi32.dll", "GetTextFaceA", g_GetTextFaceA);

static BOOL WINAPI g_TextOutW(HDC hdc, int x, int y, LPCWSTR s, int n) { return gdi_get_dc(hdc) != NULL; }
RL_EXPORT("gdi32.dll", "TextOutW", g_TextOutW);
static BOOL WINAPI g_TextOutA(HDC hdc, int x, int y, LPCSTR s, int n) { return gdi_get_dc(hdc) != NULL; }
RL_EXPORT("gdi32.dll", "TextOutA", g_TextOutA);

static BOOL WINAPI g_ExtTextOutW(HDC hdc, int x, int y, UINT opts, const RECT *r, LPCWSTR s, UINT n, const int *dx)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if ((opts & 2 /* ETO_OPAQUE */) && r)
        gdi_fill(dc, r, PATCOPY, 1, gdi_colorref_rgb(dc->bk_color));
    return TRUE;
}
RL_EXPORT("gdi32.dll", "ExtTextOutW", g_ExtTextOutW);

static BOOL WINAPI g_ExtTextOutA(HDC hdc, int x, int y, UINT opts, const RECT *r, LPCSTR s, UINT n, const int *dx)
{
    return g_ExtTextOutW(hdc, x, y, opts, r, NULL, n, dx);
}
RL_EXPORT("gdi32.dll", "ExtTextOutA", g_ExtTextOutA);

/* DrawText(Ex): measures (DT_CALCRECT) and returns the text height. */
#define DT_SINGLELINE 0x20
#define DT_CALCRECT 0x400

static int draw_text(HDC hdc, int len, const void *text, int unicode, RECT *r, UINT fmt)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !r)
        return 0;
    int cw, ch;
    cell_size(dc, &cw, &ch);
    if (len < 0)
        len = text ? (int)(unicode ? rl_wcslen(text) : strlen(text)) : 0;
    int lines = 1, col = 0, widest = 0;
    for (int i = 0; i < len; i++) {
        int c = unicode ? ((const WCHAR *)text)[i] : ((const unsigned char *)text)[i];
        if (c == '\n' && !(fmt & DT_SINGLELINE)) {
            lines++;
            col = 0;
        } else if (c != '\r') {
            if (++col > widest)
                widest = col;
        }
    }
    if (fmt & DT_CALCRECT) {
        r->right = r->left + widest * cw;
        r->bottom = r->top + lines * ch;
    }
    return lines * ch;
}

static int WINAPI u_DrawTextExW(HDC hdc, LPWSTR s, int n, LPRECT r, UINT fmt, DRAWTEXTPARAMS *p)
{
    int h = draw_text(hdc, n, s, 1, r, fmt);
    if (p && h)
        p->uiLengthDrawn = (UINT)(n < 0 ? (s ? (int)rl_wcslen(s) : 0) : n);
    return h;
}
RL_EXPORT("user32.dll", "DrawTextExW", u_DrawTextExW);

static int WINAPI u_DrawTextExA(HDC hdc, LPSTR s, int n, LPRECT r, UINT fmt, DRAWTEXTPARAMS *p)
{
    int h = draw_text(hdc, n, s, 0, r, fmt);
    if (p && h)
        p->uiLengthDrawn = (UINT)(n < 0 ? (s ? (int)strlen(s) : 0) : n);
    return h;
}
RL_EXPORT("user32.dll", "DrawTextExA", u_DrawTextExA);

static int WINAPI u_DrawTextW(HDC hdc, LPCWSTR s, int n, LPRECT r, UINT fmt) { return draw_text(hdc, n, s, 1, r, fmt); }
RL_EXPORT("user32.dll", "DrawTextW", u_DrawTextW);
static int WINAPI u_DrawTextA(HDC hdc, LPCSTR s, int n, LPRECT r, UINT fmt) { return draw_text(hdc, n, s, 0, r, fmt); }
RL_EXPORT("user32.dll", "DrawTextA", u_DrawTextA);

/* ==================================================================== */
/* Shapes (drawn into memory DCs only)                                   */
/* ==================================================================== */

static uint32_t pen_rgb(struct gdi_dc *dc, int *null_pen)
{
    struct gdi_pen *p = wh_get(dc->pen, WH_PEN);
    *null_pen = !p || p->lp.lopnStyle == PS_NULL;
    if (dc->pen == gdi_stock_object(DC_PEN))
        return gdi_colorref_rgb(dc->dc_pen_color);
    return p ? gdi_colorref_rgb(p->lp.lopnColor) : 0;
}

static BOOL WINAPI g_MoveToEx(HDC hdc, int x, int y, POINT *old)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (old)
        *old = dc->pos;
    dc->pos = (POINT){ x, y };
    return TRUE;
}
RL_EXPORT("gdi32.dll", "MoveToEx", g_MoveToEx);

static void draw_line(struct gdi_dc *dc, int x0, int y0, int x1, int y1)
{
    struct gdi_bitmap *b = gdi_dc_bitmap(dc);
    int null_pen;
    uint32_t rgb = pen_rgb(dc, &null_pen);
    if (!b || null_pen)
        return;
    x0 += dc->vp_org.x - dc->win_org.x; x1 += dc->vp_org.x - dc->win_org.x;
    y0 += dc->vp_org.y - dc->win_org.y; y1 += dc->vp_org.y - dc->win_org.y;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    /* The end point is not drawn, as in GDI. */
    while (x0 != x1 || y0 != y1) {
        if (x0 >= 0 && y0 >= 0 && x0 < b->width && y0 < b->height)
            gdi_put_pixel(b, x0, y0, rgb);
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static BOOL WINAPI g_LineTo(HDC hdc, int x, int y)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    draw_line(dc, dc->pos.x, dc->pos.y, x, y);
    dc->pos = (POINT){ x, y };
    return TRUE;
}
RL_EXPORT("gdi32.dll", "LineTo", g_LineTo);

static BOOL WINAPI g_Polyline(HDC hdc, const POINT *pts, int n)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !pts)
        return FALSE;
    for (int i = 1; i < n; i++)
        draw_line(dc, pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y);
    return TRUE;
}
RL_EXPORT("gdi32.dll", "Polyline", g_Polyline);

static BOOL WINAPI g_Polygon(HDC hdc, const POINT *pts, int n)
{
    if (!g_Polyline(hdc, pts, n))
        return FALSE;
    if (n > 1)
        draw_line(gdi_get_dc(hdc), pts[n - 1].x, pts[n - 1].y, pts[0].x, pts[0].y);
    return TRUE;
}
RL_EXPORT("gdi32.dll", "Polygon", g_Polygon);

static BOOL WINAPI g_Rectangle(HDC hdc, int l, int t, int r, int b)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (gdi_dc_bitmap(dc)) {
        int null_pen;
        pen_rgb(dc, &null_pen);
        RECT in = { l + !null_pen, t + !null_pen, r - !null_pen, b - !null_pen };
        gdi_fill(dc, &in, PATCOPY, 0, 0);
        if (!null_pen) {
            draw_line(dc, l, t, r - 1, t);
            draw_line(dc, r - 1, t, r - 1, b - 1);
            draw_line(dc, r - 1, b - 1, l, b - 1);
            draw_line(dc, l, b - 1, l, t);
        }
    }
    return TRUE;
}
RL_EXPORT("gdi32.dll", "Rectangle", g_Rectangle);

static BOOL WINAPI g_Ellipse(HDC hdc, int l, int t, int r, int b) { return gdi_get_dc(hdc) != NULL; }
RL_EXPORT("gdi32.dll", "Ellipse", g_Ellipse);
static BOOL WINAPI g_RoundRect(HDC hdc, int l, int t, int r, int b, int w, int h) { return g_Rectangle(hdc, l, t, r, b); }
RL_EXPORT("gdi32.dll", "RoundRect", g_RoundRect);

/* user32 rectangle drawing */
static int WINAPI u_FillRect(HDC hdc, const RECT *r, HBRUSH brush)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !r)
        return 0;
    /* (HBRUSH)(COLOR_xxx + 1) means a system colour brush. */
    if ((uintptr_t)brush <= 31) {
        typedef HBRUSH (WINAPI *gscb_t)(int);
        const struct rl_export *e = rl_builtin_lookup("user32.dll", "GetSysColorBrush", 0);
        brush = e ? ((gscb_t)e->addr)((int)(uintptr_t)brush - 1) : gdi_stock_object(WHITE_BRUSH);
    }
    if (!wh_get(brush, WH_BRUSH))
        return 0;
    HBRUSH old = dc->brush;
    dc->brush = brush;
    gdi_fill(dc, r, PATCOPY, 0, 0);
    dc->brush = old;
    return 1;
}
RL_EXPORT("user32.dll", "FillRect", u_FillRect);

static int WINAPI u_FrameRect(HDC hdc, const RECT *r, HBRUSH brush)
{
    if (!r)
        return 0;
    RECT e[4] = { { r->left, r->top, r->right, r->top + 1 }, { r->left, r->bottom - 1, r->right, r->bottom },
                  { r->left, r->top, r->left + 1, r->bottom }, { r->right - 1, r->top, r->right, r->bottom } };
    for (int i = 0; i < 4; i++)
        if (!u_FillRect(hdc, &e[i], brush))
            return 0;
    return 1;
}
RL_EXPORT("user32.dll", "FrameRect", u_FrameRect);

static BOOL WINAPI u_InvertRect(HDC hdc, const RECT *r)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc || !r)
        return FALSE;
    gdi_fill(dc, r, 0x00550009 /* DSTINVERT */, 0, 0);
    return TRUE;
}
RL_EXPORT("user32.dll", "InvertRect", u_InvertRect);

static BOOL WINAPI u_DrawFocusRect(HDC hdc, const RECT *r) { return gdi_get_dc(hdc) && r; }
RL_EXPORT("user32.dll", "DrawFocusRect", u_DrawFocusRect);
static BOOL WINAPI u_DrawEdge(HDC hdc, RECT *r, UINT edge, UINT flags) { return gdi_get_dc(hdc) && r; }
RL_EXPORT("user32.dll", "DrawEdge", u_DrawEdge);
static BOOL WINAPI u_DrawFrameControl(HDC hdc, RECT *r, UINT type, UINT state) { return gdi_get_dc(hdc) && r; }
RL_EXPORT("user32.dll", "DrawFrameControl", u_DrawFrameControl);
