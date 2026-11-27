/* gdi32 pixels: bitmap formats (1/4/8 bpp with colour tables, 16 bpp 555
 * or 565, 24 bpp, 32 bpp), BitBlt/StretchBlt/PatBlt, StretchDIBits,
 * SetDIBitsToDevice, GetDIBits/SetDIBits, Get/SetPixel, and presenting
 * blits to the shown window through rl_video_present_frame.
 *
 * A blit from a bitmap to the window DC of the shown window (the game's
 * viewport) is a frame: when it covers the whole client area unscaled and
 * the source is 32 bpp BGRX or 16 bpp 565, the source rows go to the video
 * layer as they are (negative pitch for bottom-up DIBs); anything else is
 * converted or composited into a 32 bpp copy of the client area first.
 * Blits to other windows draw nothing. */
#include "gdi32_private.h"

#include <stdlib.h>
#include <string.h>

/* ==================================================================== */
/* Bitmap objects                                                        */
/* ==================================================================== */

struct gdi_bitmap *gdi_bitmap_new(int width, int height, int bpp, int topdown, int dib)
{
    if (width <= 0 || height <= 0 || width > 32768 || height > 32768)
        return NULL;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        return NULL;
    struct gdi_bitmap *b = calloc(1, sizeof *b);
    b->h.type = WH_BITMAP;
    b->width = width;
    b->height = height;
    b->bpp = bpp;
    b->topdown = topdown;
    b->dib = dib;
    /* DIB rows are DWORD aligned, DDB rows WORD aligned. */
    b->stride = dib ? ((width * bpp + 31) / 32) * 4 : ((width * bpp + 15) / 16) * 2;
    size_t size = (size_t)b->stride * (size_t)height;
    if (posix_memalign((void **)&b->bits, 64, size ? size : 1)) {
        free(b);
        return NULL;
    }
    memset(b->bits, 0, size);
    b->own_bits = 1;
    if (bpp == 16) {
        b->masks[0] = 0x7c00; b->masks[1] = 0x03e0; b->masks[2] = 0x001f;
    } else if (bpp >= 24) {
        b->masks[0] = 0xff0000; b->masks[1] = 0x00ff00; b->masks[2] = 0x0000ff;
    } else {
        /* Monochrome and the default colour table. */
        b->ncolors = 1 << bpp;
        for (int i = 0; i < b->ncolors; i++) {
            BYTE v = (BYTE)(bpp == 1 ? (i ? 255 : 0) : i * 255 / (b->ncolors - 1));
            b->colors[i] = (RGBQUAD){ v, v, v, 0 };
        }
    }
    b->bih.biSize = sizeof(BITMAPINFOHEADER);
    b->bih.biWidth = width;
    b->bih.biHeight = topdown ? -height : height;
    b->bih.biPlanes = 1;
    b->bih.biBitCount = (WORD)bpp;
    return b;
}

void gdi_bitmap_free(struct gdi_bitmap *b)
{
    if (!b)
        return;
    if (b->own_bits)
        free(b->bits);
    free(b);
}

int gdi_bitmap_format(struct gdi_bitmap *b, const BITMAPINFO *bmi, UINT usage)
{
    const BITMAPINFOHEADER *h = &bmi->bmiHeader;
    const uint8_t *after = (const uint8_t *)bmi + h->biSize;
    if (h->biCompression == BI_BITFIELDS) {
        if (b->bpp != 16 && b->bpp != 32)
            return 0;
        /* BITMAPV4/V5 headers carry the masks inside the header. */
        const DWORD *m = h->biSize >= 52 ? (const DWORD *)((const uint8_t *)bmi + 40) : (const DWORD *)after;
        memcpy(b->masks, m, sizeof b->masks);
        if (!b->masks[0] || !b->masks[1] || !b->masks[2])
            return 0;
    } else if (h->biCompression != BI_RGB) {
        FIXME("DIB compression %u", h->biCompression);
        return 0;
    }
    if (b->bpp <= 8) {
        int n = h->biClrUsed && h->biClrUsed <= (DWORD)(1 << b->bpp) ? (int)h->biClrUsed : 1 << b->bpp;
        b->ncolors = 1 << b->bpp;
        if (usage == DIB_RGB_COLORS) {
            memcpy(b->colors, after, (size_t)n * sizeof(RGBQUAD));
        } else {
            /* DIB_PAL_COLORS: indices into the (default) palette. */
            for (int i = 0; i < n; i++) {
                WORD idx = ((const WORD *)after)[i];
                BYTE v = (BYTE)(idx & 0xff);
                b->colors[i] = (RGBQUAD){ v, v, v, 0 };
            }
        }
    }
    return 1;
}

