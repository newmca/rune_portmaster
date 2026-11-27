/* ddraw.dll: DirectDraw 7 and Direct3D 7 on GLES2, for Rune's D3DDrv.dll
 * (UT "Direct3D support - internal revision 1.8d", VS2008 build).
 *
 * ==== Specification: what D3DDrv.dll does (from its disassembly) ====
 *
 * Loading. UD3DRenderDevice::SetRes(NewX, NewY, NewColorBytes, Fullscreen)
 * calls CoInitialize, LoadLibrary("ddraw.dll") and GetProcAddress for
 * "DirectDrawCreateEx" and "DirectDrawEnumerateExA". WinDrv.dll also loads
 * ddraw.dll ("Initializing DirectDraw") when GameRenderDevice is D3DDrv or
 * GlideDrv: DirectDrawEnumerateA, DirectDrawCreate(NULL, &dd, NULL), then
 * dd->QueryInterface(IID_IDirectDraw2). We refuse IDirectDraw2: WinDrv logs
 * "DirectDraw2 interface not available", releases the object and never
 * uses DirectDraw (every use of its DirectDraw2 pointer is NULL-checked),
 * so its software/DIB paths stay as they are.
 *
 * Enumeration. DirectDrawEnumerateExA(EnumDirectDrawsCallback, &list, 0):
 * the callback copies the GUID (zeros if NULL) and the description; the
 * first driver whose description contains "Primary" is chosen (else the
 * first). We report one: NULL GUID, "Primary Display Driver", "display".
 * DirectDrawCreateEx(&guid (a zero GUID), &DD7, IID_IDirectDraw7, NULL).
 *
 * IDirectDraw7 calls (vtable offset): GetCaps 0x2c (HAL and HEL DDCAPS,
 * dwSize 0x17c): needs dwCaps2 & DDCAPS2_CANRENDERWINDOWED (else "Fullscreen
 * only", windowed fails), logs DDCAPS_CANBLTSYSMEM, DDCAPS2_NOPAGELOCKREQUIRED,
 * dwVidMemTotal/Free; GetDeviceIdentifier 0x6c (DDDEVICEIDENTIFIER2, flags 0):
 * dwVendorId/dwDeviceId pick per-vendor hacks (3dfx 0x121a clamps the mode,
 * NVidia 0x10de changes texture counts, Intel 0x8086 forces AGP textures), so
 * we report vendor 0 ("Generic 3D accelerator"); EnumDisplayModes 0x20
 * (flags 0, DDSD_CAPS + DDSCAPS_3DDEVICE filter, callback appends every
 * DDSURFACEDESC2); QueryInterface(IID_IDirect3D7) 0x00; SetCooperativeLevel
 * 0x50: fullscreen (hWnd, FULLSCREEN|ALLOWREBOOT|EXCLUSIVE|FPUSETUP = 0x813),
 * windowed (NULL, NORMAL|FPUSETUP = 0x808); fullscreen: best match of
 * |w-X|+|h-Y|+|bpp-bits| among modes with 16/24/32 bits and DDPF_RGB, then
 * SetDisplayMode 0x54 (w, h, bpp, 0, 0); CreateSurface 0x18; CreateClipper
 * 0x10; TestCooperativeLevel 0x68 (every frame; on failure it sleeps while
 * DDERR_NOEXCLUSIVEMODE/EXCLUSIVEMODEALREADYSET and resets the mode);
 * UnSetRes: RestoreDisplayMode 0x4c, FlipToGDISurface 0x28,
 * SetCooperativeLevel(hWnd, DDSCL_NORMAL), Release 0x08.
 *
 * Surfaces it creates (DDSURFACEDESC2 flags / ddsCaps.dwCaps):
 *  - primary: fullscreen CAPS|BACKBUFFERCOUNT, PRIMARYSURFACE|3DDEVICE|FLIP|
 *    COMPLEX (0x2218), 1 back buffer (2 with UseTripleBuffering, retried
 *    with 1 on failure), then GetAttachedSurface 0x30 (DDSCAPS_BACKBUFFER);
 *    windowed: CAPS, PRIMARYSURFACE|3DDEVICE (0x2200), plus a back buffer
 *    CAPS|HEIGHT|WIDTH, OFFSCREENPLAIN|3DDEVICE (0x2040) of max(X,32) x
 *    max(Y,32), a clipper (SetHWnd 0x20, primary->SetClipper 0x70, Release).
 *  - z-buffer: EnumZBufferFormats(IID_IDirect3DHALDevice) keeps DDPF_ZBUFFER
 *    formats; it prefers 16 bits, then 24 and 32 when the colour depth is
 *    above 16 (or Use32BitZBuffer), fewest stencil bits; CreateSurface
 *    CAPS|HEIGHT|WIDTH|PIXELFORMAT (0x1007), ZBUFFER|VIDEOMEMORY (0x24000),
 *    back->AddAttachedSurface 0x0c.
 *  - textures: per texture pool size (w >= h, w/h <= 2, 4..256 pixels; pools
 *    for every format it recognised) one system-memory chain: 0x21007
 *    (+MIPMAPCOUNT), TEXTURE|SYSTEMMEMORY|COMPLEX|MIPMAP (0x401808), mip
 *    count min(log2 w, log2 h) (so no 1x1 level), levels collected with
 *    GetAttachedSurface(DDSCAPS_TEXTURE|DDSCAPS_MIPMAP) until it fails.
 *    CreateVideoTexture: same with TEXTURE|VIDEOMEMORY|COMPLEX|MIPMAP|
 *    LOCALVIDMEM (0x10405008; LOCALVIDMEM omitted with UseAGPTextures),
 *    dwCaps2 = DDSCAPS2_HINTDYNAMIC; GetSurfaceDesc 0x58 must report
 *    LOCALVIDMEM (or VIDEOMEMORY with AGP) or it logs "Video memory spill"
 *    and stops (leaking that surface); when CreateSurface fails it logs
 *    "Video memory fill is complete" and stops creating textures. At SetRes
 *    it preallocates, round robin over the pools, (28..141 depending on
 *    physical memory) x (1..3) textures per pool: our video memory budget
 *    (RL_VIDMEM_MB, default 128) is what bounds this, and GL storage is
 *    only allocated when a texture is first uploaded.
 *  - DrawVideoFrame (Theora): back->GetPixelFormat 0x54, an OFFSCREENPLAIN
 *    0x1007 surface of the frame size in that format, Lock(&rect, ...,
 *    WRITEONLY|DONOTWAIT), rows of w*4 bytes, Unlock 0x80, back->Blt 0x14
 *    (letterboxed dest rect, DDBLT_WAIT), Release. VideoIsBGR/VideoHasAlpha
 *    read the back buffer's masks/bit count.
 *
 * Texture formats: EnumTextureFormats 0x10; with >= 24-bit colour it looks
 * for DDPF_RGB|DDPF_ALPHAPIXELS 32-bit A=ff000000 R=ff0000 G=ff00 B=ff
 * ("8888"), otherwise (or if absent) 16-bit A=8000 R=7c00 G=3e0 B=1f
 * ("1555"). FourCC formats are only logged; this build never sets up its
 * DXT1 filler, so we report no FourCC formats and need no S3TC decoding.
 * P8 textures are expanded to 8888/1555 by D3DDrv itself (no palettes).
 *
 * Texture upload (UD3DRenderDevice::SetTexture): for each mip level, system
 * level Lock(NULL, &ddsd, WAIT|WRITEONLY|NOSYSLOCK = 0x821), fill through
 * lPitch, Unlock(NULL); single-mip textures: video->Blt(NULL, sys, NULL,
 * DDBLT_ASYNC, NULL) per level; mipmapped: device->Load 0xac(video, NULL,
 * sys, NULL, 0) copying the whole chain. Tall textures are stored
 * transposed in w >= h pools (it swaps u/v itself).
 *
 * IDirect3D7: EnumDevices 0x0c (copies each D3DDEVICEDESC7), CreateDevice
 * 0x10 (IID_IDirect3DHALDevice, back buffer), CreateVertexBuffer 0x14,
 * EnumZBufferFormats 0x18, Release.
 *
 * IDirect3DDevice7: SetViewport 0x34 {0, 0, X, Y, 0.0, 1.0} (asserts
 * success); GetCaps 0x0c; SetTransform 0x2c(PROJECTION, _33 = 1.0000305,
 * _34 = 1, _43 = -1.0000305, _44 = 0: W-friendly, so table fog is W-based);
 * EnumTextureFormats; SetRenderState 0x50; SetTextureStageState 0x94;
 * BeginScene 0x14 / EndScene 0x18; Clear 0x28; DrawPrimitiveVB 0x7c;
 * SetTexture 0x8c (Flush sets NULL on stages < wMaxSimultaneousTextures);
 * Load 0xac; Release. Nothing else (no DrawPrimitive, no XYZ vertices, no
 * lighting, no stencil, no state blocks).
 * Caps it reads (TriCaps): TextureFilterCaps & 0x3c (mipmapping) / 0x20
 * (trilinear); ShadeCaps & SPECULARGOURAUDRGB (else no specular "vertex
 * fog"); TextureOpCaps & BLENDDIFFUSEALPHA; TextureCaps & ALPHAPALETTE,
 * SQUAREONLY (max aspect 1); RasterCaps & WBUFFER (then it sets ZENABLE =
 * D3DZB_USEW: we do not report it), MIPMAPLODBIAS, ZBIAS; dwMin/Max texture
 * sizes and aspect; wMaxTextureBlendStages / wMaxSimultaneousTextures (>= 2
 * for multitexture). DDCAPS2_PRIMARYGAMMA: QueryInterface on the primary
 * for IID_IDirectDrawGammaControl ("Brightness adjustment won't work"
 * otherwise); Flush calls SetGammaRamp 0x10(0, ramp[i] = 65535 *
 * (i/255)^(1/(2.5 * Brightness))). The ramp must be applied on screen.
 *
 * Render states (SetRes): SHADEMODE GOURAUD, TEXTUREPERSPECTIVE 1,
 * SPECULARENABLE 0, DITHERENABLE 1, CULLMODE NONE, ALPHAREF 0x7f, ALPHAFUNC
 * GREATER, ZBIAS 0, ZFUNC LESSEQUAL, FOGCOLOR 0, FOGTABLEMODE LINEAR,
 * FOGSTART 0.0, FOGEND 65535.0, CLIPPING 0, LIGHTING 0, EXTENTS 0.
 * SetBlending(PolyFlags): ALPHABLENDENABLE with SRCBLEND/DESTBLEND pairs
 * ZERO/SRCCOLOR, ONE/ONE, ZERO/ONE, ONE/INVSRCCOLOR, DESTCOLOR/SRCCOLOR,
 * ONE/INVSRCALPHA, SRCALPHA/INVSRCALPHA; ZWRITEENABLE; ALPHATESTENABLE;
 * stage 0 MAG/MINFILTER POINT or LINEAR; SPECULARENABLE; stage 1 COLOROP
 * MODULATE/DISABLE with ALPHAOP SELECTARG2/DISABLE. Others: ZFUNC EQUAL /
 * ALWAYS (EndFlash) / LESSEQUAL; ZBIAS 15 (decals); ALPHAREF 0 in DrawTile;
 * MIPMAPLODBIAS (render state and TSS, "LodBias" command); FOGENABLE with
 * FOGCOLOR, FOGTABLEMODE LINEAR, FOGSTART/FOGEND (world units: W fog) in
 * PreDrawGouraud.
 * Texture stage states (InitTextureStageState): stage 0 MIPMAPLODBIAS -0.5,
 * ADDRESS WRAP, COLORARG1 TEXTURE, COLORARG2 DIFFUSE, COLOROP MODULATE,
 * ALPHAARG1 TEXTURE, ALPHAARG2 DIFFUSE, ALPHAOP MODULATE, MAG/MINFILTER
 * LINEAR, MIPFILTER NONE/POINT/LINEAR, TEXCOORDINDEX 0; stage 1 the same
 * with ARG2 CURRENT, ops DISABLE, TEXCOORDINDEX 1. Draw paths use stage 0
 * COLOROP DISABLE / SELECTARG1 / BLENDDIFFUSEALPHA, ALPHAOP SELECTARG2 /
 * MODULATE; SetTexture sets MIPFILTER per texture (NONE for 1 mip).
 *
 * Vertices: two system-memory vertex buffers, caps D3DVBCAPS_DONOTCLIP |
 * WRITEONLY | SYSTEMMEMORY (0x10801; video memory with UseVideoMemoryVB):
 * FVF 0x1c4 (XYZRHW|DIFFUSE|SPECULAR|TEX1, 32 bytes) x 1128 and FVF 0x244
 * (XYZRHW|DIFFUSE|TEX2, 36 bytes) x 1536. Lock 0x0c(WRITEONLY|NOSYSLOCK|
 * NOOVERWRITE 0x1820, or |DISCARDCONTENTS 0x2820 on wrap, &ptr, NULL): it
 * writes at its own running offset; Unlock 0x10; DrawPrimitiveVB(TRIANGLEFAN
 * for polygons/tiles, TRIANGLELIST for buffered actor triangles, LINESTRIP
 * for 2D lines/points, start, count, 0). Screen coordinates already have
 * -0.5 applied (D3D pixel centres are on integers), rhw = 1/Z, sz =
 * 1.0000305 * (1 - 1/Z), D3DCOLOR diffuse/specular (B,G,R,A bytes).
 *
 * Frames: UD3DRenderDevice::Lock: TestCooperativeLevel, Clear(0, NULL,
 * ZBUFFER (|TARGET if LOCKR_ClearScreen), colour, 1.0, 0), BeginScene;
 * Unlock(Blit): EndScene, fullscreen primary->Flip 0x2c(NULL, WAIT
 * (|NOVSYNC unless UseVSync)), windowed ClientToScreen + primary->Blt(
 * client rect in screen coords, back, {0,0,X,Y}, DDBLT_WAIT, NULL). ClearZ:
 * Clear(0, NULL, ZBUFFER, 0, 1.0, 0). Hit testing (PushHit/PopHit): back
 * buffer Lock(NULL, &ddsd, 0, 0) inside the scene, reads/saves up to 8x8
 * pixels at the hit position (16/24/32 bpp), writes 0xfe0d markers, Unlock;
 * later reads them back. DDERR_SURFACELOST is tolerated. ReadPixels
 * (screenshots): primary Lock(NULL or the client rect in screen coords,
 * WAIT|READONLY), decodes with the masks (applying the gamma ramp itself).
 *
 * Lifetime quirks: windowed SetRes releases its clipper right after
 * SetClipper and UnSetRes releases it again before the primary, so a
 * clipper stays alive while a surface holds it, whatever its count; the
 * device, z-buffer attachment and SetTexture hold references as in DX7.
 *
 * ==== Implementation ====
 * One HAL device rendering into a GLES2 framebuffer object per render
 * target (colour texture in the back buffer's format + depth renderbuffer
 * from the attached z-buffer, 24-bit storage even for 16-bit z-buffers
 * since GLES2 cannot do the W-buffering D3DDrv uses with 16-bit depth).
 * Flip, or Blt to the primary, draws that texture letterboxed to the
 * window through rl_video_gl_begin/_swap, applying the gamma ramp through
 * a lookup texture. Locks on render targets read back with glReadPixels
 * (rows flipped) and write changed pixels back on Unlock. Textures are GL
 * textures filled from system-memory surfaces by Load/Blt, with storage
 * allocated at the first upload (the preallocated pool costs nothing until
 * used); the 1x1.. levels D3DDrv's chains lack are box-filtered. The
 * fixed-function pipeline is generated GLSL (src/d3d7_draw.c), with draws
 * batched until a state change (in game about 15 D3D draws per GL draw
 * call). RL_LOG=debug logs per-frame draw, upload and memory statistics.
 * Files: ddraw.c (this: exports,
 * IDirectDraw7/IDirectDraw, clipper), ddraw_surface.c (surfaces, gamma
 * control), ddraw_format.c (pixel formats), ddraw_gl.c (GL layer),
 * d3d7.c (IDirect3D7, vertex buffers), d3d7_device.c (IDirect3DDevice7),
 * d3d7_draw.c (batching, shaders, Clear).
 *
 * Environment: RL_VIDMEM_MB (video memory reported and budgeted for
 * textures and render targets, default 128). */
