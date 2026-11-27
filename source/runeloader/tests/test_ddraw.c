/* Unit tests for the ddraw package (DirectDraw 7 / Direct3D 7 on GLES2).
 *
 * The main test replays UD3DRenderDevice::SetRes from Rune's D3DDrv.dll
 * with the same calls, flags and structures (see the spec in src/ddraw.c),
 * then renders with the game's vertex formats and states and checks the
 * pixels numerically, through back-buffer and primary locks (glReadPixels)
 * and through the presented frames (RL_FRAMEDUMP). Run with
 * SDL_VIDEODRIVER=offscreen (tests/run_ddraw.sh). */
#include "ddraw_private.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

static void check(int ok, const char *fmt, ...)
{
    checks++;
    if (ok)
        return;
    failures++;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "FAIL: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

#define CHECK_HR(expr, what)                                                \
    do {                                                                    \
        HRESULT hr_ = (expr);                                               \
        check(hr_ == DD_OK, "%s: hr 0x%08x", what, (unsigned)hr_);          \
    } while (0)

static DWORD f2dw(float f)
{
    DWORD d;
    memcpy(&d, &f, 4);
    return d;
}

/* ---- exports ---- */
typedef HRESULT (WINAPI *PFN_CreateEx)(GUID *, void **, REFIID, IUnknown *);
typedef HRESULT (WINAPI *PFN_Create)(GUID *, IDirectDraw **, IUnknown *);
typedef HRESULT (WINAPI *PFN_EnumEx)(LPDDENUMCALLBACKEXA, void *, DWORD);
typedef HRESULT (WINAPI *PFN_EnumA)(LPDDENUMCALLBACKA, void *);

static void *export(const char *name)
{
    const struct rl_export *e = rl_builtin_lookup("ddraw.dll", name, 0);
    if (!e) {
        fprintf(stderr, "FAIL: ddraw.dll!%s not exported\n", name);
        exit(1);
    }
    return e->addr;
}

/* ---- the objects SetRes keeps ---- */
static IDirectDraw7 *dd;
static IDirect3D7 *d3d;
static IDirect3DDevice7 *dev;
static IDirectDrawSurface7 *prim, *back, *zs;
static IDirect3DVertexBuffer7 *vb1, *vb2;   /* FVF 0x1c4 x 1128, 0x244 x 1536 */
static IDirectDrawGammaControl *gamma_ctl;
static IDirectDrawClipper *clipper;
static int W = 640, H = 480;
static unsigned presented;   /* frames presented so far (frame dump numbers) */

struct v1c4 { float x, y, z, rhw; DWORD diffuse, specular; float u, v; };
struct v244 { float x, y, z, rhw; DWORD diffuse; float u0, v0, u1, v1; };
_Static_assert(sizeof(struct v1c4) == 32, "FVF 0x1c4 vertex");
_Static_assert(sizeof(struct v244) == 36, "FVF 0x244 vertex");

static void rs(DWORD state, DWORD value)
{
    HRESULT hr = dev->lpVtbl->SetRenderState(dev, state, value);
    check(hr == D3D_OK, "SetRenderState(%u, 0x%x): 0x%x", (unsigned)state, (unsigned)value, (unsigned)hr);
}

static void tss(DWORD stage, DWORD state, DWORD value)
{
    HRESULT hr = dev->lpVtbl->SetTextureStageState(dev, stage, state, value);
    check(hr == D3D_OK, "SetTextureStageState(%u, %u, 0x%x): 0x%x", (unsigned)stage, (unsigned)state,
          (unsigned)value, (unsigned)hr);
}

/* ---- pixel access through Lock ---- */
static DDSURFACEDESC2 lk;
static IDirectDrawSurface7 *lk_surf;

static void lock_read(IDirectDrawSurface7 *s)
{
    memset(&lk, 0, sizeof lk);
    lk.dwSize = sizeof lk;
    HRESULT hr = s->lpVtbl->Lock(s, NULL, &lk, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
    CHECK_HR(hr, "Lock (read)");
    lk_surf = s;
}

static void unlock(void)
{
    HRESULT hr = lk_surf->lpVtbl->Unlock(lk_surf, NULL);
    CHECK_HR(hr, "Unlock");
}

/* 0xRRGGBB of the locked surface at (x, y). */
static unsigned px(int x, int y)
{
    const uint8_t *p = (const uint8_t *)lk.lpSurface + (size_t)y * lk.lPitch;
    if (lk.ddpfPixelFormat.dwRGBBitCount == 16) {
        unsigned v = ((const uint16_t *)p)[x];
        unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
        return ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
    }
    return ((const uint32_t *)p)[x] & 0xffffff;
}

static int near(unsigned a, unsigned b, int tol)
{
    for (int sh = 0; sh < 24; sh += 8) {
        int d = (int)((a >> sh) & 255) - (int)((b >> sh) & 255);
        if (d < -tol || d > tol)
            return 0;
    }
    return 1;
}

#define CHECK_PX(x, y, want, tol, what)                                                                    \
    do {                                                                                                   \
        unsigned got_ = px(x, y);                                                                          \
        check(near(got_, want, tol), "%s: pixel (%d,%d) = %06x, want %06x", what, x, y, got_, (unsigned)(want)); \
    } while (0)

/* ---- frame dumps (RL_FRAMEDUMP, every frame) ---- */
static unsigned dump_px(unsigned frame, int x, int y)
{
    const char *dir = getenv("RL_FRAMEDUMP");
    char path[512];
    snprintf(path, sizeof path, "%s/frame_%05u.ppm", dir ? dir : ".", frame);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0xdead;
    int w, h, max;
    unsigned result = 0xdead;
    if (fscanf(f, "P6 %d %d %d", &w, &h, &max) == 3 && fgetc(f) != EOF && x < w && y < h) {
        fseek(f, (long)((size_t)y * w + x) * 3, SEEK_CUR);
        int r = fgetc(f), g = fgetc(f), b = fgetc(f);
        result = ((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)b;
    }
    fclose(f);
    return result;
}

/* ---- vertex buffer drawing, as D3DDrv's FVertexBufferWindow ---- */
static DWORD vb1_pos, vb2_pos;

static void draw_1c4(DWORD type, const struct v1c4 *v, int n)
{
    void *p;
    DWORD flags = DDLOCK_WRITEONLY | DDLOCK_NOSYSLOCK | DDLOCK_NOOVERWRITE;
    if (vb1_pos + n > 1128) {
        vb1_pos = 0;
        flags = DDLOCK_WRITEONLY | DDLOCK_NOSYSLOCK | DDLOCK_DISCARDCONTENTS;
    }
    HRESULT hr = vb1->lpVtbl->Lock(vb1, flags, &p, NULL);
    CHECK_HR(hr, "VB Lock");
    memcpy((uint8_t *)p + vb1_pos * 32, v, (size_t)n * 32);
    vb1->lpVtbl->Unlock(vb1);
    hr = dev->lpVtbl->DrawPrimitiveVB(dev, type, vb1, vb1_pos, (DWORD)n, 0);
    CHECK_HR(hr, "DrawPrimitiveVB 0x1c4");
    vb1_pos += n;
}

static void draw_244(DWORD type, const struct v244 *v, int n)
{
    void *p;
    DWORD flags = DDLOCK_WRITEONLY | DDLOCK_NOSYSLOCK | DDLOCK_NOOVERWRITE;
    if (vb2_pos + n > 1536) {
        vb2_pos = 0;
        flags = DDLOCK_WRITEONLY | DDLOCK_NOSYSLOCK | DDLOCK_DISCARDCONTENTS;
    }
    HRESULT hr = vb2->lpVtbl->Lock(vb2, flags, &p, NULL);
    CHECK_HR(hr, "VB Lock");
    memcpy((uint8_t *)p + vb2_pos * 36, v, (size_t)n * 36);
    vb2->lpVtbl->Unlock(vb2);
    hr = dev->lpVtbl->DrawPrimitiveVB(dev, type, vb2, vb2_pos, (DWORD)n, 0);
    CHECK_HR(hr, "DrawPrimitiveVB 0x244");
    vb2_pos += n;
}

/* A screen-aligned quad covering pixels [x0,x1) x [y0,y1), with D3DDrv's
 * -0.5 pixel-centre adjustment, as a fan; uv 0..1 over the quad. */
static void quad_1c4(float x0, float y0, float x1, float y1, float z, float rhw, DWORD diffuse, DWORD specular)
{
    struct v1c4 v[4] = {
        { x0 - 0.5f, y0 - 0.5f, z, rhw, diffuse, specular, 0, 0 },
        { x1 - 0.5f, y0 - 0.5f, z, rhw, diffuse, specular, 1, 0 },
        { x1 - 0.5f, y1 - 0.5f, z, rhw, diffuse, specular, 1, 1 },
        { x0 - 0.5f, y1 - 0.5f, z, rhw, diffuse, specular, 0, 1 },
    };
    draw_1c4(D3DPT_TRIANGLEFAN, v, 4);
}

static void quad_244(float x0, float y0, float x1, float y1, DWORD diffuse)
{
    struct v244 v[4] = {
        { x0 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, diffuse, 0, 0, 0, 0 },
        { x1 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, diffuse, 1, 0, 1, 0 },
        { x1 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, diffuse, 1, 1, 1, 1 },
        { x0 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, diffuse, 0, 1, 0, 1 },
    };
    draw_244(D3DPT_TRIANGLEFAN, v, 4);
}

/* ---- textures, as D3DDrv's pools ---- */
static DDPIXELFORMAT fmt8888, fmt1555;
static int have8888, have1555;

static HRESULT WINAPI texfmt_cb(DDPIXELFORMAT *pf, void *ctx)
{
    int *n = ctx;
    (*n)++;
    if ((pf->dwFlags & DDPF_RGB) && (pf->dwFlags & DDPF_ALPHAPIXELS) && pf->dwRGBBitCount == 32 &&
        pf->dwRGBAlphaBitMask == 0xff000000 && pf->dwRBitMask == 0xff0000 && pf->dwGBitMask == 0xff00 &&
        pf->dwBBitMask == 0xff) {
        fmt8888 = *pf;
        have8888 = 1;
    }
    if ((pf->dwFlags & DDPF_RGB) && (pf->dwFlags & DDPF_ALPHAPIXELS) && pf->dwRGBBitCount == 16 &&
        pf->dwRGBAlphaBitMask == 0x8000 && pf->dwRBitMask == 0x7c00 && pf->dwGBitMask == 0x3e0 &&
        pf->dwBBitMask == 0x1f) {
        fmt1555 = *pf;
        have1555 = 1;
    }
    return D3DENUMRET_OK;
}

static int ceil_log2(unsigned v)
{
    int n = 0;
    while ((1u << n) < v)
        n++;
    return n;
}

/* A mip chain: CreateSurface + GetAttachedSurface(TEXTURE|MIPMAP) until it
 * fails. Returns the number of levels. */
static int make_chain(int w, int h, DWORD caps, DWORD caps2, const DDPIXELFORMAT *pf, IDirectDrawSurface7 **levels,
                      HRESULT *hr_out)
{
    DDSURFACEDESC2 d;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT;  /* 0x21007 */
    d.ddsCaps.dwCaps = caps;
    d.ddsCaps.dwCaps2 = caps2;
    d.ddpfPixelFormat = *pf;
    d.dwWidth = (DWORD)w;
    d.dwHeight = (DWORD)h;
    int a = ceil_log2((unsigned)h), b = ceil_log2((unsigned)w);
    d.dwMipMapCount = (DWORD)(a < b ? a : b);
    IDirectDrawSurface7 *s = NULL;
    HRESULT hr = dd->lpVtbl->CreateSurface(dd, &d, &s, NULL);
    if (hr_out)
        *hr_out = hr;
    if (hr != DD_OK)
        return 0;
    int n = 0;
    DDSCAPS2 mipcaps = { DDSCAPS_TEXTURE | DDSCAPS_MIPMAP, 0, 0, 0 };
    while (s && n < 16) {
        levels[n++] = s;
        IDirectDrawSurface7 *next = NULL;
        if (s->lpVtbl->GetAttachedSurface(s, &mipcaps, &next) != DD_OK)
            break;
        s = next;
    }
    return n;
}

static void release_chain(IDirectDrawSurface7 **levels, int n)
{
    for (int j = n - 1; j >= 0; j--)
        levels[j]->lpVtbl->Release(levels[j]);
}

/* Fills a level with fn(x, y) through Lock(WAIT|WRITEONLY|NOSYSLOCK). */
static void fill_level(IDirectDrawSurface7 *s, DWORD (*fn)(int x, int y, int w, int h, void *), void *ctx)
{
    DDSURFACEDESC2 d;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    HRESULT hr = s->lpVtbl->Lock(s, NULL, &d, DDLOCK_WAIT | DDLOCK_WRITEONLY | DDLOCK_NOSYSLOCK, NULL);
    CHECK_HR(hr, "texture Lock 0x821");
    if (hr != DD_OK)
        return;
    for (int y = 0; y < (int)d.dwHeight; y++)
        for (int x = 0; x < (int)d.dwWidth; x++) {
            DWORD v = fn(x, y, (int)d.dwWidth, (int)d.dwHeight, ctx);
            uint8_t *p = (uint8_t *)d.lpSurface + (size_t)y * d.lPitch;
            if (d.ddpfPixelFormat.dwRGBBitCount == 16)
                ((uint16_t *)p)[x] = (uint16_t)v;
            else
                ((uint32_t *)p)[x] = v;
        }
    s->lpVtbl->Unlock(s, NULL);
}

static int tex16;   /* textures are ARGB1555 (16-bit mode) */

static DWORD fill_solid(int x, int y, int w, int h, void *ctx) { return *(DWORD *)ctx; }

static DWORD fill_quadrants(int x, int y, int w, int h, void *ctx)
{
    static const DWORD c[4] = { 0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff };
    static const DWORD c16[4] = { 0xfc00, 0x83e0, 0x801f, 0xffff };
    int q = (y >= h / 2) * 2 + (x >= w / 2);
    return tex16 ? c16[q] : c[q];
}

static DWORD fill_blue_red(int x, int y, int w, int h, void *ctx)
{
    if (tex16)
        return x < w / 2 ? 0x801f : 0xfc00;
    return x < w / 2 ? 0xff0000ff : 0xffff0000;
}

static DWORD fill_alpha_halves(int x, int y, int w, int h, void *ctx)
{
    if (tex16)
        return x < w / 2 ? 0x7fff : 0xffff;
    return x < w / 2 ? 0x00ffffff : 0xffffffff;
}

struct vtex { IDirectDrawSurface7 *lv[16]; int n; };

/* Creates a video texture of size w x h filled by Load from a system chain
 * (D3DDrv's mipmapped path) or Blt (its single-mip path). */
static struct vtex make_texture(int w, int h, const DDPIXELFORMAT *pf, DWORD (**fns)(int, int, int, int, void *),
                                void **ctxs, int use_blt)
{
    struct vtex t;
    memset(&t, 0, sizeof t);
    IDirectDrawSurface7 *sys[16];
    int ns = make_chain(w, h, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP, 0, pf, sys, NULL);
    t.n = make_chain(w, h, DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP | DDSCAPS_LOCALVIDMEM,
                     DDSCAPS2_HINTDYNAMIC, pf, t.lv, NULL);
    check(ns == t.n && ns > 0, "texture chains %dx%d: %d system levels, %d video levels", w, h, ns, t.n);
    for (int i = 0; i < ns; i++)
        fill_level(sys[i], fns[i], ctxs[i]);
    if (use_blt) {
        HRESULT hr = t.lv[0]->lpVtbl->Blt(t.lv[0], NULL, sys[0], NULL, DDBLT_ASYNC, NULL);
        CHECK_HR(hr, "texture Blt");
    } else {
        HRESULT hr = dev->lpVtbl->Load(dev, t.lv[0], NULL, sys[0], NULL, 0);
        CHECK_HR(hr, "device Load");
    }
    release_chain(sys, ns);
    return t;
}

/* ---- the device states D3DDrv sets ---- */
static void init_render_state(void)
{
    rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
    rs(D3DRENDERSTATE_TEXTUREPERSPECTIVE, 1);
    rs(D3DRENDERSTATE_SPECULARENABLE, 0);
    rs(D3DRENDERSTATE_DITHERENABLE, 1);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    rs(D3DRENDERSTATE_ALPHAREF, 0x7f);
    rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
    rs(D3DRENDERSTATE_ZBIAS, 0);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    rs(D3DRENDERSTATE_FOGCOLOR, 0);
    rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
    rs(D3DRENDERSTATE_FOGSTART, f2dw(0.0f));
    rs(D3DRENDERSTATE_FOGEND, f2dw(65535.0f));
    rs(D3DRENDERSTATE_CLIPPING, 0);
    rs(D3DRENDERSTATE_LIGHTING, 0);
    rs(D3DRENDERSTATE_EXTENTS, 0);
}

static void init_texture_stage_state(void)
{
    /* InitTextureStageState, non-Voodoo3 path, UseMipmapping, !UseTrilinear */
    tss(0, D3DTSS_MIPMAPLODBIAS, f2dw(-0.5f));
    tss(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
    tss(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    tss(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    tss(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    tss(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    tss(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    tss(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    tss(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    tss(0, D3DTSS_MIPFILTER, D3DTFP_POINT);
    tss(0, D3DTSS_TEXCOORDINDEX, 0);
    tss(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    tss(1, D3DTSS_MIPMAPLODBIAS, f2dw(-0.5f));
    tss(1, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
    tss(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    tss(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
    tss(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    tss(1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    tss(1, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
    tss(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    tss(1, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    tss(1, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    tss(1, D3DTSS_MIPFILTER, D3DTFP_POINT);
    tss(1, D3DTSS_TEXCOORDINDEX, 1);
}

/* ---- enumeration callbacks ---- */
static int ndrivers;
static char driver_desc[128];

static BOOL WINAPI enum_dd_cb(GUID *guid, LPSTR desc, LPSTR name, void *ctx, HMONITOR mon)
{
    ndrivers++;
    check(guid == NULL, "driver GUID is NULL");
    snprintf(driver_desc, sizeof driver_desc, "%s", desc);
    check(ctx == (void *)0x1234, "enum context");
    return TRUE;
}

static BOOL WINAPI enum_dd_cb_a(GUID *guid, LPSTR desc, LPSTR name, void *ctx)
{
    (*(int *)ctx)++;
    return TRUE;
}

#define MAX_MODES 32
static DDSURFACEDESC2 modes[MAX_MODES];
static int nmodes;

static HRESULT WINAPI enum_modes_cb(DDSURFACEDESC2 *d, void *ctx)
{
    if (nmodes < MAX_MODES)
        modes[nmodes++] = *d;
    return DDENUMRET_OK;
}

static DDPIXELFORMAT zfmts[8];
static int nz;

static HRESULT WINAPI enum_z_cb(DDPIXELFORMAT *pf, void *ctx)
{
    if (pf->dwFlags & DDPF_ZBUFFER && nz < 8)
        zfmts[nz++] = *pf;
    return D3DENUMRET_OK;
}

/* ==================================================================== */
/* SetRes                                                                */
/* ==================================================================== */

static void set_res(int fullscreen, int bpp)
{
    PFN_EnumEx enum_ex = (PFN_EnumEx)export("DirectDrawEnumerateExA");
    PFN_CreateEx create_ex = (PFN_CreateEx)export("DirectDrawCreateEx");
    ndrivers = 0;
    HRESULT hr = enum_ex(enum_dd_cb, (void *)0x1234, 0);
    CHECK_HR(hr, "DirectDrawEnumerateExA");
    check(ndrivers == 1 && strstr(driver_desc, "Primary"), "one driver, \"Primary\" in its description (%d, %s)",
          ndrivers, driver_desc);
    GUID zero;
    memset(&zero, 0, sizeof zero);
    hr = create_ex(&zero, (void **)&dd, &IID_IDirectDraw7, NULL);
    CHECK_HR(hr, "DirectDrawCreateEx");
    if (hr != DD_OK)
        exit(1);

    DDCAPS hal, hel;
    memset(&hal, 0, sizeof hal);
    memset(&hel, 0, sizeof hel);
    hal.dwSize = hel.dwSize = 0x17c;
    hr = dd->lpVtbl->GetCaps(dd, &hal, &hel);
    CHECK_HR(hr, "GetCaps");
    check(hal.dwCaps2 & DDCAPS2_CANRENDERWINDOWED, "DDCAPS2_CANRENDERWINDOWED");
    check(hal.dwCaps2 & DDCAPS2_PRIMARYGAMMA, "DDCAPS2_PRIMARYGAMMA");
    check(hal.dwVidMemTotal >= (8u << 20) && hal.dwVidMemFree <= hal.dwVidMemTotal, "video memory %u/%u",
          (unsigned)hal.dwVidMemFree, (unsigned)hal.dwVidMemTotal);

    DDDEVICEIDENTIFIER2 id;
    uint8_t guard[sizeof id + 8];
    memset(guard, 0xcc, sizeof guard);
    hr = dd->lpVtbl->GetDeviceIdentifier(dd, (DDDEVICEIDENTIFIER2 *)guard, 0);
    CHECK_HR(hr, "GetDeviceIdentifier");
    memcpy(&id, guard, sizeof id);
    check(id.dwVendorId == 0 && id.szDriver[0], "generic vendor id");
    check(guard[0x42c] == 0xcc && guard[0x42f] == 0xcc, "GetDeviceIdentifier writes only 0x42c bytes");

    DDSURFACEDESC2 filter;
    memset(&filter, 0, sizeof filter);
    filter.dwSize = 0x7c;
    filter.dwFlags = DDSD_CAPS;
    filter.ddsCaps.dwCaps = DDSCAPS_3DDEVICE;
    nmodes = 0;
    hr = dd->lpVtbl->EnumDisplayModes(dd, 0, &filter, NULL, enum_modes_cb);
    CHECK_HR(hr, "EnumDisplayModes");
    int found = 0;
    for (int i = 0; i < nmodes; i++)
        if ((int)modes[i].dwWidth == W && (int)modes[i].dwHeight == H &&
            (int)modes[i].ddpfPixelFormat.dwRGBBitCount == bpp && (modes[i].ddpfPixelFormat.dwFlags & DDPF_RGB))
            found = 1;
    check(found && nmodes >= 6, "%dx%dx%d among %d display modes", W, H, bpp, nmodes);

    hr = dd->lpVtbl->QueryInterface(dd, &IID_IDirect3D7, (void **)&d3d);
    CHECK_HR(hr, "QueryInterface(IID_IDirect3D7)");

    HWND hwnd = (HWND)0x10010;
    if (fullscreen) {
        hr = dd->lpVtbl->SetCooperativeLevel(dd, hwnd, DDSCL_FULLSCREEN | DDSCL_ALLOWREBOOT | DDSCL_EXCLUSIVE | DDSCL_FPUSETUP);
        CHECK_HR(hr, "SetCooperativeLevel(fullscreen)");
        hr = dd->lpVtbl->SetDisplayMode(dd, (DWORD)W, (DWORD)H, (DWORD)bpp, 0, 0);
        CHECK_HR(hr, "SetDisplayMode");
    } else {
        hr = dd->lpVtbl->SetCooperativeLevel(dd, NULL, DDSCL_NORMAL | DDSCL_FPUSETUP);
        CHECK_HR(hr, "SetCooperativeLevel(windowed)");
    }

    DDSURFACEDESC2 d;
    memset(&d, 0, sizeof d);
    d.dwSize = 0x7c;
    d.dwFlags = DDSD_CAPS | (fullscreen ? DDSD_BACKBUFFERCOUNT : 0);
    d.dwBackBufferCount = fullscreen ? 1 : 0;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_3DDEVICE | (fullscreen ? DDSCAPS_FLIP | DDSCAPS_COMPLEX : 0);
    hr = dd->lpVtbl->CreateSurface(dd, &d, &prim, NULL);
    CHECK_HR(hr, "CreateSurface(primary)");
    if (fullscreen) {
        DDSCAPS2 bc = { DDSCAPS_BACKBUFFER, 0, 0, 0 };
        hr = prim->lpVtbl->GetAttachedSurface(prim, &bc, &back);
        CHECK_HR(hr, "GetAttachedSurface(back)");
    } else {
        memset(&d, 0, sizeof d);
        d.dwSize = 0x7c;
        d.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
        d.ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_OFFSCREENPLAIN;
        d.dwWidth = (DWORD)W;
        d.dwHeight = (DWORD)H;
        hr = dd->lpVtbl->CreateSurface(dd, &d, &back, NULL);
        CHECK_HR(hr, "CreateSurface(back)");
        hr = dd->lpVtbl->CreateClipper(dd, 0, &clipper, NULL);
        CHECK_HR(hr, "CreateClipper");
        clipper->lpVtbl->SetHWnd(clipper, 0, hwnd);
        prim->lpVtbl->SetClipper(prim, clipper);
        /* D3DDrv releases it here and keeps the pointer (see unset_res) */
        clipper->lpVtbl->Release(clipper);
    }

    nz = 0;
    GUID hal_iid = IID_IDirect3DHALDevice;
    hr = d3d->lpVtbl->EnumZBufferFormats(d3d, &hal_iid, enum_z_cb, NULL);
    CHECK_HR(hr, "EnumZBufferFormats");
    check(nz >= 1 && zfmts[0].dwZBufferBitDepth == 16, "16-bit z-buffer format first (%d formats)", nz);
    DDPIXELFORMAT zpf = zfmts[0];
    for (int i = 0; i < nz; i++)
        if (zfmts[i].dwZBufferBitDepth == 24 && bpp > 16)
            zpf = zfmts[i];
    memset(&d, 0, sizeof d);
    d.dwSize = 0x7c;
    d.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    d.dwWidth = (DWORD)W;
    d.dwHeight = (DWORD)H;
    d.ddpfPixelFormat = zpf;
    hr = dd->lpVtbl->CreateSurface(dd, &d, &zs, NULL);
    CHECK_HR(hr, "CreateSurface(z)");
    hr = back->lpVtbl->AddAttachedSurface(back, zs);
    CHECK_HR(hr, "AddAttachedSurface(z)");

    hr = d3d->lpVtbl->CreateDevice(d3d, &hal_iid, back, &dev);
    CHECK_HR(hr, "CreateDevice");
    if (hr != DD_OK)
        exit(1);
    D3DVIEWPORT7 vp = { 0, 0, (DWORD)W, (DWORD)H, 0.0f, 1.0f };
    hr = dev->lpVtbl->SetViewport(dev, &vp);
    CHECK_HR(hr, "SetViewport");
    D3DDEVICEDESC7 caps;
    hr = dev->lpVtbl->GetCaps(dev, &caps);
    CHECK_HR(hr, "device GetCaps");
    check(caps.wMaxTextureBlendStages >= 2 && caps.wMaxSimultaneousTextures >= 2, "two texture stages");
    check((caps.dpcTriCaps.dwTextureFilterCaps & 0x3c) && (caps.dpcTriCaps.dwShadeCaps & 0x200) &&
              (caps.dwTextureOpCaps & 0x800) && !(caps.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_SQUAREONLY) &&
              !(caps.dpcTriCaps.dwRasterCaps & D3DPRASTERCAPS_WBUFFER),
          "caps D3DDrv needs for its full path");
    memset(&hal, 0, sizeof hal);
    memset(&hel, 0, sizeof hel);
    hal.dwSize = hel.dwSize = 0x17c;
    CHECK_HR(dd->lpVtbl->GetCaps(dd, &hal, &hel), "GetCaps again");

    /* FVertexBufferWindow::Init */
    D3DVERTEXBUFFERDESC vbd = { 0x10, D3DVBCAPS_WRITEONLY | D3DVBCAPS_SYSTEMMEMORY | D3DVBCAPS_DONOTCLIP, 0x1c4, 0x468 };
    hr = d3d->lpVtbl->CreateVertexBuffer(d3d, &vbd, &vb2, 0);
    CHECK_HR(hr, "CreateVertexBuffer 0x1c4");
    D3DVERTEXBUFFERDESC vbd2 = { 0x10, D3DVBCAPS_WRITEONLY | D3DVBCAPS_SYSTEMMEMORY | D3DVBCAPS_DONOTCLIP, 0x244, 0x600 };
    hr = d3d->lpVtbl->CreateVertexBuffer(d3d, &vbd2, &vb1, 0);
    CHECK_HR(hr, "CreateVertexBuffer 0x244");
    /* (D3DDrv's 0xc8 window holds the 0x244 buffer; swap the names back.) */
    IDirect3DVertexBuffer7 *t = vb1;
    vb1 = vb2;
    vb2 = t;
    vb1_pos = vb2_pos = 0;

    int n = 0;
    have8888 = have1555 = 0;
    hr = dev->lpVtbl->EnumTextureFormats(dev, texfmt_cb, &n);
    CHECK_HR(hr, "EnumTextureFormats");
    check(have8888 && have1555, "8888 and 1555 texture formats (%d formats)", n);

    D3DMATRIX proj;
    memset(&proj, 0, sizeof proj);
    proj.m[0][0] = proj.m[1][1] = 1.0f;
    proj.m[2][2] = 1.0000305f;
    proj.m[2][3] = 1.0f;
    proj.m[3][2] = -1.0000305f;
    hr = dev->lpVtbl->SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &proj);
    CHECK_HR(hr, "SetTransform(PROJECTION)");

    gamma_ctl = NULL;
    if (hal.dwCaps2 & DDCAPS2_PRIMARYGAMMA) {
        hr = prim->lpVtbl->QueryInterface(prim, &IID_IDirectDrawGammaControl, (void **)&gamma_ctl);
        CHECK_HR(hr, "QueryInterface(IID_IDirectDrawGammaControl)");
    }
    init_render_state();
    init_texture_stage_state();
}

static void unset_res(void)
{
    if (gamma_ctl)
        gamma_ctl->lpVtbl->Release(gamma_ctl);
    vb1->lpVtbl->Release(vb1);
    vb2->lpVtbl->Release(vb2);
    ULONG r = dev->lpVtbl->Release(dev);
    check(r == 0, "device Release -> %u", (unsigned)r);
    zs->lpVtbl->Release(zs);
    /* UnSetRes releases the clipper it already released in SetRes, while
     * the primary still has it set. */
    if (clipper) {
        clipper->lpVtbl->Release(clipper);
        clipper = NULL;
    }
    back->lpVtbl->Release(back);
    r = prim->lpVtbl->Release(prim);
    check(r == 0, "primary Release -> %u", (unsigned)r);
    dd->lpVtbl->RestoreDisplayMode(dd);
    dd->lpVtbl->FlipToGDISurface(dd);
    dd->lpVtbl->SetCooperativeLevel(dd, (HWND)0x10010, DDSCL_NORMAL);
    d3d->lpVtbl->Release(d3d);
    r = dd->lpVtbl->Release(dd);
    check(r == 0, "DirectDraw Release -> %u", (unsigned)r);
    dd = NULL;
}

/* D3DDrv's Lock()/Unlock(Blit) around a frame. */
static void frame_begin(DWORD clear_color, int clear_target)
{
    CHECK_HR(dd->lpVtbl->TestCooperativeLevel(dd), "TestCooperativeLevel");
    HRESULT hr = dev->lpVtbl->Clear(dev, 0, NULL, D3DCLEAR_ZBUFFER | (clear_target ? D3DCLEAR_TARGET : 0),
                                    clear_color, 1.0f, 0);
    CHECK_HR(hr, "Clear");
    CHECK_HR(dev->lpVtbl->BeginScene(dev), "BeginScene");
}

static void frame_end(int fullscreen)
{
    CHECK_HR(dev->lpVtbl->EndScene(dev), "EndScene");
    HRESULT hr;
    if (fullscreen) {
        hr = prim->lpVtbl->Flip(prim, NULL, DDFLIP_WAIT | DDFLIP_NOVSYNC);
        CHECK_HR(hr, "Flip");
    } else {
        RECT dst = { 0, 0, W, H }, src = { 0, 0, W, H };
        hr = prim->lpVtbl->Blt(prim, &dst, back, &src, DDBLT_WAIT, NULL);
        CHECK_HR(hr, "Blt to primary");
    }
    presented++;
}

static void set_blending_none(void)
{
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 0);
    rs(D3DRENDERSTATE_ALPHATESTENABLE, 0);
    rs(D3DRENDERSTATE_ZWRITEENABLE, 1);
}

/* ==================================================================== */
/* Rendering tests                                                       */
/* ==================================================================== */

static void test_rendering(int bpp)
{
    const char *mode = bpp == 16 ? "16-bit" : "32-bit";
    int tol = bpp == 16 ? 12 : 3;
    tex16 = bpp == 16;
    printf("rendering, %s\n", mode);
    const DDPIXELFORMAT *tf = bpp == 16 ? &fmt1555 : &fmt8888;
    /* textures: quadrants (8x8, mipmapped, Load), lightmap gray (Blt) */
    DWORD (*qf[3])(int, int, int, int, void *) = { fill_quadrants, fill_solid, fill_blue_red };
    DWORD green = bpp == 16 ? 0x83e0 : 0xff00ff00;
    void *qc[3] = { NULL, &green, NULL };
    struct vtex quads = make_texture(8, 8, tf, qf, qc, 0);
    check(quads.n == 3, "8x8 pool texture has 3 levels (no 1x1, as D3DDrv creates them): %d", quads.n);
    DDSURFACEDESC2 vd;
    memset(&vd, 0, sizeof vd);
    vd.dwSize = sizeof vd;
    CHECK_HR(quads.lv[0]->lpVtbl->GetSurfaceDesc(quads.lv[0], &vd), "GetSurfaceDesc(video texture)");
    check((vd.ddsCaps.dwCaps & (DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM)) == (DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM),
          "video texture reports LOCALVIDMEM (no spill)");

    DWORD gray128 = bpp == 16 ? 0xc210 : 0xff808080, gray192 = bpp == 16 ? 0xe318 : 0xffc0c0c0;
    DWORD (*sf[8])(int, int, int, int, void *) = { fill_solid, fill_solid, fill_solid, fill_solid,
                                                   fill_solid, fill_solid, fill_solid, fill_solid };
    void *g128[8] = { &gray128, &gray128, &gray128, &gray128, &gray128, &gray128, &gray128, &gray128 };
    void *g192[8] = { &gray192, &gray192, &gray192, &gray192, &gray192, &gray192, &gray192, &gray192 };
    struct vtex tex_a = make_texture(16, 16, tf, sf, g128, 0);
    struct vtex lightmap = make_texture(16, 8, tf, sf, g192, 1);
    DWORD (*af[3])(int, int, int, int, void *) = { fill_alpha_halves, fill_alpha_halves, fill_alpha_halves };
    void *ac[3] = { NULL, NULL, NULL };
    struct vtex alpha = make_texture(8, 8, tf, af, ac, 0);

    /* ---- frame 1 ---- */
    frame_begin(0x00336699, 1);
    set_blending_none();
    /* untextured, as EndFlash/Draw2DLine: COLOROP DISABLE, ALPHAOP SELECTARG2 */
    tss(0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    tss(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    quad_1c4(100, 100, 200, 200, 0.5f, 1.0f, 0xff00ff00, 0);
    /* textured: MODULATE with white diffuse, point sampling, no mip */
    tss(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    tss(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    tss(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
    tss(0, D3DTSS_MINFILTER, D3DTFN_POINT);
    tss(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    dev->lpVtbl->SetTexture(dev, 0, quads.lv[0]);
    quad_1c4(300, 100, 364, 164, 0.5f, 1.0f, 0xffffffff, 0);
    /* mipmapped minification: 8x8 onto 2x2 pixels selects the 2x2 level
     * (blue | red) */
    tss(0, D3DTSS_MIPFILTER, D3DTFP_POINT);
    tss(0, D3DTSS_MIPMAPLODBIAS, f2dw(0.0f));
    quad_1c4(400, 100, 402, 102, 0.5f, 1.0f, 0xffffffff, 0);
    /* ... and onto 1 pixel, the generated 1x1 level (purple: box filter of
     * the 2x2, which D3DDrv's chains stop at) */
    quad_1c4(410, 100, 411, 101, 0.5f, 1.0f, 0xffffffff, 0);
    tss(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    /* clear with a rectangle */
    D3DRECT cr = { 10, 10, 20, 20 };
    CHECK_HR(dev->lpVtbl->Clear(dev, 1, &cr, D3DCLEAR_TARGET, 0x00ffffff, 1.0f, 0), "Clear(rect)");
    /* two stages: texture * diffuse, then * lightmap (MODULATE / MODULATE2X) */
    tss(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    tss(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    dev->lpVtbl->SetTexture(dev, 0, tex_a.lv[0]);
    dev->lpVtbl->SetTexture(dev, 1, lightmap.lv[0]);
    tss(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
    tss(1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    quad_244(100, 250, 150, 300, 0xffffffff);
    tss(1, D3DTSS_COLOROP, D3DTOP_MODULATE2X);
    quad_244(200, 250, 250, 300, 0xffffffff);
    tss(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    tss(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->lpVtbl->SetTexture(dev, 1, NULL);
    /* alpha blending SRCALPHA/INVSRCALPHA: half red over the background */
    tss(0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    tss(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 1);
    rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    quad_1c4(300, 250, 350, 300, 0.5f, 1.0f, 0x80ff0000, 0);
    /* modulated (DESTCOLOR, SRCCOLOR): dst * src * 2 */
    rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_DESTCOLOR);
    rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_SRCCOLOR);
    quad_1c4(360, 250, 410, 300, 0.5f, 1.0f, 0xff808080, 0);
    /* additive ONE/ONE */
    rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE);
    rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    quad_1c4(420, 250, 470, 300, 0.5f, 1.0f, 0xff400000, 0);
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 0);
    /* alpha test (masked): left half alpha 0 is discarded */
    tss(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    tss(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    tss(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
    tss(0, D3DTSS_MINFILTER, D3DTFN_POINT);
    dev->lpVtbl->SetTexture(dev, 0, alpha.lv[0]);
    rs(D3DRENDERSTATE_ALPHATESTENABLE, 1);
    quad_1c4(500, 250, 516, 266, 0.5f, 1.0f, 0xffffffff, 0);
    rs(D3DRENDERSTATE_ALPHATESTENABLE, 0);
    dev->lpVtbl->SetTexture(dev, 0, NULL);
    /* fog (PreDrawGouraud): linear table fog, W-based, start 0, end 100 */
    tss(0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    tss(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    rs(D3DRENDERSTATE_FOGENABLE, 1);
    rs(D3DRENDERSTATE_FOGCOLOR, 0xffff0000);
    rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
    rs(D3DRENDERSTATE_FOGSTART, f2dw(0.0f));
    rs(D3DRENDERSTATE_FOGEND, f2dw(100.0f));
    quad_1c4(100, 350, 120, 370, 0.5f, 1.0f / 50.0f, 0xff00ff00, 0);
    quad_1c4(130, 350, 150, 370, 0.5f, 1.0f / 100.0f, 0xff00ff00, 0);
    quad_1c4(160, 350, 180, 370, 0.5f, 1.0f / 10.0f, 0xff00ff00, 0);
    rs(D3DRENDERSTATE_FOGENABLE, 0);
    /* specular add */
    rs(D3DRENDERSTATE_SPECULARENABLE, 1);
    quad_1c4(200, 350, 220, 370, 0.5f, 1.0f, 0xff202020, 0x00404040);
    rs(D3DRENDERSTATE_SPECULARENABLE, 0);
    /* depth: LESSEQUAL keeps the nearer quad; EQUAL redraws it */
    quad_1c4(250, 350, 280, 380, 0.5f, 1.0f, 0xffff0000, 0);
    quad_1c4(250, 350, 280, 380, 0.7f, 1.0f, 0xff00ff00, 0);
    quad_1c4(260, 350, 280, 380, 0.3f, 1.0f, 0xff0000ff, 0);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_EQUAL);
    quad_1c4(270, 350, 280, 380, 0.3f, 1.0f, 0xffffff00, 0);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    /* culling: D3DCULL_CCW drops counter-clockwise (on screen) triangles */
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_CCW);
    struct v1c4 cw[3] = { { 300, 350, 0.1f, 1, 0xffff00ff, 0, 0, 0 }, { 340, 350, 0.1f, 1, 0xffff00ff, 0, 0, 0 },
                          { 340, 390, 0.1f, 1, 0xffff00ff, 0, 0, 0 } };
    struct v1c4 ccw[3] = { { 350, 350, 0.1f, 1, 0xffff00ff, 0, 0, 0 }, { 390, 390, 0.1f, 1, 0xffff00ff, 0, 0, 0 },
                           { 390, 350, 0.1f, 1, 0xffff00ff, 0, 0, 0 } };
    draw_1c4(D3DPT_TRIANGLELIST, cw, 3);
    draw_1c4(D3DPT_TRIANGLELIST, ccw, 3);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    /* a 2D line (Draw2DLine: LINESTRIP of 2 from the vertex buffer) */
    struct v1c4 line[2] = { { 400, 400, 0.1f, 1, 0xffffffff, 0, 0, 0 }, { 440, 400, 0.1f, 1, 0xffffffff, 0, 0, 0 } };
    draw_1c4(D3DPT_LINESTRIP, line, 2);
    /* DrawPrimitive (user memory), strip, and indexed */
    struct v1c4 strip[4] = { { 450 - 0.5f, 350 - 0.5f, 0.1f, 1, 0xff00ffff, 0, 0, 0 },
                             { 470 - 0.5f, 350 - 0.5f, 0.1f, 1, 0xff00ffff, 0, 0, 0 },
                             { 450 - 0.5f, 370 - 0.5f, 0.1f, 1, 0xff00ffff, 0, 0, 0 },
                             { 470 - 0.5f, 370 - 0.5f, 0.1f, 1, 0xff00ffff, 0, 0, 0 } };
    CHECK_HR(dev->lpVtbl->DrawPrimitive(dev, D3DPT_TRIANGLESTRIP, 0x1c4, strip, 4, 0), "DrawPrimitive strip");
    WORD idx[6] = { 0, 1, 2, 2, 1, 3 };
    for (int i = 0; i < 4; i++) {
        strip[i].x += 30;
        strip[i].diffuse = 0xffff8000;
    }
    CHECK_HR(dev->lpVtbl->DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0x1c4, strip, 4, idx, 6, 0),
             "DrawIndexedPrimitive");
    /* hit testing inside the scene, as PushHit: lock flags 0, read, mark, unlock */
    DDSURFACEDESC2 hd;
    memset(&hd, 0, sizeof hd);
    hd.dwSize = sizeof hd;
    HRESULT hr = back->lpVtbl->Lock(back, NULL, &hd, 0, NULL);
    CHECK_HR(hr, "PushHit Lock");
    if (hr == DD_OK) {
        uint8_t *p = (uint8_t *)hd.lpSurface + 5 * hd.lPitch;
        if (hd.ddpfPixelFormat.dwRGBBitCount == 32) {
            check((((uint32_t *)p)[5] & 0xffffff) == 0x336699, "hit pixel before marking %06x",
                  ((uint32_t *)p)[5] & 0xffffff);
            ((uint32_t *)p)[5] = 0xfe0d;
        } else {
            ((uint16_t *)p)[5] = 0xfe0d;
        }
        back->lpVtbl->Unlock(back, NULL);
    }
    frame_end(1);

    /* ---- check frame 1 through the back buffer ---- */
    lock_read(back);
    CHECK_PX(50, 50, 0x336699, tol, "clear colour");
    CHECK_PX(100, 100, 0x00ff00, tol, "quad top-left pixel");
    CHECK_PX(199, 199, 0x00ff00, tol, "quad bottom-right pixel");
    CHECK_PX(99, 100, 0x336699, tol, "left of quad");
    CHECK_PX(100, 99, 0x336699, tol, "above quad");
    CHECK_PX(200, 150, 0x336699, tol, "right of quad");
    CHECK_PX(150, 200, 0x336699, tol, "below quad");
    CHECK_PX(301, 101, 0xff0000, tol, "texture quadrant top-left (red)");
    CHECK_PX(362, 101, 0x00ff00, tol, "texture quadrant top-right (green)");
    CHECK_PX(301, 162, 0x0000ff, tol, "texture quadrant bottom-left (blue)");
    CHECK_PX(362, 162, 0xffffff, tol, "texture quadrant bottom-right (white)");
    CHECK_PX(331, 131, 0xff0000, tol, "texel boundary: last texel of the top-left quadrant");
    CHECK_PX(332, 132, 0xffffff, tol, "texel boundary: first texel of the bottom-right quadrant");
    CHECK_PX(400, 100, 0x0000ff, tol, "mip level 2, left texel");
    CHECK_PX(401, 100, 0xff0000, tol, "mip level 2, right texel");
    CHECK_PX(410, 100, 0x800080, tol + 2, "generated 1x1 mip level");
    CHECK_PX(10, 10, 0xffffff, tol, "clear rect inside");
    CHECK_PX(19, 19, 0xffffff, tol, "clear rect inside corner");
    CHECK_PX(9, 10, 0x336699, tol, "clear rect left");
    CHECK_PX(20, 20, 0x336699, tol, "clear rect bottom-right exclusive");
    CHECK_PX(125, 275, 0x606060, tol + 2, "MODULATE lightmap: 128 * 192 / 255");
    CHECK_PX(225, 275, 0xc1c1c1, tol + 2, "MODULATE2X lightmap");
    CHECK_PX(325, 275, 0x99334c, tol + 2, "alpha blend half red over background");
    CHECK_PX(385, 275, 0x336699 /* * 0x80 * 2 / 255 */, tol + 2, "modulated blend (dst*src*2)");
    CHECK_PX(445, 275, 0x736699, tol + 2, "additive blend");
    CHECK_PX(502, 258, 0x336699, tol, "alpha test discards alpha 0");
    CHECK_PX(513, 258, 0xffffff, tol, "alpha test keeps alpha 255");
    CHECK_PX(110, 360, 0x808000, tol + 2, "fog at w=50 of 100: half");
    CHECK_PX(140, 360, 0xff0000, tol + 2, "fog at w=100: fog colour");
    CHECK_PX(170, 360, 0x1ae600, tol + 3, "fog at w=10: 90% object");
    CHECK_PX(210, 360, 0x606060, tol + 2, "specular add");
    CHECK_PX(255, 360, 0xff0000, tol, "depth: nearer quad kept");
    CHECK_PX(265, 360, 0x0000ff, tol, "depth: even nearer quad drawn");
    CHECK_PX(275, 360, 0xffff00, tol, "depth EQUAL redraw");
    CHECK_PX(335, 360, 0xff00ff, tol, "D3DCULL_CCW keeps the clockwise triangle");
    CHECK_PX(385, 360, 0x336699, tol, "D3DCULL_CCW culls the counter-clockwise triangle");
    CHECK_PX(420, 400, 0xffffff, tol, "2D line");
    CHECK_PX(460, 360, 0x00ffff, tol, "DrawPrimitive strip");
    CHECK_PX(490, 360, 0xff8000, tol + 4, "DrawIndexedPrimitive");
    if (bpp == 32)
        CHECK_PX(5, 5, 0x00fe0d, 0, "hit marker written back by Unlock");
    CHECK_PX(6, 5, 0x336699, tol, "pixel next to the hit marker");
    unlock();

    /* the presented frame (RL_FRAMEDUMP) and the primary */
    unsigned f = presented - 1;
    check(near(dump_px(f, 150, 150), 0x00ff00, tol), "presented frame: quad (%06x)", dump_px(f, 150, 150));
    check(near(dump_px(f, 50, 50), 0x336699, tol), "presented frame: background (%06x)", dump_px(f, 50, 50));
    lock_read(prim);
    CHECK_PX(150, 150, 0x00ff00, tol, "primary lock: quad");
    CHECK_PX(301, 101, 0xff0000, tol, "primary lock: texture");
    unlock();

    /* ---- frame 2: Theora video frame (DrawVideoFrame) and gamma ---- */
    frame_begin(0x00000000, 1);
    CHECK_HR(dev->lpVtbl->EndScene(dev), "EndScene");
    DDPIXELFORMAT bpf;
    memset(&bpf, 0, sizeof bpf);
    bpf.dwSize = 0x20;
    CHECK_HR(back->lpVtbl->GetPixelFormat(back, &bpf), "back GetPixelFormat");
    DDSURFACEDESC2 vdesc;
    memset(&vdesc, 0, sizeof vdesc);
    vdesc.dwSize = 0x7c;
    vdesc.dwFlags = 0x1007;
    vdesc.dwWidth = 16;
    vdesc.dwHeight = 8;
    vdesc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
    vdesc.ddpfPixelFormat = bpf;
    IDirectDrawSurface7 *vs = NULL;
    hr = dd->lpVtbl->CreateSurface(dd, &vdesc, &vs, NULL);
    CHECK_HR(hr, "CreateSurface(video frame)");
    if (vs) {
        RECT r = { 0, 0, 16, 8 };
        DDSURFACEDESC2 ld;
        memset(&ld, 0, sizeof ld);
        ld.dwSize = 0x7c;
        hr = vs->lpVtbl->Lock(vs, &r, &ld, DDLOCK_WRITEONLY | DDLOCK_DONOTWAIT, NULL);
        CHECK_HR(hr, "video frame Lock");
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 16; x++) {
                uint8_t *p = (uint8_t *)ld.lpSurface + (size_t)y * ld.lPitch;
                if (bpp == 32)
                    ((uint32_t *)p)[x] = x < 8 ? 0x00ff8000 : 0x000080ff;
                else
                    ((uint16_t *)p)[x] = x < 8 ? 0xfc00 : 0x041f;
            }
        vs->lpVtbl->Unlock(vs, NULL);
        RECT dst = { 0, 0, 64, 32 }, src = { 0, 0, 16, 8 };
        hr = back->lpVtbl->Blt(back, &dst, vs, &src, DDBLT_WAIT, NULL);
        CHECK_HR(hr, "Blt(video frame)");
        vs->lpVtbl->Release(vs);
    }
    if (gamma_ctl) {
        DDGAMMARAMP ramp;
        for (int i = 0; i < 256; i++) {
            int v = i * 2 * 257;
            ramp.red[i] = ramp.green[i] = ramp.blue[i] = (WORD)(v > 65535 ? 65535 : v);
        }
        CHECK_HR(gamma_ctl->lpVtbl->SetGammaRamp(gamma_ctl, 0, &ramp), "SetGammaRamp");
    }
    CHECK_HR(prim->lpVtbl->Flip(prim, NULL, DDFLIP_WAIT), "Flip");
    presented++;
    lock_read(back);
    CHECK_PX(10, 16, bpp == 32 ? 0xff8000 : 0xff8000, tol, "video frame left half (stretched x4)");
    CHECK_PX(50, 16, bpp == 32 ? 0x0080ff : 0x0080ff, tol, "video frame right half");
    CHECK_PX(64, 16, 0x000000, tol, "outside the video frame rect");
    unlock();
    f = presented - 1;
    check(near(dump_px(f, 10, 16), 0xffff00, tol + 2), "gamma ramp x2 applied on screen (%06x)", dump_px(f, 10, 16));
    check(near(dump_px(f, 50, 16), 0x00ffff, tol + 2), "gamma ramp x2 applied on screen (%06x)", dump_px(f, 50, 16));
    if (gamma_ctl) {
        DDGAMMARAMP ramp;
        for (int i = 0; i < 256; i++)
            ramp.red[i] = ramp.green[i] = ramp.blue[i] = (WORD)(i * 257);
        gamma_ctl->lpVtbl->SetGammaRamp(gamma_ctl, 0, &ramp);
    }

    /* Flush: unset textures on all stages */
    for (int s = 0; s < 4; s++)
        dev->lpVtbl->SetTexture(dev, (DWORD)s, NULL);
    release_chain(quads.lv, quads.n);
    release_chain(tex_a.lv, tex_a.n);
    release_chain(lightmap.lv, lightmap.n);
    release_chain(alpha.lv, alpha.n);
}

/* ==================================================================== */
/* Other tests                                                           */
/* ==================================================================== */

static void test_vidmem_budget(void)
{
    printf("video memory budget\n");
    DWORD total = 0, freebefore = 0, freenow = 0;
    DDSCAPS2 caps = { DDSCAPS_TEXTURE, 0, 0, 0 };
    CHECK_HR(dd->lpVtbl->GetAvailableVidMem(dd, &caps, &total, &freebefore), "GetAvailableVidMem");
    IDirectDrawSurface7 *texs[256][16];
    int counts[256], n = 0;
    HRESULT hr = DD_OK;
    while (n < 256) {
        counts[n] = make_chain(256, 256, DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP |
                                             DDSCAPS_LOCALVIDMEM, DDSCAPS2_HINTDYNAMIC, &fmt8888, texs[n], &hr);
        if (!counts[n])
            break;
        n++;
    }
    /* 256x256x4 with 8 levels is 349520 bytes */
    unsigned expect = freebefore / 349520;
    check(hr == DDERR_OUTOFVIDEOMEMORY, "out of video memory reported as DDERR_OUTOFVIDEOMEMORY (0x%x)", (unsigned)hr);
    check(n == (int)expect, "%d 256x256 textures fit, expected %u", n, expect);
    for (int i = 0; i < n; i++)
        release_chain(texs[i], counts[i]);
    CHECK_HR(dd->lpVtbl->GetAvailableVidMem(dd, &caps, &total, &freenow), "GetAvailableVidMem");
    check(freenow == freebefore, "video memory returned after Release (%u vs %u)", (unsigned)freenow,
          (unsigned)freebefore);
}

static void test_windowed(void)
{
    printf("windowed mode\n");
    frame_begin(0x00102030, 1);
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 0);
    tss(0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    tss(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    quad_1c4(20, 20, 40, 40, 0.5f, 1.0f, 0xffffff00, 0);
    frame_end(0);
    unsigned f = presented - 1;
    check(near(dump_px(f, 30, 30), 0xffff00, 3), "windowed Blt to primary presents (%06x)", dump_px(f, 30, 30));
    check(near(dump_px(f, 5, 5), 0x102030, 3), "windowed background (%06x)", dump_px(f, 5, 5));
    RECT r = { 0, 0, W, H };
    DDSURFACEDESC2 d;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    HRESULT hr = prim->lpVtbl->Lock(prim, &r, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
    CHECK_HR(hr, "primary Lock with the client rect (ReadPixels)");
    if (hr == DD_OK) {
        uint32_t v = ((uint32_t *)((uint8_t *)d.lpSurface + 30 * d.lPitch))[30] & 0xffffff;
        check(near(v, 0xffff00, 3), "ReadPixels sees the frame (%06x)", v);
        prim->lpVtbl->Unlock(prim, NULL);
    }
}

static void test_ddraw1(void)
{
    printf("DirectDrawCreate (WinDrv)\n");
    int n = 0;
    PFN_EnumA enum_a = (PFN_EnumA)export("DirectDrawEnumerateA");
    CHECK_HR(enum_a(enum_dd_cb_a, &n), "DirectDrawEnumerateA");
    check(n == 1, "DirectDrawEnumerateA: one driver");
    PFN_Create create = (PFN_Create)export("DirectDrawCreate");
    IDirectDraw *dd1 = NULL;
    CHECK_HR(create(NULL, &dd1, NULL), "DirectDrawCreate");
    void *dd2 = (void *)1;
    HRESULT hr = dd1->lpVtbl->QueryInterface(dd1, &IID_IDirectDraw2, &dd2);
    check(hr == E_NOINTERFACE && dd2 == NULL, "IDirectDraw2 refused, so WinDrv does not use DirectDraw (0x%x)",
          (unsigned)hr);
    IDirectDraw7 *dd7 = NULL;
    CHECK_HR(dd1->lpVtbl->QueryInterface(dd1, &IID_IDirectDraw7, (void **)&dd7), "QueryInterface(IDirectDraw7)");
    if (dd7)
        dd7->lpVtbl->Release(dd7);
    ULONG r = dd1->lpVtbl->Release(dd1);
    check(r == 0, "IDirectDraw Release -> %u", (unsigned)r);
}

static void test_mip_walk(void)
{
    printf("mip chains and attachments\n");
    IDirectDrawSurface7 *lv[16];
    int n = make_chain(256, 128, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP, 0,
                       &fmt8888, lv, NULL);
    check(n == 7, "256x128 chain: 7 levels (%d)", n);
    for (int i = 0; i < n; i++) {
        DDSURFACEDESC2 d;
        memset(&d, 0, sizeof d);
        d.dwSize = sizeof d;
        lv[i]->lpVtbl->GetSurfaceDesc(lv[i], &d);
        check((int)d.dwWidth == 256 >> i && (int)d.dwHeight == 128 >> i, "level %d size %ux%u", i,
              (unsigned)d.dwWidth, (unsigned)d.dwHeight);
    }
    DDSCAPS2 zc = { DDSCAPS_ZBUFFER, 0, 0, 0 };
    IDirectDrawSurface7 *z = NULL;
    check(back->lpVtbl->GetAttachedSurface(back, &zc, &z) == DD_OK && z == zs, "back buffer's attached z-buffer");
    if (z)
        z->lpVtbl->Release(z);
    release_chain(lv, n);
}


/* ==================================================================== */
/* More of the fixed-function pipeline and surface paths                 */
/* ==================================================================== */

static void scene(DWORD clear)
{
    CHECK_HR(dev->lpVtbl->Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, clear, 1.0f, 0), "Clear");
    CHECK_HR(dev->lpVtbl->BeginScene(dev), "BeginScene");
}

static void scene_end_read(void)
{
    CHECK_HR(dev->lpVtbl->EndScene(dev), "EndScene");
    lock_read(back);
}

/* one solid-colour texture */
static struct vtex solid_tex(DWORD argb)
{
    static DWORD c[8];
    DWORD (*f[8])(int, int, int, int, void *);
    void *ctx[8];
    for (int i = 0; i < 8; i++) {
        c[i] = argb;
        f[i] = fill_solid;
        ctx[i] = &c[i];
    }
    return make_texture(8, 8, &fmt8888, f, ctx, 0);
}

static void stage0(DWORD cop, DWORD c1, DWORD c2, DWORD aop, DWORD a1, DWORD a2)
{
    tss(0, D3DTSS_COLOROP, cop);
    tss(0, D3DTSS_COLORARG1, c1);
    tss(0, D3DTSS_COLORARG2, c2);
    tss(0, D3DTSS_ALPHAOP, aop);
    tss(0, D3DTSS_ALPHAARG1, a1);
    tss(0, D3DTSS_ALPHAARG2, a2);
}

static void test_pipeline(void)
{
    printf("texture stage operations and states\n");
    tex16 = 0;
    struct vtex t = solid_tex(0x80406080);   /* alpha 0x80, rgb 40 60 80 */
    set_blending_none();
    rs(D3DRENDERSTATE_TEXTUREFACTOR, 0x40102030);
    dev->lpVtbl->SetTexture(dev, 0, t.lv[0]);
    tss(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    scene(0x00000000);
    /* each quad 10x10 at x = 10 + 20 * i */
    struct { DWORD cop, c1, c2, aop, a1, a2; DWORD diffuse; unsigned want; const char *what; } cases[] = {
        { D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xff102030, 0x5080b0, "ADD" },
        { D3DTOP_SUBTRACT, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xff102030, 0x304050, "SUBTRACT" },
        { D3DTOP_ADDSIGNED, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xff808080, 0x406080, "ADDSIGNED" },
        { D3DTOP_SELECTARG1, D3DTA_TFACTOR, 0, D3DTOP_SELECTARG1, D3DTA_TFACTOR, 0, 0xffffffff, 0x102030, "TFACTOR" },
        { D3DTOP_SELECTARG1, D3DTA_TEXTURE | D3DTA_COMPLEMENT, 0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xffffffff, 0xbf9f7f, "COMPLEMENT" },
        { D3DTOP_SELECTARG1, D3DTA_TEXTURE | D3DTA_ALPHAREPLICATE, 0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xffffffff, 0x808080, "ALPHAREPLICATE" },
        { D3DTOP_BLENDTEXTUREALPHA, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xff000000, 0x203040, "BLENDTEXTUREALPHA" },
        { D3DTOP_BLENDDIFFUSEALPHA, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0x00ffffff, 0xffffff, "BLENDDIFFUSEALPHA (diffuse alpha 0)" },
        { D3DTOP_MODULATE4X, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xff404040, 0x406080, "MODULATE4X" },
        { D3DTOP_MODULATE2X, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xffffffff, 0x80c0ff, "MODULATE2X saturates" },
        { D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_SPECULAR, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xffffffff, 0x0a0b0c, "SPECULAR argument" },
        { D3DTOP_DOTPRODUCT3, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, 0xffff8080, 0xffffff, "DOTPRODUCT3" },
    };
    int n = (int)(sizeof cases / sizeof cases[0]);
    for (int i = 0; i < n; i++) {
        stage0(cases[i].cop, cases[i].c1, cases[i].c2, cases[i].aop, cases[i].a1, cases[i].a2);
        quad_1c4(10 + 20.0f * i, 10, 20 + 20.0f * i, 20, 0.5f, 1.0f, cases[i].diffuse, 0x000a0b0c);
    }
    /* alpha result of the stage, seen through blending */
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 1);
    rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ZERO);
    stage0(D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
    quad_1c4(10, 40, 20, 50, 0.5f, 1.0f, 0x80ffffff, 0);   /* alpha 0x80 * 0x80 -> 0x40 */
    stage0(D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0, D3DTOP_SELECTARG1, D3DTA_TFACTOR, 0);
    quad_1c4(30, 40, 40, 50, 0.5f, 1.0f, 0xffffffff, 0);   /* TFACTOR alpha 0x40 */
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 0);
    /* D3DCULL_CW drops clockwise triangles */
    stage0(D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_CW);
    struct v1c4 cw[3] = { { 300, 10, 0.1f, 1, 0xffffffff, 0, 0, 0 }, { 340, 10, 0.1f, 1, 0xffffffff, 0, 0, 0 },
                          { 340, 50, 0.1f, 1, 0xffffffff, 0, 0, 0 } };
    struct v1c4 ccw[3] = { { 350, 10, 0.1f, 1, 0xffffffff, 0, 0, 0 }, { 390, 50, 0.1f, 1, 0xffffffff, 0, 0, 0 },
                           { 390, 10, 0.1f, 1, 0xffffffff, 0, 0, 0 } };
    draw_1c4(D3DPT_TRIANGLELIST, cw, 3);
    draw_1c4(D3DPT_TRIANGLELIST, ccw, 3);
    rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    /* vertex fog: table mode NONE, factor in the specular alpha */
    rs(D3DRENDERSTATE_FOGENABLE, 1);
    rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
    rs(D3DRENDERSTATE_FOGCOLOR, 0x000000ff);
    quad_1c4(10, 70, 20, 80, 0.5f, 1.0f, 0xff00ff00, 0x40000000);   /* factor 0.25 */
    /* exponential table fog, W-based: exp(-0.01 * 100) */
    rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_EXP);
    rs(D3DRENDERSTATE_FOGDENSITY, f2dw(0.01f));
    quad_1c4(30, 70, 40, 80, 0.5f, 0.01f, 0xff00ff00, 0);
    rs(D3DRENDERSTATE_FOGENABLE, 0);
    /* ZBIAS pulls a coplanar decal in front of an equal-depth surface */
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_LESS);
    quad_1c4(60, 70, 70, 80, 0.5f, 1.0f, 0xffff0000, 0);
    quad_1c4(60, 70, 70, 80, 0.5f, 1.0f, 0xff00ff00, 0);    /* rejected: not LESS */
    rs(D3DRENDERSTATE_ZBIAS, 15);
    quad_1c4(65, 70, 70, 80, 0.5f, 1.0f, 0xff0000ff, 0);    /* biased: passes */
    rs(D3DRENDERSTATE_ZBIAS, 0);
    rs(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    /* ZENABLE off draws over anything; ZWRITEENABLE off leaves depth */
    rs(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
    quad_1c4(80, 70, 90, 80, 0.9f, 1.0f, 0xffffff00, 0);
    rs(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    rs(D3DRENDERSTATE_ZWRITEENABLE, 0);
    quad_1c4(100, 70, 110, 80, 0.2f, 1.0f, 0xff00ffff, 0);
    rs(D3DRENDERSTATE_ZWRITEENABLE, 1);
    quad_1c4(100, 70, 110, 80, 0.5f, 1.0f, 0xffff00ff, 0);  /* depth still 1.0: drawn */
    /* point list */
    struct v1c4 pt = { 200, 75, 0.1f, 1, 0xffffffff, 0, 0, 0 };
    draw_1c4(D3DPT_POINTLIST, &pt, 1);
    /* DrawPrimitiveStrided: positions and colours from separate arrays */
    float pos[4][4] = { { 219.5f, 69.5f, 0.1f, 1 }, { 229.5f, 69.5f, 0.1f, 1 }, { 229.5f, 79.5f, 0.1f, 1 },
                        { 219.5f, 79.5f, 0.1f, 1 } };
    DWORD col[4] = { 0xff123456, 0xff123456, 0xff123456, 0xff123456 };
    D3DDRAWPRIMITIVESTRIDEDDATA sd;
    memset(&sd, 0, sizeof sd);
    sd.position.lpvData = pos;
    sd.position.dwStride = 16;
    sd.diffuse.lpvData = col;
    sd.diffuse.dwStride = 4;
    CHECK_HR(dev->lpVtbl->DrawPrimitiveStrided(dev, D3DPT_TRIANGLEFAN, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, &sd, 4, 0),
             "DrawPrimitiveStrided");
    /* untransformed vertices: identity world/view, orthographic projection */
    D3DMATRIX saved, id;
    dev->lpVtbl->GetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &saved);
    memset(&id, 0, sizeof id);
    id.m[0][0] = id.m[1][1] = id.m[2][2] = id.m[3][3] = 1.0f;
    dev->lpVtbl->SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &id);
    struct { float x, y, z; DWORD c; } xyz[3] = { { -1, 1, 0.5f, 0xff00ff80 }, { 1, 1, 0.5f, 0xff00ff80 },
                                                  { -1, -1, 0.5f, 0xff00ff80 } };
    D3DVIEWPORT7 vp = { 400, 100, 100, 100, 0.0f, 1.0f };
    dev->lpVtbl->SetViewport(dev, &vp);
    CHECK_HR(dev->lpVtbl->DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, xyz, 3, 0),
             "DrawPrimitive XYZ");
    dev->lpVtbl->SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &saved);
    /* a smaller viewport also clips pre-transformed vertices and clears */
    quad_1c4(380, 120, 420, 160, 0.1f, 1.0f, 0xffffffff, 0);
    D3DRECT all = { 0, 0, W, H };
    CHECK_HR(dev->lpVtbl->Clear(dev, 1, &all, D3DCLEAR_TARGET, 0x00ff0000, 1.0f, 0), "Clear in viewport");
    D3DVIEWPORT7 full = { 0, 0, (DWORD)W, (DWORD)H, 0.0f, 1.0f };
    dev->lpVtbl->SetViewport(dev, &full);
    scene_end_read();
    for (int i = 0; i < n; i++)
        CHECK_PX(15 + 20 * i, 15, cases[i].want, 4, cases[i].what);
    CHECK_PX(15, 45, 0x404040, 3, "alpha op MODULATE (texture alpha * diffuse alpha)");
    CHECK_PX(35, 45, 0x404040, 3, "alpha from TFACTOR");
    CHECK_PX(335, 20, 0x000000, 3, "D3DCULL_CW culls the clockwise triangle");
    CHECK_PX(385, 20, 0xffffff, 3, "D3DCULL_CW keeps the counter-clockwise triangle");
    CHECK_PX(15, 75, 0x0040bf, 4, "vertex fog from specular alpha");
    CHECK_PX(35, 75, 0x005e9f, 4, "EXP table fog at w=100, density 0.01");
    CHECK_PX(62, 75, 0xff0000, 3, "LESS rejects the coplanar second quad");
    CHECK_PX(67, 75, 0x0000ff, 3, "ZBIAS brings the decal forward");
    CHECK_PX(85, 75, 0xffff00, 3, "ZENABLE FALSE");
    CHECK_PX(105, 75, 0xff00ff, 3, "ZWRITEENABLE FALSE left the depth buffer alone");
    CHECK_PX(200, 75, 0xffffff, 3, "point list");
    CHECK_PX(225, 75, 0x123456, 3, "DrawPrimitiveStrided");
    CHECK_PX(420, 110, 0xff0000, 3, "Clear limited to the viewport (inside)");
    CHECK_PX(399, 110, 0x000000, 3, "Clear limited to the viewport (outside)");
    CHECK_PX(385, 130, 0x000000, 3, "pre-transformed quad clipped by the smaller viewport");
    unlock();
    /* the XYZ triangle, before the viewport was cleared: redo without the clear */
    scene(0x00000000);
    dev->lpVtbl->SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &id);
    dev->lpVtbl->SetViewport(dev, &vp);
    stage0(D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0);
    CHECK_HR(dev->lpVtbl->DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, xyz, 3, 0),
             "DrawPrimitive XYZ");
    quad_1c4(380, 180, 420, 220, 0.1f, 1.0f, 0xffffffff, 0);
    dev->lpVtbl->SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &saved);
    dev->lpVtbl->SetViewport(dev, &full);
    scene_end_read();
    CHECK_PX(405, 105, 0x00ff80, 3, "XYZ triangle: top-left corner of the viewport");
    CHECK_PX(494, 105, 0x00ff80, 3, "XYZ triangle: top edge");
    CHECK_PX(494, 194, 0x000000, 3, "XYZ triangle: bottom-right corner empty");
    CHECK_PX(399, 105, 0x000000, 3, "XYZ triangle: left of the viewport");
    CHECK_PX(410, 190, 0xffffff, 3, "pre-transformed quad inside the viewport");
    CHECK_PX(390, 190, 0x000000, 3, "pre-transformed quad clipped by the viewport");
    unlock();
    dev->lpVtbl->SetTexture(dev, 0, NULL);
    release_chain(t.lv, t.n);
    init_texture_stage_state();
}

static void test_surfaces(void)
{
    printf("managed and video textures, fills, BltFast\n");
    /* a managed texture, locked directly */
    DDSURFACEDESC2 d;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    d.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    d.dwWidth = 4;
    d.dwHeight = 4;
    d.ddpfPixelFormat = fmt8888;
    IDirectDrawSurface7 *m = NULL;
    CHECK_HR(dd->lpVtbl->CreateSurface(dd, &d, &m, NULL), "CreateSurface(managed)");
    DWORD red = 0xffff0000, green = 0xff00ff00;
    fill_level(m, fill_solid, &red);
    /* a video texture filled by Lock, bound before its first upload */
    d.ddsCaps.dwCaps2 = 0;
    IDirectDrawSurface7 *v = NULL;
    CHECK_HR(dd->lpVtbl->CreateSurface(dd, &d, &v, NULL), "CreateSurface(video texture)");
    /* a system texture and a video texture filled by BltFast and COLORFILL */
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
    IDirectDrawSurface7 *sys = NULL;
    CHECK_HR(dd->lpVtbl->CreateSurface(dd, &d, &sys, NULL), "CreateSurface(system texture)");
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    IDirectDrawSurface7 *v2 = NULL, *v3 = NULL;
    CHECK_HR(dd->lpVtbl->CreateSurface(dd, &d, &v2, NULL), "CreateSurface(video texture 2)");
    CHECK_HR(dd->lpVtbl->CreateSurface(dd, &d, &v3, NULL), "CreateSurface(video texture 3)");
    DDBLTFX fx;
    memset(&fx, 0, sizeof fx);
    fx.dwSize = sizeof fx;
    fx.dwFillColor = 0xff0000ff;
    CHECK_HR(sys->lpVtbl->Blt(sys, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx), "COLORFILL system texture");
    CHECK_HR(v2->lpVtbl->BltFast(v2, 0, 0, sys, NULL, 0), "BltFast into a video texture");
    fx.dwFillColor = 0xffffff00;
    CHECK_HR(v3->lpVtbl->Blt(v3, NULL, NULL, NULL, DDBLT_COLORFILL, &fx), "COLORFILL video texture");

    set_blending_none();
    stage0(D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
    tss(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    scene(0x00000000);
    dev->lpVtbl->SetTexture(dev, 0, m);
    quad_1c4(10, 10, 20, 20, 0.5f, 1.0f, 0xffffffff, 0);
    fill_level(m, fill_solid, &green);           /* re-locked mid-scene */
    quad_1c4(30, 10, 40, 20, 0.5f, 1.0f, 0xffffffff, 0);
    dev->lpVtbl->SetTexture(dev, 0, v);           /* nothing uploaded yet */
    quad_1c4(50, 10, 60, 20, 0.5f, 1.0f, 0xffffffff, 0);
    fill_level(v, fill_solid, &red);             /* Lock/Unlock uploads */
    quad_1c4(70, 10, 80, 20, 0.5f, 1.0f, 0xffffffff, 0);
    dev->lpVtbl->SetTexture(dev, 0, v2);
    quad_1c4(90, 10, 100, 20, 0.5f, 1.0f, 0xffffffff, 0);
    dev->lpVtbl->SetTexture(dev, 0, v3);
    quad_1c4(110, 10, 120, 20, 0.5f, 1.0f, 0xffffffff, 0);
    dev->lpVtbl->SetTexture(dev, 0, NULL);
    CHECK_HR(dev->lpVtbl->EndScene(dev), "EndScene");
    /* COLORFILL of a rectangle of the back buffer */
    RECT fr = { 200, 10, 210, 20 };
    fx.dwFillColor = 0x00808080;
    CHECK_HR(back->lpVtbl->Blt(back, &fr, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx), "COLORFILL back buffer");
    lock_read(back);
    CHECK_PX(15, 15, 0xff0000, 3, "managed texture");
    CHECK_PX(35, 15, 0x00ff00, 3, "managed texture re-locked between draws");
    CHECK_PX(55, 15, 0x000000, 3, "texture without contents samples (0,0,0,1)");
    CHECK_PX(75, 15, 0xff0000, 3, "video texture uploaded by Unlock after SetTexture");
    CHECK_PX(95, 15, 0x0000ff, 3, "BltFast from a filled system texture");
    CHECK_PX(115, 15, 0xffff00, 3, "COLORFILL of a video texture");
    CHECK_PX(205, 15, 0x808080, 3, "COLORFILL of the back buffer, inside");
    CHECK_PX(210, 15, 0x000000, 3, "COLORFILL of the back buffer, outside");
    unlock();
    /* Lock rectangle validation and errors */
    RECT bad = { 0, 0, W + 1, 10 };
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    check(back->lpVtbl->Lock(back, &bad, &d, DDLOCK_WAIT, NULL) == DDERR_INVALIDRECT, "Lock outside the surface");
    check(back->lpVtbl->Unlock(back, NULL) == DDERR_NOTLOCKED, "Unlock without Lock");
    RECT part = { 10, 20, 30, 40 };
    CHECK_HR(back->lpVtbl->Lock(back, &part, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL), "Lock with a rectangle");
    check(((uint32_t *)d.lpSurface)[0] != 0xdeadbeef && d.lPitch >= W * 4, "rectangle lock gives the rect origin");
    check(back->lpVtbl->Lock(back, NULL, &d, DDLOCK_WAIT, NULL) == DDERR_SURFACEBUSY, "second Lock");
    back->lpVtbl->Unlock(back, NULL);
    /* depth fill through the z-buffer */
    fx.dwFillDepth = 0;
    CHECK_HR(zs->lpVtbl->Blt(zs, NULL, NULL, NULL, DDBLT_DEPTHFILL, &fx), "DEPTHFILL");
    scene(0x00000000);
    CHECK_HR(dev->lpVtbl->Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0), "Clear target only");
    stage0(D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0);
    CHECK_HR(zs->lpVtbl->Blt(zs, NULL, NULL, NULL, DDBLT_DEPTHFILL, &fx), "DEPTHFILL mid-scene");
    quad_1c4(10, 30, 20, 40, 0.5f, 1.0f, 0xffffffff, 0);   /* depth 0 in the buffer: rejected */
    scene_end_read();
    CHECK_PX(15, 35, 0x000000, 3, "DEPTHFILL 0 rejects everything");
    unlock();
    init_texture_stage_state();
    m->lpVtbl->Release(m);
    v->lpVtbl->Release(v);
    v2->lpVtbl->Release(v2);
    v3->lpVtbl->Release(v3);
    sys->lpVtbl->Release(sys);
}


/* Every texture format we enumerate, uploaded and sampled. */
static DDPIXELFORMAT all_fmts[16];
static int nfmts;

static HRESULT WINAPI collect_fmt_cb(DDPIXELFORMAT *pf, void *ctx)
{
    if (nfmts < 16)
        all_fmts[nfmts++] = *pf;
    return D3DENUMRET_OK;
}

static void test_formats(void)
{
    printf("texture formats\n");
    nfmts = 0;
    CHECK_HR(dev->lpVtbl->EnumTextureFormats(dev, collect_fmt_cb, NULL), "EnumTextureFormats");
    set_blending_none();
    stage0(D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, 0);
    tss(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    tss(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
    tss(0, D3DTSS_MINFILTER, D3DTFN_POINT);
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 1);
    rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirectDrawSurface7 *texs[16];
    unsigned want[16];
    scene(0x00000000);
    for (int i = 0; i < nfmts; i++) {
        const DDPIXELFORMAT *pf = &all_fmts[i];
        DDSURFACEDESC2 d;
        memset(&d, 0, sizeof d);
        d.dwSize = sizeof d;
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        d.dwWidth = d.dwHeight = 4;
        d.ddpfPixelFormat = *pf;
        texs[i] = NULL;
        CHECK_HR(dd->lpVtbl->CreateSurface(dd, &d, &texs[i], NULL), "CreateSurface(format)");
        if (!texs[i])
            continue;
        /* a colour with every channel distinct: (R,G,B) = (0xff, 0x80, 0x00),
         * alpha half where the format has alpha (blended over black) */
        DWORD pix;
        int has_a = (pf->dwFlags & DDPF_ALPHAPIXELS) != 0;
        if (pf->dwRGBBitCount == 32) {
            pix = 0x00ff8000 | (has_a ? 0x80000000u : 0x12000000u);   /* X byte must be ignored */
            want[i] = has_a ? 0x804000 : 0xff8000;
        } else if (pf->dwRBitMask == 0xf800) {
            pix = 0xfc00;   /* 565: 31, 32, 0 */
            want[i] = 0xff8200;
        } else if (pf->dwRBitMask == 0x7c00) {
            pix = (has_a ? 0x8000 : 0) | (31 << 10) | (16 << 5);   /* 1555: alpha bit set = opaque */
            want[i] = 0xff8400;
        } else {
            pix = 0x8f80;   /* 4444: alpha 8/15, (15, 8, 0) */
            want[i] = 0x884800;   /* (255, 136, 0) * alpha 8/15 */
        }
        fill_level(texs[i], fill_solid, &pix);
        dev->lpVtbl->SetTexture(dev, 0, texs[i]);
        quad_1c4(10 + 20.0f * i, 100, 20 + 20.0f * i, 110, 0.5f, 1.0f, 0xffffffff, 0);
    }
    dev->lpVtbl->SetTexture(dev, 0, NULL);
    rs(D3DRENDERSTATE_ALPHABLENDENABLE, 0);
    scene_end_read();
    check(nfmts >= 6, "at least 6 texture formats (%d)", nfmts);
    for (int i = 0; i < nfmts; i++) {
        char what[96];
        snprintf(what, sizeof what, "format %d bits flags 0x%x masks %x/%x/%x/%x", (int)all_fmts[i].dwRGBBitCount,
                 (unsigned)all_fmts[i].dwFlags, (unsigned)all_fmts[i].dwRBitMask, (unsigned)all_fmts[i].dwGBitMask,
                 (unsigned)all_fmts[i].dwBBitMask, (unsigned)all_fmts[i].dwRGBAlphaBitMask);
        CHECK_PX(15 + 20 * i, 105, want[i], 4, what);
    }
    unlock();
    for (int i = 0; i < nfmts; i++)
        if (texs[i])
            texs[i]->lpVtbl->Release(texs[i]);
    init_texture_stage_state();
}

int main(void)
{
    rl_thread_attach();
    setvbuf(stdout, NULL, _IONBF, 0);
    if (ddgl_init()) {
        fprintf(stderr, "FAIL: no GLES2 context (SDL_VIDEODRIVER=offscreen?)\n");
        return 1;
    }
    rl_video_size(&W, &H);
    printf("window %dx%d\n", W, H);

    printf("fullscreen setup (D3DDrv SetRes, 32 bpp)\n");
    set_res(1, 32);
    test_rendering(32);
    test_mip_walk();
    test_pipeline();
    test_surfaces();
    test_formats();
    test_vidmem_budget();
    unset_res();
    test_ddraw1();

    printf("fullscreen setup (16 bpp)\n");
    set_res(1, 16);
    test_rendering(16);
    unset_res();

    printf("windowed setup\n");
    set_res(0, 32);
    test_windowed();
    unset_res();

    printf("%d checks, %d failures\n", checks, failures);
    printf(failures ? "FAILED\n" : "PASSED\n");
    return failures != 0;
}