int gdi_wrap_bits(struct gdi_bitmap *b, const BITMAPINFO *bmi, const void *bits, UINT usage)
{
    const BITMAPINFOHEADER *h = &bmi->bmiHeader;
    memset(b, 0, sizeof *b);
    if (h->biSize < 12 || h->biWidth <= 0 || !h->biHeight)
        return 0;
    if (h->biSize == 12) {
        FIXME("BITMAPCOREHEADER DIBs");
        return 0;
    }
    b->h.type = WH_BITMAP;
    b->width = h->biWidth;
    b->height = h->biHeight < 0 ? -h->biHeight : h->biHeight;
    b->bpp = h->biBitCount;
    b->topdown = h->biHeight < 0;
    b->dib = 1;
    b->stride = ((b->width * b->bpp + 31) / 32) * 4;
    b->bits = (uint8_t *)bits;
    if (b->bpp == 16) {
        b->masks[0] = 0x7c00; b->masks[1] = 0x03e0; b->masks[2] = 0x001f;
    } else if (b->bpp == 24 || b->bpp == 32) {
        b->masks[0] = 0xff0000; b->masks[1] = 0x00ff00; b->masks[2] = 0x0000ff;
    } else if (b->bpp != 1 && b->bpp != 4 && b->bpp != 8) {
        return 0;
    }
    return gdi_bitmap_format(b, bmi, usage);
}

/* ==================================================================== */
/* Pixels                                                                */
/* ==================================================================== */

uint32_t gdi_colorref_rgb(COLORREF c)
{
    return ((c & 0xff) << 16) | (c & 0xff00) | ((c >> 16) & 0xff);
}

COLORREF gdi_rgb_colorref(uint32_t rgb)
{
    return ((rgb & 0xff) << 16) | (rgb & 0xff00) | ((rgb >> 16) & 0xff);
}

static inline uint8_t *row_ptr(const struct gdi_bitmap *b, int y)
{
    return b->bits + (size_t)(b->topdown ? y : b->height - 1 - y) * (size_t)b->stride;
}

static inline int mask_shift(DWORD m) { return m ? __builtin_ctz(m) : 0; }
static inline int mask_bits(DWORD m) { return m ? __builtin_popcount(m) : 0; }

static inline uint32_t channel(DWORD p, DWORD m)
{
    int bits = mask_bits(m);
    if (!bits)
        return 0;
    uint32_t v = (p & m) >> mask_shift(m);
    if (bits >= 8)
        return v >> (bits - 8);
    uint32_t max = (1u << bits) - 1;
    return (v * 255 + max / 2) / max;
}

static inline DWORD pack(uint32_t rgb, const DWORD *masks)
{
    DWORD p = 0;
    for (int c = 0; c < 3; c++) {
        uint32_t v = (rgb >> (16 - 8 * c)) & 0xff;
        int bits = mask_bits(masks[c]);
        if (!bits)
            continue;
        uint32_t s = bits >= 8 ? v << (bits - 8) : v >> (8 - bits);
        p |= (s << mask_shift(masks[c])) & masks[c];
    }
    return p;
}

static int is_bgrx(const struct gdi_bitmap *b)
{
    return b->bpp == 32 && b->masks[0] == 0xff0000 && b->masks[1] == 0xff00 && b->masks[2] == 0xff;
}

static int is_565(const struct gdi_bitmap *b)
{
    return b->bpp == 16 && b->masks[0] == 0xf800 && b->masks[1] == 0x07e0 && b->masks[2] == 0x001f;
}

uint32_t gdi_get_pixel(const struct gdi_bitmap *b, int x, int y)
{
    const uint8_t *row = row_ptr(b, y);
    switch (b->bpp) {
    case 32: {
        DWORD p;
        memcpy(&p, row + 4 * x, 4);
        if (is_bgrx(b))
            return p & 0xffffff;
        return (channel(p, b->masks[0]) << 16) | (channel(p, b->masks[1]) << 8) | channel(p, b->masks[2]);
    }
    case 24:
        return ((uint32_t)row[3 * x + 2] << 16) | ((uint32_t)row[3 * x + 1] << 8) | row[3 * x];
    case 16: {
        WORD p;
        memcpy(&p, row + 2 * x, 2);
        return (channel(p, b->masks[0]) << 16) | (channel(p, b->masks[1]) << 8) | channel(p, b->masks[2]);
    }
    default: {
        int idx;
        if (b->bpp == 8)
            idx = row[x];
        else if (b->bpp == 4)
            idx = (row[x / 2] >> (x & 1 ? 0 : 4)) & 15;
        else
            idx = (row[x / 8] >> (7 - (x & 7))) & 1;
        RGBQUAD q = b->colors[idx];
        return ((uint32_t)q.rgbRed << 16) | ((uint32_t)q.rgbGreen << 8) | q.rgbBlue;
    }
    }
}