#include "ddraw_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const IDirectDraw7Vtbl dd7_vtbl;
static const IDirectDrawVtbl dd1_vtbl;
static const IDirectDrawClipperVtbl clipper_vtbl;

/* ==================================================================== */
/* Helpers                                                               */
/* ==================================================================== */

int dd_guid_eq(const GUID *a, const GUID *b)
{
    return a && b && !memcmp(a, b, sizeof(GUID));
}

const char *dd_debugstr_guid(const GUID *g)
{
    static char buf[4][40];
    static int n;
    char *s = buf[n++ & 3];
    if (!g)
        return "(null)";
    snprintf(s, 40, "{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", (unsigned)g->Data1,
             g->Data2, g->Data3, g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4],
             g->Data4[5], g->Data4[6], g->Data4[7]);
    return s;
}

static dd_object *dd_from7(IDirectDraw7 *iface) { return DD_IMPL(dd_object, iface7, iface); }
static dd_object *dd_from1(IDirectDraw *iface) { return DD_IMPL(dd_object, iface1, iface); }

void dd_ref(dd_object *dd)
{
    __atomic_add_fetch(&dd->ref, 1, __ATOMIC_SEQ_CST);
}

void dd_unref(dd_object *dd)
{
    LONG r = __atomic_sub_fetch(&dd->ref, 1, __ATOMIC_SEQ_CST);
    if (r == 0) {
        TRACE("ddraw: destroying DirectDraw object %p", (void *)dd);
        free(dd);
    }
}

