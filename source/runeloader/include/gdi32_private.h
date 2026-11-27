/* gdi32 internals shared by src/gdi32.c (objects, DCs, text) and
 * src/gdi32_blit.c (pixel formats, blits, DIB functions, presentation). */
#pragma once

#include "user32_private.h"

/* Every GDI object starts with this header. */
struct gdi_hdr {
    int type;           /* WH_* */
    int stock;          /* never freed */
    int selected;       /* DCs it is selected into */
    int deleted;        /* DeleteObject while selected: free when deselected */
};

struct gdi_bitmap {
    struct gdi_hdr h;
    int width, height;  /* height > 0 */
    int bpp;
    int stride;         /* bytes per row */
    int topdown;        /* row 0 of the image is first in memory */
    uint8_t *bits;
    int own_bits;
    int dib;            /* DIB section (CreateDIBSection) */
    BITMAPINFOHEADER bih;
    DWORD masks[3];     /* r, g, b for 16 and 32 bpp */
    RGBQUAD colors[256];
    int ncolors;
    HANDLE section;
    DWORD offset;
};

struct gdi_brush {
    struct gdi_hdr h;
    LOGBRUSH lb;
    struct gdi_bitmap *pattern;   /* private copy for pattern brushes */
};

struct gdi_pen { struct gdi_hdr h; LOGPEN lp; };
struct gdi_font { struct gdi_hdr h; LOGFONTW lf; };
struct gdi_rgn { struct gdi_hdr h; RECT r; };
struct gdi_palette { struct gdi_hdr h; int count; BYTE entries[256][4]; };

struct gdi_dc {
    struct gdi_hdr h;
    int kind;           /* DC_MEMORY, DC_WINDOW, DC_SCREEN */
    HWND hwnd;
    HBITMAP bitmap;     /* memory DCs */
    HBRUSH brush;
    HPEN pen;
    HFONT font;
    HPALETTE palette;
    int has_clip;
    RECT clip;
    COLORREF text_color, bk_color, dc_brush_color, dc_pen_color;
    int bk_mode, stretch_mode, map_mode, rop2, text_align, poly_fill, gm, layout, rel_abs;
    POINT pos, vp_org, win_org, brush_org;
    SIZE vp_ext, win_ext;
    struct gdi_dc *saved;
    int save_level;
};

/* Stock object indices */
#define WHITE_BRUSH         0
#define LTGRAY_BRUSH        1
#define GRAY_BRUSH          2
#define DKGRAY_BRUSH        3
#define BLACK_BRUSH         4
#define NULL_BRUSH          5
#define WHITE_PEN           6
#define BLACK_PEN           7
#define NULL_PEN            8
#define OEM_FIXED_FONT      10
#define ANSI_FIXED_FONT     11
#define ANSI_VAR_FONT       12
#define SYSTEM_FONT         13
#define DEVICE_DEFAULT_FONT 14
#define DEFAULT_PALETTE     15
#define SYSTEM_FIXED_FONT   16
#define DEFAULT_GUI_FONT    17
#define DC_BRUSH            18
#define DC_PEN              19
#define STOCK_LAST          19

#define BS_SOLID    0
#define BS_NULL     1
#define BS_HATCHED  2
#define BS_PATTERN  3
#define BS_DIBPATTERN 5
#define PS_NULL     5
#define CLR_INVALID 0xFFFFFFFFu
#define TRANSPARENT 1
#define OPAQUE      2

#define SRCCOPY     0x00CC0020u
#define BLACKNESS   0x00000042u
#define WHITENESS   0x00FF0062u
#define PATCOPY     0x00F00021u

struct gdi_dc *gdi_get_dc(HDC hdc);
struct gdi_bitmap *gdi_get_bitmap(HBITMAP h);
/* The bitmap a DC draws into (memory DCs), or NULL. */
struct gdi_bitmap *gdi_dc_bitmap(struct gdi_dc *dc);
HBITMAP gdi_default_bitmap(void);

/* Pixels are 0x00RRGGBB. */
uint32_t gdi_colorref_rgb(COLORREF c);
COLORREF gdi_rgb_colorref(uint32_t rgb);
uint32_t gdi_get_pixel(const struct gdi_bitmap *b, int x, int y);
void gdi_put_pixel(struct gdi_bitmap *b, int x, int y, uint32_t rgb);
/* Fills a rectangle of a memory DC's bitmap with the DC's brush (or rgb if
 * use_rgb), applying a raster operation that does not use a source. */
void gdi_fill(struct gdi_dc *dc, const RECT *r, DWORD rop, int use_rgb, uint32_t rgb);
/* Brush colour at a pixel (solid colour or pattern). */
uint32_t gdi_brush_pixel(struct gdi_dc *dc, HBRUSH brush, int x, int y);

/* Allocates a bitmap object (not yet in the handle table). */
struct gdi_bitmap *gdi_bitmap_new(int width, int height, int bpp, int topdown, int dib);
/* Fills format fields (masks, palette) from a BITMAPINFO. 0 if unsupported. */
int gdi_bitmap_format(struct gdi_bitmap *b, const BITMAPINFO *bmi, UINT usage);
/* A bitmap view of caller memory described by a BITMAPINFO (no copy). */
int gdi_wrap_bits(struct gdi_bitmap *b, const BITMAPINFO *bmi, const void *bits, UINT usage);
void gdi_bitmap_free(struct gdi_bitmap *b);