static int nearest_index(const struct gdi_bitmap *b, uint32_t rgb)
{
    int best = 0, bestd = 1 << 30;
    int r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, bl = rgb & 0xff;
    for (int i = 0; i < b->ncolors; i++) {
        int dr = r - b->colors[i].rgbRed, dg = g - b->colors[i].rgbGreen, db = bl - b->colors[i].rgbBlue;
        int d = dr * dr + dg * dg + db * db;
        if (d < bestd) {
            bestd = d;
            best = i;
            if (!d)
                break;
        }
    }
    return best;
}

void gdi_put_pixel(struct gdi_bitmap *b, int x, int y, uint32_t rgb)
{
    uint8_t *row = row_ptr(b, y);
    switch (b->bpp) {
    case 32: {
        DWORD p = is_bgrx(b) ? (rgb & 0xffffff) : pack(rgb, b->masks);
        memcpy(row + 4 * x, &p, 4);
        return;
    }
    case 24:
        row[3 * x] = (uint8_t)rgb;
        row[3 * x + 1] = (uint8_t)(rgb >> 8);
        row[3 * x + 2] = (uint8_t)(rgb >> 16);
        return;
    case 16: {
        WORD p = (WORD)pack(rgb, b->masks);
        memcpy(row + 2 * x, &p, 2);
        return;
    }
    case 8:
        row[x] = (uint8_t)nearest_index(b, rgb);
        return;
    case 4: {
        int idx = nearest_index(b, rgb);
        if (x & 1)
            row[x / 2] = (uint8_t)((row[x / 2] & 0xf0) | idx);
        else
            row[x / 2] = (uint8_t)((row[x / 2] & 0x0f) | (idx << 4));
        return;
    }
    default: {
        int idx = nearest_index(b, rgb);
        uint8_t bit = (uint8_t)(0x80 >> (x & 7));
        if (idx)
            row[x / 8] |= bit;
        else
            row[x / 8] &= (uint8_t)~bit;
        return;
    }
    }
}

/* Raster operations: ROP3 applied bitwise to 24-bit pattern, source and
 * destination values. */
static uint32_t rop3(DWORD rop, uint32_t p, uint32_t s, uint32_t d)
{
    unsigned idx = (rop >> 16) & 0xff;
    switch (idx) {
    case 0xcc: return s;
    case 0xf0: return p;
    case 0x00: return 0;
    case 0xff: return 0xffffff;
    case 0x55: return ~d & 0xffffff;
    case 0x66: return s ^ d;
    case 0x88: return s & d;
    case 0xee: return s | d;
    case 0x33: return ~s & 0xffffff;
    case 0x5a: return p ^ d;
    }
    uint32_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (!((idx >> i) & 1))
            continue;
        uint32_t t = ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
        r |= t;
    }
    return r & 0xffffff;
}

static int rop_uses_source(DWORD rop)
{
    unsigned idx = (rop >> 16) & 0xff;
    return ((idx >> 2) & 0x33) != (idx & 0x33);
}

static int rop_uses_dest(DWORD rop)
{
    unsigned idx = (rop >> 16) & 0xff;
    return ((idx >> 1) & 0x55) != (idx & 0x55);
}

uint32_t gdi_brush_pixel(struct gdi_dc *dc, HBRUSH hbrush, int x, int y)
{
    struct gdi_brush *br = wh_get(hbrush, WH_BRUSH);
    if (!br)
        return 0;
    if (hbrush == gdi_stock_object(DC_BRUSH))
        return gdi_colorref_rgb(dc->dc_brush_color);
    if (br->pattern) {
        struct gdi_bitmap *p = br->pattern;
        int px = ((x - dc->brush_org.x) % p->width + p->width) % p->width;
        int py = ((y - dc->brush_org.y) % p->height + p->height) % p->height;
        if (p->bpp == 1) {
            /* Monochrome patterns use the text and background colours. */
            const uint8_t *row = row_ptr(p, py);
            int bit = (row[px / 8] >> (7 - (px & 7))) & 1;
            return gdi_colorref_rgb(bit ? dc->bk_color : dc->text_color);
        }
        return gdi_get_pixel(p, px, py);
    }
    return gdi_colorref_rgb(br->lb.lbColor);
}