int dd_vidmem_alloc(dd_object *dd, uint64_t bytes)
{
    if (dd->vidmem_used + bytes > dd->vidmem_total)
        return 0;
    dd->vidmem_used += bytes;
    return 1;
}

void dd_vidmem_free(dd_object *dd, uint64_t bytes)
{
    dd->vidmem_used = bytes > dd->vidmem_used ? 0 : dd->vidmem_used - bytes;
}

/* ==================================================================== */
/* Display modes                                                         */
/* ==================================================================== */

#define DD_MAX_MODES 16

static int dd_modes(struct dd_mode *out)
{
    static const int sizes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 } };
    int hw = 640, hh = 480, n = 0;
    if (ddgl_init() == 0)
        rl_video_size(&hw, &hh);
    int list[4][2], ns = 0;
    list[ns][0] = hw;
    list[ns++][1] = hh;
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        int dup = 0;
        for (int j = 0; j < ns; j++)
            dup |= list[j][0] == sizes[i][0] && list[j][1] == sizes[i][1];
        if (!dup) {
            list[ns][0] = sizes[i][0];
            list[ns++][1] = sizes[i][1];
        }
    }
    /* Sorted by size, then depth, as drivers usually report them. */
    for (int i = 0; i < ns; i++)
        for (int j = i + 1; j < ns; j++)
            if (list[j][0] * 4096 + list[j][1] < list[i][0] * 4096 + list[i][1]) {
                int t0 = list[i][0], t1 = list[i][1];
                list[i][0] = list[j][0];
                list[i][1] = list[j][1];
                list[j][0] = t0;
                list[j][1] = t1;
            }
    for (int i = 0; i < ns; i++) {
        static const int bpps[] = { 16, 32 };
        for (int b = 0; b < 2; b++) {
            out[n].w = list[i][0];
            out[n].h = list[i][1];
            out[n++].bpp = bpps[b];
        }
    }
    return n;
}