void gdi_fill(struct gdi_dc *dc, const RECT *r, DWORD rop, int use_rgb, uint32_t rgb)
{
    struct gdi_bitmap *b = gdi_dc_bitmap(dc);
    if (!b || !r)
        return;
    struct gdi_brush *br = wh_get(dc->brush, WH_BRUSH);
    if (!use_rgb && (!br || br->lb.lbStyle == BS_NULL) && ((rop >> 16) & 0xff) == 0xf0)
        return;
    int ox = dc->vp_org.x - dc->win_org.x, oy = dc->vp_org.y - dc->win_org.y;
    int x0 = r->left + ox, y0 = r->top + oy, x1 = r->right + ox, y1 = r->bottom + oy;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > b->width) x1 = b->width;
    if (y1 > b->height) y1 = b->height;
    int dest = rop_uses_dest(rop);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint32_t p = use_rgb ? rgb : gdi_brush_pixel(dc, dc->brush, x, y);
            uint32_t d = dest ? gdi_get_pixel(b, x, y) : 0;
            gdi_put_pixel(b, x, y, rop3(rop, p, 0, d));
        }
}

/* ==================================================================== */
/* Blits                                                                 */
/* ==================================================================== */

/* Copies (and scales, nearest neighbour) src rect (sx, sy, sw, sh) to dst
 * rect (dx, dy, dw, dh). Negative sizes mirror. */
static void blit(struct gdi_bitmap *dst, int dx, int dy, int dw, int dh, const struct gdi_bitmap *src, int sx,
                 int sy, int sw, int sh, DWORD rop, struct gdi_dc *pat_dc)
{
    if (!dw || !dh || (src && (!sw || !sh)))
        return;
    int use_src = src && rop_uses_source(rop), use_dst = rop_uses_dest(rop);
    int use_pat = ((rop >> 20) & 0xf) != ((rop >> 16) & 0xf);
    /* Normalise mirrored rectangles. */
    int flipx = (dw < 0) != (sw < 0), flipy = (dh < 0) != (sh < 0);
    if (dw < 0) { dx += dw; dw = -dw; }
    if (dh < 0) { dy += dh; dh = -dh; }
    if (sw < 0) { sx += sw; sw = -sw; }
    if (sh < 0) { sy += sh; sh = -sh; }
    int same = use_src && sw == dw && sh == dh && !flipx && !flipy;

    /* Fast paths: unscaled SRCCOPY between identical formats. */
    if (same && rop == SRCCOPY && src->bpp == dst->bpp && src->bpp >= 8 &&
        !memcmp(src->masks, dst->masks, sizeof src->masks) &&
        (src->bpp != 8 || !memcmp(src->colors, dst->colors, sizeof src->colors))) {
        int x0 = dx < 0 ? -dx : 0, y0 = dy < 0 ? -dy : 0;
        if (sx + x0 < 0) x0 = -sx;
        if (sy + y0 < 0) y0 = -sy;
        int w = dw, h = dh;
        if (dx + w > dst->width) w = dst->width - dx;
        if (dy + h > dst->height) h = dst->height - dy;
        if (sx + w > src->width) w = src->width - sx;
        if (sy + h > src->height) h = src->height - sy;
        int bpp = src->bpp / 8;
        for (int y = y0; y < h; y++)
            if (w > x0)
                memmove(row_ptr(dst, dy + y) + (size_t)(dx + x0) * bpp, row_ptr(src, sy + y) + (size_t)(sx + x0) * bpp,
                        (size_t)(w - x0) * bpp);
        return;
    }
    for (int y = 0; y < dh; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= dst->height)
            continue;
        int ry = flipy ? dh - 1 - y : y;
        int fy = use_src ? sy + (int)((int64_t)ry * sh / dh) : 0;
        if (use_src && (fy < 0 || fy >= src->height))
            continue;
        for (int x = 0; x < dw; x++) {
            int tx = dx + x;
            if (tx < 0 || tx >= dst->width)
                continue;
            int rx = flipx ? dw - 1 - x : x;
            int fx = use_src ? sx + (int)((int64_t)rx * sw / dw) : 0;
            if (use_src && (fx < 0 || fx >= src->width))
                continue;
            uint32_t s = use_src ? gdi_get_pixel(src, fx, fy) : 0;
            if (rop == SRCCOPY) {
                gdi_put_pixel(dst, tx, ty, s);
                continue;
            }
            uint32_t p = use_pat && pat_dc ? gdi_brush_pixel(pat_dc, pat_dc->brush, tx, ty) : 0;
            uint32_t d = use_dst ? gdi_get_pixel(dst, tx, ty) : 0;
            gdi_put_pixel(dst, tx, ty, rop3(rop, p, s, d));
        }
    }
}

/* ---- Presentation ---- */

static uint32_t *stage;
static size_t stage_size;

static uint32_t *stage_buffer(int w, int h)
{
    size_t need = (size_t)w * (size_t)h * 4;
    if (need > stage_size) {
        free(stage);
        stage = malloc(need);
        stage_size = stage ? need : 0;
    }
    return stage;
}

static void present_direct(const struct gdi_bitmap *s, int sx, int sy, int w, int h)
{
    if (is_bgrx(s) || is_565(s)) {
        const uint8_t *first = row_ptr(s, sy) + (size_t)sx * (s->bpp / 8);
        int pitch = s->topdown ? s->stride : -s->stride;
        rl_video_present_frame(first, w, h, pitch, s->bpp);
        return;
    }
    uint32_t *out = stage_buffer(w, h);
    if (!out)
        return;
    struct gdi_bitmap view;
    memset(&view, 0, sizeof view);
    view.width = w;
    view.height = h;
    view.bpp = 32;
    view.stride = w * 4;
    view.topdown = 1;
    view.bits = (uint8_t *)out;
    view.masks[0] = 0xff0000; view.masks[1] = 0xff00; view.masks[2] = 0xff;
    blit(&view, 0, 0, w, h, s, sx, sy, w, h, SRCCOPY, NULL);
    rl_video_present_frame(out, w, h, w * 4, 32);
}

/* A blit whose destination is a window DC. Returns TRUE. */
static BOOL blit_to_window(struct gdi_dc *d, int dx, int dy, int dw, int dh, const struct gdi_bitmap *s, int sx,
                           int sy, int sw, int sh, DWORD rop)
{
    struct win *w = win_get_quiet(d->hwnd);
    if (!w || !s || !win_is_visible(w))
        return TRUE;
    int cx, cy;
    win_client_size(w, &cx, &cy);
    if (cx <= 0 || cy <= 0)
        return TRUE;
    int full = dx <= 0 && dy <= 0 && dx + dw >= cx && dy + dh >= cy;
    if (!win_video_window() && full)
        win_adopt_video(w);
    if (win_video_window() != w)
        return TRUE;
    if (!rl_video_ready() && rl_video_init())
        return TRUE;
    dx += d->vp_org.x - d->win_org.x;
    dy += d->vp_org.y - d->win_org.y;
    if (rop == SRCCOPY && dx == 0 && dy == 0 && dw == cx && dh == cy && sw == dw && sh == dh && sx >= 0 &&
        sy >= 0 && sx + sw <= s->width && sy + sh <= s->height) {
        present_direct(s, sx, sy, dw, dh);
        return TRUE;
    }
    /* Partial or scaled: composite into the window's copy. */
    if (!w->fb || w->fb_w != cx || w->fb_h != cy) {
        free(w->fb);
        w->fb = calloc((size_t)cx * (size_t)cy, 4);
        w->fb_w = cx;
        w->fb_h = cy;
        if (!w->fb)
            return TRUE;
    }
    struct gdi_bitmap view;
    memset(&view, 0, sizeof view);
    view.width = cx;
    view.height = cy;
    view.bpp = 32;
    view.stride = cx * 4;
    view.topdown = 1;
    view.bits = (uint8_t *)w->fb;
    view.masks[0] = 0xff0000; view.masks[1] = 0xff00; view.masks[2] = 0xff;
    blit(&view, dx, dy, dw, dh, s, sx, sy, sw, sh, rop, d);
    rl_video_present_frame(w->fb, cx, cy, cx * 4, 32);
    return TRUE;
}

static BOOL do_blit(HDC hdst, int dx, int dy, int dw, int dh, HDC hsrc, int sx, int sy, int sw, int sh, DWORD rop)
{
    struct gdi_dc *d = gdi_get_dc(hdst);
    if (!d)
        return FALSE;
    struct gdi_dc *s = NULL;
    struct gdi_bitmap *sb = NULL;
    if (rop_uses_source(rop)) {
        s = gdi_get_dc(hsrc);
        if (!s)
            return FALSE;
        sb = gdi_dc_bitmap(s);
        if (!sb)
            return TRUE;   /* reading the screen: nothing to copy */
        sx += s->vp_org.x - s->win_org.x;
        sy += s->vp_org.y - s->win_org.y;
    }
    if (d->kind == DC_WINDOW)
        return blit_to_window(d, dx, dy, dw, dh, sb, sx, sy, sw, sh, rop);
    struct gdi_bitmap *db = gdi_dc_bitmap(d);
    if (!db)
        return TRUE;
    dx += d->vp_org.x - d->win_org.x;
    dy += d->vp_org.y - d->win_org.y;
    blit(db, dx, dy, dw, dh, sb, sx, sy, sw, sh, rop, d);
    return TRUE;
}