static void dd_desktop_mode(struct dd_mode *m)
{
    int w = 640, h = 480;
    if (ddgl_init() == 0)
        rl_video_size(&w, &h);
    m->w = w;
    m->h = h;
    m->bpp = 32;
}

static void dd_mode_desc(const struct dd_mode *m, DDSURFACEDESC2 *d)
{
    memset(d, 0, sizeof *d);
    d->dwSize = sizeof *d;
    d->dwFlags = DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d->dwWidth = m->w;
    d->dwHeight = m->h;
    d->lPitch = m->w * (m->bpp / 8);
    d->dwRefreshRate = 60;
    dd_pf_from_fmt(m->bpp == 16 ? DDFMT_RGB565 : DDFMT_XRGB8888, &d->ddpfPixelFormat);
}

static int dd_mode_matches(const struct dd_mode *m, const DDSURFACEDESC2 *filter)
{
    if (!filter)
        return 1;
    if ((filter->dwFlags & DDSD_WIDTH) && filter->dwWidth != (DWORD)m->w)
        return 0;
    if ((filter->dwFlags & DDSD_HEIGHT) && filter->dwHeight != (DWORD)m->h)
        return 0;
    if ((filter->dwFlags & DDSD_PIXELFORMAT) && filter->ddpfPixelFormat.dwRGBBitCount &&
        filter->ddpfPixelFormat.dwRGBBitCount != (DWORD)m->bpp)
        return 0;
    if ((filter->dwFlags & DDSD_REFRESHRATE) && filter->dwRefreshRate && filter->dwRefreshRate != 60)
        return 0;
    return 1;
}

/* ==================================================================== */
/* Caps                                                                  */
/* ==================================================================== */

void dd_get_caps(DDCAPS *c, int hel)
{
    memset(c, 0, sizeof *c);
    c->dwSize = sizeof *c;
    c->dwCaps = DDCAPS_BLT | DDCAPS_BLTSTRETCH | DDCAPS_BLTCOLORFILL | DDCAPS_GDI |
                DDCAPS_CANBLTSYSMEM | DDCAPS_COLORKEY;
    c->dwCaps2 = DDCAPS2_CANRENDERWINDOWED | DDCAPS2_WIDESURFACES | DDCAPS2_NOPAGELOCKREQUIRED |
                 DDCAPS2_FLIPNOVSYNC;
    if (!hel) {
        c->dwCaps |= DDCAPS_3D | DDCAPS_BLTDEPTHFILL | DDCAPS_ZBLTS;
        c->dwCaps2 |= DDCAPS2_PRIMARYGAMMA;
        c->dwZBufferBitDepths = DDBD_16 | (ddgl_caps.depth24 ? DDBD_24 : 0);
    }
    c->ddsCaps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER |
                        DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY |
                        DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY |
                        DDSCAPS_ZBUFFER | DDSCAPS_MIPMAP | DDSCAPS_LOCALVIDMEM;
    c->ddsOldCaps.dwCaps = c->ddsCaps.dwCaps;
}

static HRESULT dd_fill_caps(DDCAPS *dst, int hel, dd_object *dd)
{
    if (!dst)
        return DD_OK;
    /* DDCAPS grew over the versions: 316 bytes in DirectX 3, 380 since 5. */
    if (dst->dwSize != sizeof(DDCAPS) && dst->dwSize != 316)
        return DDERR_INVALIDPARAMS;
    DDCAPS c;
    dd_get_caps(&c, hel);
    if (!hel && dd) {
        c.dwVidMemTotal = (DWORD)dd->vidmem_total;
        c.dwVidMemFree = (DWORD)(dd->vidmem_total - dd->vidmem_used);
    }
    DWORD size = dst->dwSize;
    memcpy(dst, &c, size);
    dst->dwSize = size;
    return DD_OK;
}

/* ==================================================================== */
/* IDirectDraw7                                                          */
/* ==================================================================== */

static HRESULT WINAPI dd7_QueryInterface(IDirectDraw7 *iface, REFIID riid, void **out)
{
    dd_object *dd = dd_from7(iface);
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (dd_guid_eq(riid, &IID_IUnknown) || dd_guid_eq(riid, &IID_IDirectDraw7))
        *out = &dd->iface7;
    else if (dd_guid_eq(riid, &IID_IDirectDraw))
        *out = &dd->iface1;
    else if (dd_guid_eq(riid, &IID_IDirect3D7))
        *out = &dd->d3d7;
    if (*out) {
        dd_ref(dd);
        return S_OK;
    }
    /* IDirectDraw2/4 and Direct3D 1-3 are deliberately absent: WinDrv then
     * falls back to its non-DirectDraw paths (see the spec above). */
    if (dd_guid_eq(riid, &IID_IDirectDraw2) || dd_guid_eq(riid, &IID_IDirectDraw4))
        TRACE("ddraw: QueryInterface %s refused (DirectDraw 2/4)", dd_debugstr_guid(riid));
    else
        WARN("ddraw: QueryInterface %s: not supported", dd_debugstr_guid(riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI dd7_AddRef(IDirectDraw7 *iface)
{
    dd_object *dd = dd_from7(iface);
    return __atomic_add_fetch(&dd->ref, 1, __ATOMIC_SEQ_CST);
}

static ULONG WINAPI dd7_Release(IDirectDraw7 *iface)
{
    dd_object *dd = dd_from7(iface);
    LONG r = dd->ref - 1;
    dd_unref(dd);
    return r;
}

static HRESULT WINAPI dd7_Compact(IDirectDraw7 *iface)
{
    return DD_OK;
}

static HRESULT WINAPI dd7_CreateClipper(IDirectDraw7 *iface, DWORD flags, IDirectDrawClipper **out,
                                        IUnknown *outer)
{
    if (!out)
        return DDERR_INVALIDPARAMS;
    if (outer)
        return CLASS_E_NOAGGREGATION_DD;
    dd_clipper *c = calloc(1, sizeof *c);
    if (!c)
        return DDERR_OUTOFMEMORY;
    c->iface.lpVtbl = &clipper_vtbl;
    c->ref = 1;
    *out = &c->iface;
    return DD_OK;
}

static HRESULT WINAPI dd7_CreatePalette(IDirectDraw7 *iface, DWORD flags, PALETTEENTRY *entries,
                                        void **out, IUnknown *outer)
{
    FIXME("ddraw: IDirectDraw7::CreatePalette(0x%x): palettes not implemented", (unsigned)flags);
    if (out)
        *out = NULL;
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dd7_CreateSurface(IDirectDraw7 *iface, DDSURFACEDESC2 *desc,
                                        IDirectDrawSurface7 **out, IUnknown *outer)
{
    dd_object *dd = dd_from7(iface);
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    if (!desc || desc->dwSize != sizeof *desc)
        return DDERR_INVALIDPARAMS;
    if (outer)
        return CLASS_E_NOAGGREGATION_DD;
    dd_surface *s;
    HRESULT hr = dd_surface_create(dd, desc, &s);
    if (FAILED(hr))
        return hr;
    *out = &s->iface;
    return DD_OK;
}

static HRESULT WINAPI dd7_DuplicateSurface(IDirectDraw7 *iface, IDirectDrawSurface7 *src,
                                           IDirectDrawSurface7 **out)
{
    FIXME("ddraw: IDirectDraw7::DuplicateSurface not implemented");
    if (out)
        *out = NULL;
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dd7_EnumDisplayModes(IDirectDraw7 *iface, DWORD flags, DDSURFACEDESC2 *filter,
                                           void *ctx, LPDDENUMMODESCALLBACK2 cb)
{
    if (!cb)
        return DDERR_INVALIDPARAMS;
    struct dd_mode modes[DD_MAX_MODES];
    int n = dd_modes(modes);
    for (int i = 0; i < n; i++) {
        if (!dd_mode_matches(&modes[i], filter))
            continue;
        DDSURFACEDESC2 d;
        dd_mode_desc(&modes[i], &d);
        if (cb(&d, ctx) == DDENUMRET_CANCEL)
            break;
    }
    return DD_OK;
}

static HRESULT WINAPI dd7_EnumSurfaces(IDirectDraw7 *iface, DWORD flags, DDSURFACEDESC2 *desc, void *ctx,
                                       LPDDENUMSURFACESCALLBACK7 cb)
{
    FIXME("ddraw: IDirectDraw7::EnumSurfaces(0x%x) not implemented", (unsigned)flags);
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dd7_FlipToGDISurface(IDirectDraw7 *iface)
{
    return DD_OK;
}

static HRESULT WINAPI dd7_GetCaps(IDirectDraw7 *iface, DDCAPS *hal, DDCAPS *hel)
{
    dd_object *dd = dd_from7(iface);
    if (!hal && !hel)
        return DDERR_INVALIDPARAMS;
    HRESULT hr = dd_fill_caps(hal, 0, dd);
    if (SUCCEEDED(hr))
        hr = dd_fill_caps(hel, 1, dd);
    return hr;
}

static HRESULT WINAPI dd7_GetDisplayMode(IDirectDraw7 *iface, DDSURFACEDESC2 *desc)
{
    dd_object *dd = dd_from7(iface);
    if (!desc || desc->dwSize != sizeof *desc)
        return DDERR_INVALIDPARAMS;
    dd_mode_desc(&dd->mode, desc);
    return DD_OK;
}

static HRESULT WINAPI dd7_GetFourCCCodes(IDirectDraw7 *iface, DWORD *count, DWORD *codes)
{
    if (!count)
        return DDERR_INVALIDPARAMS;
    *count = 0;
    return DD_OK;
}

static HRESULT WINAPI dd7_GetGDISurface(IDirectDraw7 *iface, IDirectDrawSurface7 **out)
{
    dd_object *dd = dd_from7(iface);
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    if (!dd->primary)
        return DDERR_NOTFOUND;
    *out = &dd->primary->iface;
    dd->primary->iface.lpVtbl->AddRef(*out);
    return DD_OK;
}

static HRESULT WINAPI dd7_GetMonitorFrequency(IDirectDraw7 *iface, DWORD *freq)
{
    if (!freq)
        return DDERR_INVALIDPARAMS;
    *freq = 60;
    return DD_OK;
}

static HRESULT WINAPI dd7_GetScanLine(IDirectDraw7 *iface, DWORD *line)
{
    if (!line)
        return DDERR_INVALIDPARAMS;
    static DWORD fake;
    fake = (fake + 1) % 480;
    *line = fake;
    return DD_OK;
}

static HRESULT WINAPI dd7_GetVerticalBlankStatus(IDirectDraw7 *iface, BOOL *status)
{
    if (!status)
        return DDERR_INVALIDPARAMS;
    *status = TRUE;
    return DD_OK;
}

static HRESULT WINAPI dd7_Initialize(IDirectDraw7 *iface, GUID *guid)
{
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT WINAPI dd7_RestoreDisplayMode(IDirectDraw7 *iface)
{
    dd_object *dd = dd_from7(iface);
    dd_desktop_mode(&dd->mode);
    dd->mode_set = 0;
    return DD_OK;
}

static HRESULT WINAPI dd7_SetCooperativeLevel(IDirectDraw7 *iface, HWND hwnd, DWORD flags)
{
    dd_object *dd = dd_from7(iface);
    TRACE("ddraw: SetCooperativeLevel(%p, 0x%x)", hwnd, (unsigned)flags);
    int exclusive = (flags & DDSCL_EXCLUSIVE) != 0;
    if (exclusive != ((flags & DDSCL_FULLSCREEN) != 0))
        return DDERR_INVALIDPARAMS;
    if (exclusive && (flags & DDSCL_NORMAL))
        return DDERR_INVALIDPARAMS;
    if (exclusive && !hwnd)
        return DDERR_INVALIDPARAMS;
    if (hwnd)
        dd->hwnd = hwnd;
    dd->coop = flags;
    return DD_OK;
}

static HRESULT WINAPI dd7_SetDisplayMode(IDirectDraw7 *iface, DWORD w, DWORD h, DWORD bpp, DWORD refresh,
                                         DWORD flags)
{
    dd_object *dd = dd_from7(iface);
    INFO("ddraw: SetDisplayMode %ux%ux%u", (unsigned)w, (unsigned)h, (unsigned)bpp);
    if (!w || !h || w > 16384 || h > 16384)
        return DDERR_INVALIDMODE;
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        return DDERR_INVALIDMODE;
    if (bpp == 8 || bpp == 24)
        FIXME("ddraw: %u-bit display modes are treated as 32-bit", (unsigned)bpp);
    dd->mode.w = (int)w;
    dd->mode.h = (int)h;
    dd->mode.bpp = bpp == 16 ? 16 : 32;
    dd->mode_set = 1;
    return DD_OK;
}

static HRESULT WINAPI dd7_WaitForVerticalBlank(IDirectDraw7 *iface, DWORD flags, HANDLE event)
{
    return DD_OK;
}

static HRESULT WINAPI dd7_GetAvailableVidMem(IDirectDraw7 *iface, DDSCAPS2 *caps, DWORD *total, DWORD *freemem)
{
    dd_object *dd = dd_from7(iface);
    if (!total && !freemem)
        return DDERR_INVALIDPARAMS;
    if (caps && (caps->dwCaps & DDSCAPS_NONLOCALVIDMEM)) {
        if (total)
            *total = 0;
        if (freemem)
            *freemem = 0;
        return DD_OK;
    }
    if (total)
        *total = (DWORD)dd->vidmem_total;
    if (freemem)
        *freemem = (DWORD)(dd->vidmem_total - dd->vidmem_used);
    return DD_OK;
}

static HRESULT WINAPI dd7_GetSurfaceFromDC(IDirectDraw7 *iface, HDC dc, IDirectDrawSurface7 **out)
{
    FIXME("ddraw: IDirectDraw7::GetSurfaceFromDC not implemented");
    if (out)
        *out = NULL;
    return DDERR_NOTFOUND;
}

static HRESULT WINAPI dd7_RestoreAllSurfaces(IDirectDraw7 *iface)
{
    return DD_OK;
}

static HRESULT WINAPI dd7_TestCooperativeLevel(IDirectDraw7 *iface)
{
    return DD_OK;
}

static HRESULT WINAPI dd7_GetDeviceIdentifier(IDirectDraw7 *iface, DDDEVICEIDENTIFIER2 *id, DWORD flags)
{
    if (!id)
        return DDERR_INVALIDPARAMS;
    memset(id, 0, sizeof *id);
    snprintf(id->szDriver, sizeof id->szDriver, "runeloader.drv");
    const char *renderer = NULL;
    if (ddgl_init() == 0)
        renderer = (const char *)ddgl.glGetString(GL_RENDERER);
    snprintf(id->szDescription, sizeof id->szDescription, "runeloader GLES2 (%s)",
             renderer ? renderer : "no GL");
    /* wProduct.wVersion.wSubVersion.wBuild = 4.13.1.0 */
    id->liDriverVersion.HighPart = (4 << 16) | 13;
    id->liDriverVersion.LowPart = (1 << 16) | 0;
    /* Vendor 0: D3DDrv applies no vendor-specific workarounds. */
    id->dwVendorId = 0;
    id->dwDeviceId = 0;
    return DD_OK;
}

static HRESULT WINAPI dd7_StartModeTest(IDirectDraw7 *iface, SIZE *modes, DWORD count, DWORD flags)
{
    FIXME("ddraw: IDirectDraw7::StartModeTest not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dd7_EvaluateMode(IDirectDraw7 *iface, DWORD flags, DWORD *timeout)
{
    FIXME("ddraw: IDirectDraw7::EvaluateMode not implemented");
    return DDERR_UNSUPPORTED;
}

static const IDirectDraw7Vtbl dd7_vtbl = {
    dd7_QueryInterface, dd7_AddRef, dd7_Release, dd7_Compact, dd7_CreateClipper,
    dd7_CreatePalette, dd7_CreateSurface, dd7_DuplicateSurface, dd7_EnumDisplayModes,
    dd7_EnumSurfaces, dd7_FlipToGDISurface, dd7_GetCaps, dd7_GetDisplayMode, dd7_GetFourCCCodes,
    dd7_GetGDISurface, dd7_GetMonitorFrequency, dd7_GetScanLine, dd7_GetVerticalBlankStatus,
    dd7_Initialize, dd7_RestoreDisplayMode, dd7_SetCooperativeLevel, dd7_SetDisplayMode,
    dd7_WaitForVerticalBlank, dd7_GetAvailableVidMem, dd7_GetSurfaceFromDC,
    dd7_RestoreAllSurfaces, dd7_TestCooperativeLevel, dd7_GetDeviceIdentifier,
    dd7_StartModeTest, dd7_EvaluateMode,
};

/* ==================================================================== */
/* IDirectDraw (version 1)                                               */
/* ==================================================================== */

static HRESULT WINAPI dd1_QueryInterface(IDirectDraw *iface, REFIID riid, void **out)
{
    return dd7_QueryInterface(&dd_from1(iface)->iface7, riid, out);
}

static ULONG WINAPI dd1_AddRef(IDirectDraw *iface)
{
    return dd7_AddRef(&dd_from1(iface)->iface7);
}

static ULONG WINAPI dd1_Release(IDirectDraw *iface)
{
    return dd7_Release(&dd_from1(iface)->iface7);
}

static HRESULT WINAPI dd1_Compact(IDirectDraw *iface)
{
    return DD_OK;
}

static HRESULT WINAPI dd1_CreateClipper(IDirectDraw *iface, DWORD flags, IDirectDrawClipper **out, IUnknown *outer)
{
    return dd7_CreateClipper(&dd_from1(iface)->iface7, flags, out, outer);
}

static HRESULT WINAPI dd1_CreatePalette(IDirectDraw *iface, DWORD flags, PALETTEENTRY *entries, void **out,
                                        IUnknown *outer)
{
    return dd7_CreatePalette(&dd_from1(iface)->iface7, flags, entries, out, outer);
}

static HRESULT WINAPI dd1_CreateSurface(IDirectDraw *iface, DDSURFACEDESC *desc, void **out, IUnknown *outer)
{
    FIXME("ddraw: IDirectDraw::CreateSurface (version 1 surfaces) not implemented");
    if (out)
        *out = NULL;
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dd1_DuplicateSurface(IDirectDraw *iface, void *src, void **out)
{
    FIXME("ddraw: IDirectDraw::DuplicateSurface not implemented");
    if (out)
        *out = NULL;
    return DDERR_UNSUPPORTED;
}

struct dd1_enum_ctx { LPDDENUMMODESCALLBACK cb; void *ctx; };

static HRESULT WINAPI dd1_enum_thunk(DDSURFACEDESC2 *d2, void *p)
{
    struct dd1_enum_ctx *c = p;
    DDSURFACEDESC d;
    memset(&d, 0, sizeof d);
    memcpy(&d, d2, offsetof(DDSURFACEDESC, ddsCaps));
    d.dwSize = sizeof d;
    d.ddsCaps.dwCaps = d2->ddsCaps.dwCaps;
    return c->cb(&d, c->ctx);
}

static HRESULT WINAPI dd1_EnumDisplayModes(IDirectDraw *iface, DWORD flags, DDSURFACEDESC *filter, void *ctx,
                                           LPDDENUMMODESCALLBACK cb)
{
    if (!cb)
        return DDERR_INVALIDPARAMS;
    DDSURFACEDESC2 f2, *pf = NULL;
    if (filter) {
        memset(&f2, 0, sizeof f2);
        memcpy(&f2, filter, offsetof(DDSURFACEDESC, ddsCaps));
        f2.dwSize = sizeof f2;
        pf = &f2;
    }
    struct dd1_enum_ctx c = { cb, ctx };
    return dd7_EnumDisplayModes(&dd_from1(iface)->iface7, flags, pf, &c, dd1_enum_thunk);
}

static HRESULT WINAPI dd1_EnumSurfaces(IDirectDraw *iface, DWORD flags, DDSURFACEDESC *desc, void *ctx, void *cb)
{
    FIXME("ddraw: IDirectDraw::EnumSurfaces not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dd1_FlipToGDISurface(IDirectDraw *iface)
{
    return DD_OK;
}

static HRESULT WINAPI dd1_GetCaps(IDirectDraw *iface, DDCAPS *hal, DDCAPS *hel)
{
    return dd7_GetCaps(&dd_from1(iface)->iface7, hal, hel);
}

static HRESULT WINAPI dd1_GetDisplayMode(IDirectDraw *iface, DDSURFACEDESC *desc)
{
    if (!desc || desc->dwSize != sizeof *desc)
        return DDERR_INVALIDPARAMS;
    DDSURFACEDESC2 d2;
    dd_mode_desc(&dd_from1(iface)->mode, &d2);
    memcpy(desc, &d2, offsetof(DDSURFACEDESC, ddsCaps));
    desc->dwSize = sizeof *desc;
    desc->ddsCaps.dwCaps = 0;
    return DD_OK;
}

static HRESULT WINAPI dd1_GetFourCCCodes(IDirectDraw *iface, DWORD *count, DWORD *codes)
{
    return dd7_GetFourCCCodes(&dd_from1(iface)->iface7, count, codes);
}

static HRESULT WINAPI dd1_GetGDISurface(IDirectDraw *iface, void **out)
{
    FIXME("ddraw: IDirectDraw::GetGDISurface (version 1 surfaces) not implemented");
    if (out)
        *out = NULL;
    return DDERR_NOTFOUND;
}

static HRESULT WINAPI dd1_GetMonitorFrequency(IDirectDraw *iface, DWORD *freq)
{
    return dd7_GetMonitorFrequency(&dd_from1(iface)->iface7, freq);
}

static HRESULT WINAPI dd1_GetScanLine(IDirectDraw *iface, DWORD *line)
{
    return dd7_GetScanLine(&dd_from1(iface)->iface7, line);
}

static HRESULT WINAPI dd1_GetVerticalBlankStatus(IDirectDraw *iface, BOOL *status)
{
    return dd7_GetVerticalBlankStatus(&dd_from1(iface)->iface7, status);
}

static HRESULT WINAPI dd1_Initialize(IDirectDraw *iface, GUID *guid)
{
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT WINAPI dd1_RestoreDisplayMode(IDirectDraw *iface)
{
    return dd7_RestoreDisplayMode(&dd_from1(iface)->iface7);
}

static HRESULT WINAPI dd1_SetCooperativeLevel(IDirectDraw *iface, HWND hwnd, DWORD flags)
{
    return dd7_SetCooperativeLevel(&dd_from1(iface)->iface7, hwnd, flags);
}

static HRESULT WINAPI dd1_SetDisplayMode(IDirectDraw *iface, DWORD w, DWORD h, DWORD bpp)
{
    return dd7_SetDisplayMode(&dd_from1(iface)->iface7, w, h, bpp, 0, 0);
}

static HRESULT WINAPI dd1_WaitForVerticalBlank(IDirectDraw *iface, DWORD flags, HANDLE event)
{
    return DD_OK;
}

static const IDirectDrawVtbl dd1_vtbl = {
    dd1_QueryInterface, dd1_AddRef, dd1_Release, dd1_Compact, dd1_CreateClipper, dd1_CreatePalette,
    dd1_CreateSurface, dd1_DuplicateSurface, dd1_EnumDisplayModes, dd1_EnumSurfaces,
    dd1_FlipToGDISurface, dd1_GetCaps, dd1_GetDisplayMode, dd1_GetFourCCCodes, dd1_GetGDISurface,
    dd1_GetMonitorFrequency, dd1_GetScanLine, dd1_GetVerticalBlankStatus, dd1_Initialize,
    dd1_RestoreDisplayMode, dd1_SetCooperativeLevel, dd1_SetDisplayMode, dd1_WaitForVerticalBlank,
};

/* ==================================================================== */
/* IDirectDrawClipper                                                    */
/* ==================================================================== */

static dd_clipper *clipper_from(IDirectDrawClipper *iface) { return DD_IMPL(dd_clipper, iface, iface); }

static HRESULT WINAPI clipper_QueryInterface(IDirectDrawClipper *iface, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (dd_guid_eq(riid, &IID_IUnknown) || dd_guid_eq(riid, &IID_IDirectDrawClipper)) {
        *out = iface;
        iface->lpVtbl->AddRef(iface);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI clipper_AddRef(IDirectDrawClipper *iface)
{
    return (ULONG)++clipper_from(iface)->ref;
}

static ULONG WINAPI clipper_Release(IDirectDrawClipper *iface)
{
    dd_clipper *c = clipper_from(iface);
    if (c->ref <= 0) {
        TRACE("ddraw: Release of a clipper with no references (still set on a surface)");
        return 0;
    }
    LONG r = --c->ref;
    if (!r && !c->attached)
        free(c);
    return (ULONG)r;
}

static dd_clipper *our_clipper(IDirectDrawClipper *iface)
{
    return iface && iface->lpVtbl == &clipper_vtbl ? clipper_from(iface) : NULL;
}

void dd_clipper_attach(IDirectDrawClipper *iface)
{
    dd_clipper *c = our_clipper(iface);
    if (c)
        c->attached++;
}

void dd_clipper_detach(IDirectDrawClipper *iface)
{
    dd_clipper *c = our_clipper(iface);
    if (c && --c->attached <= 0 && c->ref <= 0)
        free(c);
}

HWND dd_clipper_hwnd(IDirectDrawClipper *iface)
{
    dd_clipper *c = our_clipper(iface);
    return c ? c->hwnd : NULL;
}

static HRESULT WINAPI clipper_GetClipList(IDirectDrawClipper *iface, RECT *rect, void *rgn, DWORD *size)
{
    FIXME("ddraw: IDirectDrawClipper::GetClipList not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI clipper_GetHWnd(IDirectDrawClipper *iface, HWND *hwnd)
{
    if (!hwnd)
        return DDERR_INVALIDPARAMS;
    *hwnd = clipper_from(iface)->hwnd;
    return DD_OK;
}

static HRESULT WINAPI clipper_Initialize(IDirectDrawClipper *iface, IDirectDraw *dd, DWORD flags)
{
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT WINAPI clipper_IsClipListChanged(IDirectDrawClipper *iface, BOOL *changed)
{
    if (!changed)
        return DDERR_INVALIDPARAMS;
    *changed = FALSE;
    return DD_OK;
}

static HRESULT WINAPI clipper_SetClipList(IDirectDrawClipper *iface, void *rgn, DWORD flags)
{
    FIXME("ddraw: IDirectDrawClipper::SetClipList ignored");
    return DD_OK;
}

static HRESULT WINAPI clipper_SetHWnd(IDirectDrawClipper *iface, DWORD flags, HWND hwnd)
{
    clipper_from(iface)->hwnd = hwnd;
    return DD_OK;
}

static const IDirectDrawClipperVtbl clipper_vtbl = {
    clipper_QueryInterface, clipper_AddRef, clipper_Release, clipper_GetClipList, clipper_GetHWnd,
    clipper_Initialize, clipper_IsClipListChanged, clipper_SetClipList, clipper_SetHWnd,
};

/* ==================================================================== */
/* Exports                                                               */
/* ==================================================================== */

#define DDERR_NODIRECTDRAWHW MAKE_DDHRESULT(563)

static dd_object *dd_new(void)
{
    dd_object *dd = calloc(1, sizeof *dd);
    if (!dd)
        return NULL;
    dd->iface7.lpVtbl = &dd7_vtbl;
    dd->iface1.lpVtbl = &dd1_vtbl;
    dd->d3d7.lpVtbl = &d3d7_vtbl;
    dd->ref = 1;
    dd_desktop_mode(&dd->mode);
    const char *env = getenv("RL_VIDMEM_MB");
    long mb = env && *env ? strtol(env, NULL, 10) : 128;
    if (mb < 8)
        mb = 8;
    if (mb > 2000)
        mb = 2000;
    dd->vidmem_total = (uint64_t)mb << 20;
    for (int i = 0; i < 256; i++)
        dd->gamma.red[i] = dd->gamma.green[i] = dd->gamma.blue[i] = (WORD)(i * 257);
    dd->gamma_identity = 1;
    return dd;
}

static HRESULT WINAPI ddraw_DirectDrawCreateEx(GUID *guid, void **out, REFIID iid, IUnknown *outer)
{
    TRACE("ddraw: DirectDrawCreateEx(%s, %s)", (uintptr_t)guid > 2 ? dd_debugstr_guid(guid) : "special",
          dd_debugstr_guid(iid));
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    if (!dd_guid_eq(iid, &IID_IDirectDraw7))
        return DDERR_INVALIDPARAMS;
    if (outer)
        return CLASS_E_NOAGGREGATION_DD;
    /* Without GLES2 the game is better off with its software renderer. */
    if (ddgl_init()) {
        ERR("ddraw: no GLES2 context; DirectDraw unavailable");
        return DDERR_NODIRECTDRAWHW;
    }
    dd_object *dd = dd_new();
    if (!dd)
        return DDERR_OUTOFMEMORY;
    *out = &dd->iface7;
    return DD_OK;
}
RL_EXPORT("ddraw.dll", "DirectDrawCreateEx", ddraw_DirectDrawCreateEx);

static HRESULT WINAPI ddraw_DirectDrawCreate(GUID *guid, IDirectDraw **out, IUnknown *outer)
{
    TRACE("ddraw: DirectDrawCreate");
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    if (outer)
        return CLASS_E_NOAGGREGATION_DD;
    if (ddgl_init()) {
        ERR("ddraw: no GLES2 context; DirectDraw unavailable");
        return DDERR_NODIRECTDRAWHW;
    }
    dd_object *dd = dd_new();
    if (!dd)
        return DDERR_OUTOFMEMORY;
    *out = &dd->iface1;
    return DD_OK;
}
RL_EXPORT("ddraw.dll", "DirectDrawCreate", ddraw_DirectDrawCreate);

static HRESULT WINAPI ddraw_DirectDrawCreateClipper(DWORD flags, IDirectDrawClipper **out, IUnknown *outer)
{
    return dd7_CreateClipper(NULL, flags, out, outer);
}
RL_EXPORT("ddraw.dll", "DirectDrawCreateClipper", ddraw_DirectDrawCreateClipper);

static char dd_desc_a[] = "Primary Display Driver";
static char dd_name_a[] = "display";

static HRESULT WINAPI ddraw_DirectDrawEnumerateExA(LPDDENUMCALLBACKEXA cb, void *ctx, DWORD flags)
{
    if (!cb)
        return DDERR_INVALIDPARAMS;
    cb(NULL, dd_desc_a, dd_name_a, ctx, NULL);
    return DD_OK;
}
RL_EXPORT("ddraw.dll", "DirectDrawEnumerateExA", ddraw_DirectDrawEnumerateExA);

static HRESULT WINAPI ddraw_DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, void *ctx)
{
    if (!cb)
        return DDERR_INVALIDPARAMS;
    cb(NULL, dd_desc_a, dd_name_a, ctx);
    return DD_OK;
}
RL_EXPORT("ddraw.dll", "DirectDrawEnumerateA", ddraw_DirectDrawEnumerateA);

static HRESULT WINAPI ddraw_DirectDrawEnumerateW(LPDDENUMCALLBACKW cb, void *ctx)
{
    static WCHAR desc[32], name[16];
    if (!cb)
        return DDERR_INVALIDPARAMS;
    rl_utf82w(dd_desc_a, desc, 32);
    rl_utf82w(dd_name_a, name, 16);
    cb(NULL, desc, name, ctx);
    return DD_OK;
}
RL_EXPORT("ddraw.dll", "DirectDrawEnumerateW", ddraw_DirectDrawEnumerateW);

typedef BOOL (WINAPI *LPDDENUMCALLBACKEXW)(GUID *, LPWSTR, LPWSTR, void *, HMONITOR);
static HRESULT WINAPI ddraw_DirectDrawEnumerateExW(LPDDENUMCALLBACKEXW cb, void *ctx, DWORD flags)
{
    static WCHAR desc[32], name[16];
    if (!cb)
        return DDERR_INVALIDPARAMS;
    rl_utf82w(dd_desc_a, desc, 32);
    rl_utf82w(dd_name_a, name, 16);
    cb(NULL, desc, name, ctx, NULL);
    return DD_OK;
}
RL_EXPORT("ddraw.dll", "DirectDrawEnumerateExW", ddraw_DirectDrawEnumerateExW);