static BOOL WINAPI g_BitBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, DWORD rop)
{
    return do_blit(dst, x, y, w, h, src, sx, sy, w, h, rop);
}
RL_EXPORT("gdi32.dll", "BitBlt", g_BitBlt);

static BOOL WINAPI g_StretchBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, int sw, int sh, DWORD rop)
{
    return do_blit(dst, x, y, w, h, src, sx, sy, sw, sh, rop);
}
RL_EXPORT("gdi32.dll", "StretchBlt", g_StretchBlt);

static BOOL WINAPI g_PatBlt(HDC hdc, int x, int y, int w, int h, DWORD rop)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return FALSE;
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    RECT r = { x, y, x + w, y + h };
    gdi_fill(dc, &r, rop, 0, 0);
    return TRUE;
}
RL_EXPORT("gdi32.dll", "PatBlt", g_PatBlt);

/* Source rectangle of a DIB given in DIB coordinates (origin at the
 * bottom-left for bottom-up DIBs) as a top-down row. */
static int dib_top_row(const struct gdi_bitmap *b, int ys, int hs)
{
    return b->topdown ? ys : b->height - ys - hs;
}

static int WINAPI g_StretchDIBits(HDC hdc, int xd, int yd, int wd, int hd, int xs, int ys, int ws, int hs,
                                  const void *bits, const BITMAPINFO *bmi, UINT usage, DWORD rop)
{
    struct gdi_dc *d = gdi_get_dc(hdc);
    if (!d || !bits || !bmi)
        return 0;
    struct gdi_bitmap src;
    if (!gdi_wrap_bits(&src, bmi, bits, usage)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    int top = dib_top_row(&src, ys, hs < 0 ? -hs : hs);
    if (d->kind == DC_WINDOW) {
        blit_to_window(d, xd, yd, wd, hd, &src, xs, top, ws, hs, rop);
    } else {
        struct gdi_bitmap *db = gdi_dc_bitmap(d);
        if (db)
            blit(db, xd + d->vp_org.x - d->win_org.x, yd + d->vp_org.y - d->win_org.y, wd, hd, &src, xs, top, ws,
                 hs, rop, d);
    }
    return hs < 0 ? -hs : hs;
}
RL_EXPORT("gdi32.dll", "StretchDIBits", g_StretchDIBits);

static int WINAPI g_SetDIBitsToDevice(HDC hdc, int xd, int yd, DWORD w, DWORD h, int xs, int ys, UINT start,
                                      UINT lines, const void *bits, const BITMAPINFO *bmi, UINT usage)
{
    struct gdi_dc *d = gdi_get_dc(hdc);
    if (!d || !bits || !bmi)
        return 0;
    struct gdi_bitmap src;
    if (!gdi_wrap_bits(&src, bmi, bits, usage)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    /* bits hold scan lines start .. start+lines-1 (counted from the
     * bottom for bottom-up DIBs). */
    if (start || lines < (UINT)src.height) {
        if (lines > (UINT)src.height)
            lines = (UINT)src.height;
        src.height = (int)lines;
        ys -= (int)start;
    }
    int top = dib_top_row(&src, ys, (int)h);
    if (d->kind == DC_WINDOW) {
        blit_to_window(d, xd, yd, (int)w, (int)h, &src, xs, top, (int)w, (int)h, SRCCOPY);
    } else {
        struct gdi_bitmap *db = gdi_dc_bitmap(d);
        if (db)
            blit(db, xd + d->vp_org.x - d->win_org.x, yd + d->vp_org.y - d->win_org.y, (int)w, (int)h, &src, xs, top,
                 (int)w, (int)h, SRCCOPY, d);
    }
    return (int)lines;
}
RL_EXPORT("gdi32.dll", "SetDIBitsToDevice", g_SetDIBitsToDevice);

/* ==================================================================== */
/* GetDIBits / SetDIBits                                                 */
/* ==================================================================== */

static void fill_info(const struct gdi_bitmap *b, BITMAPINFO *bmi)
{
    BITMAPINFOHEADER *h = &bmi->bmiHeader;
    int bpp = h->biBitCount ? h->biBitCount : b->bpp;
    h->biWidth = b->width;
    if (!h->biBitCount || h->biHeight == 0)
        h->biHeight = b->height;
    else
        h->biHeight = h->biHeight < 0 ? -b->height : b->height;
    h->biPlanes = 1;
    if (!h->biBitCount) {
        h->biBitCount = (WORD)b->bpp;
        h->biCompression = (b->bpp == 16 && is_565(b)) ? BI_BITFIELDS : BI_RGB;
    }
    h->biSizeImage = (DWORD)(((b->width * bpp + 31) / 32) * 4 * b->height);
    h->biXPelsPerMeter = h->biYPelsPerMeter = 0;
    if (bpp <= 8) {
        int n = 1 << bpp;
        if (b->bpp == bpp)
            memcpy(bmi->bmiColors, b->colors, (size_t)n * sizeof(RGBQUAD));
        else
            for (int i = 0; i < n; i++) {
                BYTE v = (BYTE)(bpp == 1 ? (i ? 255 : 0) : i * 255 / (n - 1));
                bmi->bmiColors[i] = (RGBQUAD){ v, v, v, 0 };
            }
        h->biClrUsed = 0;
    } else if (h->biCompression == BI_BITFIELDS) {
        DWORD *m = (DWORD *)bmi->bmiColors;
        if (bpp == 16 && b->bpp == 16)
            memcpy(m, b->masks, 12);
        else if (bpp == 16) {
            m[0] = 0xf800; m[1] = 0x07e0; m[2] = 0x001f;
        } else {
            m[0] = 0xff0000; m[1] = 0xff00; m[2] = 0xff;
        }
    }
}

static int WINAPI g_GetDIBits(HDC hdc, HBITMAP hbm, UINT start, UINT lines, void *bits, BITMAPINFO *bmi, UINT usage)
{
    struct gdi_bitmap *b = gdi_get_bitmap(hbm);
    if (!gdi_get_dc(hdc) || !b || !bmi || bmi->bmiHeader.biSize < sizeof(BITMAPINFOHEADER)) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    BITMAPINFOHEADER *h = &bmi->bmiHeader;
    if (!bits) {
        fill_info(b, bmi);
        return b->height;
    }
    if (!h->biBitCount) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    LONG want = h->biHeight;
    fill_info(b, bmi);
    h->biHeight = want < 0 ? -b->height : b->height;
    struct gdi_bitmap out;
    if (!gdi_wrap_bits(&out, bmi, bits, usage))
        return 0;
    if (start >= (UINT)b->height)
        return 0;
    if (start + lines > (UINT)b->height)
        lines = (UINT)b->height - start;
    /* The buffer holds scan lines start .. start+lines-1; scan line k of a
     * bottom-up DIB is row height-1-k counted from the top. */
    out.height = (int)lines;
    for (UINT k = 0; k < lines; k++) {
        UINT scan = start + k;
        int by = out.topdown ? (int)scan : b->height - 1 - (int)scan;
        int oy = out.topdown ? (int)k : (int)(lines - 1 - k);
        for (int x = 0; x < b->width && x < out.width; x++)
            gdi_put_pixel(&out, x, oy, gdi_get_pixel(b, x, by));
    }
    return (int)lines;
}
RL_EXPORT("gdi32.dll", "GetDIBits", g_GetDIBits);

int gdi_set_dib_bits(struct gdi_bitmap *b, UINT start, UINT lines, const void *bits, const BITMAPINFO *bmi, UINT usage)
{
    struct gdi_bitmap in;
    if (!gdi_wrap_bits(&in, bmi, bits, usage))
        return 0;
    if (start >= (UINT)in.height)
        return 0;
    if (start + lines > (UINT)in.height)
        lines = (UINT)in.height - start;
    int full = in.height;
    in.height = (int)lines;
    for (UINT k = 0; k < lines; k++) {
        UINT scan = start + k;
        int by = in.topdown ? (int)scan : full - 1 - (int)scan;
        int iy = in.topdown ? (int)k : (int)(lines - 1 - k);
        if (by < 0 || by >= b->height)
            continue;
        for (int x = 0; x < b->width && x < in.width; x++)
            gdi_put_pixel(b, x, by, gdi_get_pixel(&in, x, iy));
    }
    return (int)lines;
}

static int WINAPI g_SetDIBits(HDC hdc, HBITMAP hbm, UINT start, UINT lines, const void *bits, const BITMAPINFO *bmi,
                              UINT usage)
{
    struct gdi_bitmap *b = gdi_get_bitmap(hbm);
    if (!b || !bits || !bmi) {
        rl_set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return gdi_set_dib_bits(b, start, lines, bits, bmi, usage);
}
RL_EXPORT("gdi32.dll", "SetDIBits", g_SetDIBits);

static UINT WINAPI g_GetDIBColorTable(HDC hdc, UINT start, UINT n, RGBQUAD *out)
{
    struct gdi_bitmap *b = gdi_dc_bitmap(gdi_get_dc(hdc));
    if (!b || b->bpp > 8 || !out || start >= (UINT)b->ncolors)
        return 0;
    if (start + n > (UINT)b->ncolors)
        n = (UINT)b->ncolors - start;
    memcpy(out, b->colors + start, n * sizeof(RGBQUAD));
    return n;
}
RL_EXPORT("gdi32.dll", "GetDIBColorTable", g_GetDIBColorTable);

static UINT WINAPI g_SetDIBColorTable(HDC hdc, UINT start, UINT n, const RGBQUAD *in)
{
    struct gdi_bitmap *b = gdi_dc_bitmap(gdi_get_dc(hdc));
    if (!b || b->bpp > 8 || !in || start >= (UINT)b->ncolors)
        return 0;
    if (start + n > (UINT)b->ncolors)
        n = (UINT)b->ncolors - start;
    memcpy(b->colors + start, in, n * sizeof(RGBQUAD));
    return n;
}
RL_EXPORT("gdi32.dll", "SetDIBColorTable", g_SetDIBColorTable);

/* ==================================================================== */
/* Pixels                                                                */
/* ==================================================================== */

static COLORREF WINAPI g_GetPixel(HDC hdc, int x, int y)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    struct gdi_bitmap *b = gdi_dc_bitmap(dc);
    if (!b)
        return CLR_INVALID;
    x += dc->vp_org.x - dc->win_org.x;
    y += dc->vp_org.y - dc->win_org.y;
    if (x < 0 || y < 0 || x >= b->width || y >= b->height)
        return CLR_INVALID;
    return gdi_rgb_colorref(gdi_get_pixel(b, x, y));
}
RL_EXPORT("gdi32.dll", "GetPixel", g_GetPixel);

static COLORREF WINAPI g_SetPixel(HDC hdc, int x, int y, COLORREF c)
{
    struct gdi_dc *dc = gdi_get_dc(hdc);
    if (!dc)
        return CLR_INVALID;
    struct gdi_bitmap *b = gdi_dc_bitmap(dc);
    if (!b)
        return c & 0xffffff;
    x += dc->vp_org.x - dc->win_org.x;
    y += dc->vp_org.y - dc->win_org.y;
    if (x < 0 || y < 0 || x >= b->width || y >= b->height)
        return CLR_INVALID;
    gdi_put_pixel(b, x, y, gdi_colorref_rgb(c));
    return gdi_rgb_colorref(gdi_get_pixel(b, x, y));
}
RL_EXPORT("gdi32.dll", "SetPixel", g_SetPixel);

static BOOL WINAPI g_SetPixelV(HDC hdc, int x, int y, COLORREF c) { return g_SetPixel(hdc, x, y, c) != CLR_INVALID; }
RL_EXPORT("gdi32.dll", "SetPixelV", g_SetPixelV);

/* ==================================================================== */
/* Packed DIBs (resource bitmaps)                                        */
/* ==================================================================== */

HBITMAP gdi_create_dib_from_packed(const BITMAPINFO *bmi, DWORD size)
{
    if (!bmi || size < sizeof(BITMAPINFOHEADER) || bmi->bmiHeader.biSize < sizeof(BITMAPINFOHEADER))
        return NULL;
    const BITMAPINFOHEADER *h = &bmi->bmiHeader;
    DWORD colors = 0;
    if (h->biBitCount <= 8)
        colors = h->biClrUsed ? h->biClrUsed : 1u << h->biBitCount;
    DWORD off = h->biSize + colors * 4 + (h->biCompression == BI_BITFIELDS && h->biSize == 40 ? 12 : 0);
    if (off >= size)
        return NULL;
    struct gdi_bitmap src;
    if (!gdi_wrap_bits(&src, bmi, (const uint8_t *)bmi + off, DIB_RGB_COLORS))
        return NULL;
    if ((size_t)src.stride * (size_t)src.height > size - off)
        return NULL;
    BITMAPINFO out;
    memset(&out, 0, sizeof out);
    out.bmiHeader = (BITMAPINFOHEADER){ sizeof(BITMAPINFOHEADER), src.width, src.height, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    typedef HBITMAP (WINAPI *cds_t)(HDC, const BITMAPINFO *, UINT, void **, HANDLE, DWORD);
    const struct rl_export *e = rl_builtin_lookup("gdi32.dll", "CreateDIBSection", 0);
    void *bits;
    HBITMAP hbm = e ? ((cds_t)e->addr)(NULL, &out, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    struct gdi_bitmap *b = gdi_get_bitmap(hbm);
    if (b)
        blit(b, 0, 0, b->width, b->height, &src, 0, 0, src.width, src.height, SRCCOPY, NULL);
    return hbm;
}
