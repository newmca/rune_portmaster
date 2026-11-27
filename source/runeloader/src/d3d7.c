/* ddraw.dll Direct3D 7: IDirect3D7 (an interface of the DirectDraw object,
 * sharing its reference count, as in DirectX 7), the HAL device
 * description, and IDirect3DVertexBuffer7 (system memory). */
#include "ddraw_private.h"

#include <stdlib.h>
#include <string.h>

static dd_object *dd_from_d3d(IDirect3D7 *iface) { return DD_IMPL(dd_object, d3d7, iface); }

/* ==================================================================== */
/* Device description                                                    */
/* ==================================================================== */

void d3d7_fill_device_desc(D3DDEVICEDESC7 *d)
{
    memset(d, 0, sizeof *d);
    d->dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                   D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY |
                   D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX |
                   D3DDEVCAPS_CANRENDERAFTERFLIP | D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX |
                   D3DDEVCAPS_HWRASTERIZATION;
    D3DPRIMCAPS p;
    memset(&p, 0, sizeof p);
    p.dwSize = sizeof p;
    p.dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
    /* No D3DPRASTERCAPS_WBUFFER: D3DDrv would switch to W-buffering. WFOG
     * is what makes its world-unit fog distances meaningful. */
    p.dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL |
                     D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS |
                     D3DPRASTERCAPS_ZBIAS | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG;
    p.dwZCmpCaps = 0xff;
    p.dwSrcBlendCaps = 0x1fff;
    p.dwDestBlendCaps = 0x1fff;
    p.dwAlphaCmpCaps = 0xff;
    p.dwShadeCaps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARFLATRGB |
                    D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAFLATBLEND |
                    D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGFLAT | D3DPSHADECAPS_FOGGOURAUD;
    /* Power-of-two textures only (GLES2 mipmapping and wrapping need
     * them); D3DDrv's pools are all powers of two anyway. */
    p.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_POW2 | D3DPTEXTURECAPS_ALPHA |
                      D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE;
    p.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MIPNEAREST |
                            D3DPTFILTERCAPS_MIPLINEAR | D3DPTFILTERCAPS_LINEARMIPNEAREST |
                            D3DPTFILTERCAPS_LINEARMIPLINEAR | D3DPTFILTERCAPS_MINFPOINT |
                            D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR |
                            D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    p.dwTextureBlendCaps = 0xff;
    p.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                             D3DPTADDRESSCAPS_INDEPENDENTUV;
    d->dpcLineCaps = p;
    d->dpcTriCaps = p;
    d->dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
    d->dwDeviceZBufferBitDepth = DDBD_16 | (ddgl_caps.depth24 ? DDBD_24 : 0);
    d->dwMinTextureWidth = d->dwMinTextureHeight = 1;
    int max = ddgl_caps.max_tex > 2048 || ddgl_caps.max_tex <= 0 ? 2048 : ddgl_caps.max_tex;
    d->dwMaxTextureWidth = d->dwMaxTextureHeight = (DWORD)max;
    d->dwMaxTextureRepeat = 8192;
    d->dwMaxTextureAspectRatio = (DWORD)max;
    d->dwMaxAnisotropy = 1;
    d->dvGuardBandLeft = -8192.0f;
    d->dvGuardBandTop = -8192.0f;
    d->dvGuardBandRight = 8192.0f;
    d->dvGuardBandBottom = 8192.0f;
    d->dvExtentsAdjust = 0.0f;
    d->dwStencilCaps = 0;
    d->dwFVFCaps = D3D_MAX_TEXCOORDS;
    unsigned ops = 0;
    for (int op = D3DTOP_DISABLE; op <= D3DTOP_DOTPRODUCT3; op++)
        if (op != D3DTOP_PREMODULATE && op != D3DTOP_BUMPENVMAP && op != D3DTOP_BUMPENVMAPLUMINANCE)
            ops |= D3DTEXOPCAPS(op);
    d->dwTextureOpCaps = ops;
    d->wMaxTextureBlendStages = D3D_MAX_STAGES;
    d->wMaxSimultaneousTextures = D3D_MAX_STAGES;
    d->dwMaxActiveLights = 8;
    d->dvMaxVertexW = 1e10f;
    d->deviceGUID = IID_IDirect3DHALDevice;
    d->wMaxUserClipPlanes = 0;
    d->wMaxVertexBlendMatrices = 0;
    d->dwVertexProcessingCaps = 0;
}

int d3d_fvf_parse(DWORD fvf, struct d3d_fvf *f)
{
    memset(f, 0, sizeof *f);
    f->fvf = fvf;
    f->off_diffuse = f->off_specular = -1;
    int off = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
    case D3DFVF_XYZ:
        f->pos_type = D3DFVF_XYZ;
        off = 12;
        break;
    case D3DFVF_XYZRHW:
        f->pos_type = D3DFVF_XYZRHW;
        off = 16;
        break;
    default:
        if ((fvf & D3DFVF_POSITION_MASK) >= D3DFVF_XYZB1) {
            /* Blend weights are not used for drawing, only skipped. */
            f->pos_type = D3DFVF_XYZ;
            off = 12 + 4 * (int)(((fvf & D3DFVF_POSITION_MASK) - D3DFVF_XYZRHW) / 2);
            break;
        }
        return 0;
    }
    if (fvf & D3DFVF_NORMAL)
        off += 12;
    if (fvf & D3DFVF_RESERVED1)
        off += 4;
    if (fvf & D3DFVF_DIFFUSE) {
        f->off_diffuse = off;
        off += 4;
    }
    if (fvf & D3DFVF_SPECULAR) {
        f->off_specular = off;
        off += 4;
    }
    int ntex = (int)((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    if (ntex > 8)
        return 0;
    for (int i = 0; i < ntex; i++) {
        static const int dims[4] = { 2, 3, 4, 1 };
        int dim = dims[(fvf >> (16 + 2 * i)) & 3];
        if (i < D3D_MAX_TEXCOORDS) {
            f->off_tex[i] = off;
            f->dim_tex[i] = dim;
        }
        off += 4 * dim;
    }
    f->ntex = ntex < D3D_MAX_TEXCOORDS ? ntex : D3D_MAX_TEXCOORDS;
    f->stride = off;
    return 1;
}

/* ==================================================================== */
/* IDirect3D7                                                            */
/* ==================================================================== */

static HRESULT WINAPI d3d_QueryInterface(IDirect3D7 *iface, REFIID riid, void **out)
{
    return dd_from_d3d(iface)->iface7.lpVtbl->QueryInterface(&dd_from_d3d(iface)->iface7, riid, out);
}

static ULONG WINAPI d3d_AddRef(IDirect3D7 *iface)
{
    return dd_from_d3d(iface)->iface7.lpVtbl->AddRef(&dd_from_d3d(iface)->iface7);
}

static ULONG WINAPI d3d_Release(IDirect3D7 *iface)
{
    return dd_from_d3d(iface)->iface7.lpVtbl->Release(&dd_from_d3d(iface)->iface7);
}

static HRESULT WINAPI d3d_EnumDevices(IDirect3D7 *iface, LPD3DENUMDEVICESCALLBACK7 cb, void *ctx)
{
    static char desc[] = "Direct3D HAL", name[] = "Direct3D HAL";
    if (!cb)
        return DDERR_INVALIDPARAMS;
    D3DDEVICEDESC7 d;
    d3d7_fill_device_desc(&d);
    cb(desc, name, &d, ctx);
    return D3D_OK;
}

static HRESULT WINAPI d3d_CreateDevice(IDirect3D7 *iface, REFCLSID clsid, IDirectDrawSurface7 *target,
                                       IDirect3DDevice7 **out)
{
    dd_object *dd = dd_from_d3d(iface);
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    if (!dd_guid_eq(clsid, &IID_IDirect3DHALDevice) && !dd_guid_eq(clsid, &IID_IDirect3DTnLHalDevice) &&
        !dd_guid_eq(clsid, &IID_IDirect3DRGBDevice)) {
        WARN("ddraw: CreateDevice for unknown device %s", dd_debugstr_guid(clsid));
        return DDERR_INVALIDPARAMS;
    }
    dd_surface *rt = dd_surface_from_iface(target);
    if (!rt || !dd_surface_is_rt(rt)) {
        WARN("ddraw: CreateDevice: target is not a 3D render target");
        return DDERR_INVALIDCAPS;
    }
    d3d_device *dev;
    HRESULT hr = d3d_device_create(dd, rt, &dev);
    if (FAILED(hr))
        return hr;
    *out = &dev->iface;
    return D3D_OK;
}

static const IDirect3DVertexBuffer7Vtbl vb_vtbl;

static HRESULT WINAPI d3d_CreateVertexBuffer(IDirect3D7 *iface, D3DVERTEXBUFFERDESC *desc,
                                             IDirect3DVertexBuffer7 **out, DWORD flags)
{
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    if (!desc || desc->dwSize != sizeof *desc || !desc->dwNumVertices || desc->dwNumVertices > 0xfffff)
        return DDERR_INVALIDPARAMS;
    struct d3d_fvf f;
    if (!d3d_fvf_parse(desc->dwFVF, &f))
        return D3DERR_INVALIDVERTEXFORMAT;
    d3d_vb *vb = calloc(1, sizeof *vb);
    if (!vb)
        return DDERR_OUTOFMEMORY;
    vb->iface.lpVtbl = &vb_vtbl;
    vb->ref = 1;
    vb->desc = *desc;
    vb->desc.dwCaps &= ~D3DVBCAPS_OPTIMIZED;
    vb->fvf = f;
    vb->stride = f.stride;
    vb->data = calloc(desc->dwNumVertices, (size_t)f.stride);
    if (!vb->data) {
        free(vb);
        return DDERR_OUTOFMEMORY;
    }
    *out = &vb->iface;
    return D3D_OK;
}

static HRESULT WINAPI d3d_EnumZBufferFormats(IDirect3D7 *iface, REFCLSID clsid, LPD3DENUMPIXELFORMATSCALLBACK cb,
                                             void *ctx)
{
    if (!cb)
        return DDERR_INVALIDPARAMS;
    DDPIXELFORMAT pf;
    dd_pf_from_fmt(DDFMT_D16, &pf);
    if (cb(&pf, ctx) == D3DENUMRET_CANCEL)
        return D3D_OK;
    if (ddgl_caps.depth24) {
        dd_pf_from_fmt(DDFMT_D24, &pf);
        cb(&pf, ctx);
    }
    return D3D_OK;
}

static HRESULT WINAPI d3d_EvictManagedTextures(IDirect3D7 *iface)
{
    return D3D_OK;
}

const IDirect3D7Vtbl d3d7_vtbl = {
    d3d_QueryInterface, d3d_AddRef, d3d_Release, d3d_EnumDevices, d3d_CreateDevice,
    d3d_CreateVertexBuffer, d3d_EnumZBufferFormats, d3d_EvictManagedTextures,
};

/* ==================================================================== */
/* IDirect3DVertexBuffer7                                                */
/* ==================================================================== */

static d3d_vb *vb_impl(IDirect3DVertexBuffer7 *iface) { return DD_IMPL(d3d_vb, iface, iface); }

d3d_vb *d3d_vb_from_iface(IDirect3DVertexBuffer7 *iface)
{
    if (!iface || iface->lpVtbl != &vb_vtbl)
        return NULL;
    return vb_impl(iface);
}

static HRESULT WINAPI vb_QueryInterface(IDirect3DVertexBuffer7 *iface, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (dd_guid_eq(riid, &IID_IUnknown) || dd_guid_eq(riid, &IID_IDirect3DVertexBuffer7)) {
        *out = iface;
        vb_impl(iface)->ref++;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI vb_AddRef(IDirect3DVertexBuffer7 *iface)
{
    return (ULONG)++vb_impl(iface)->ref;
}

static ULONG WINAPI vb_Release(IDirect3DVertexBuffer7 *iface)
{
    d3d_vb *vb = vb_impl(iface);
    LONG r = --vb->ref;
    if (r <= 0) {
        free(vb->data);
        free(vb);
        return 0;
    }
    return (ULONG)r;
}

static HRESULT WINAPI vb_Lock(IDirect3DVertexBuffer7 *iface, DWORD flags, void **ptr, DWORD *size)
{
    d3d_vb *vb = vb_impl(iface);
    if (!ptr)
        return DDERR_INVALIDPARAMS;
    if (vb->desc.dwCaps & D3DVBCAPS_OPTIMIZED)
        return D3DERR_VERTEXBUFFEROPTIMIZED;
    /* Draws copy the vertices they use, so the memory can be handed out
     * again at once whatever the NOOVERWRITE/DISCARDCONTENTS flags say. */
    *ptr = vb->data;
    if (size)
        *size = vb->desc.dwNumVertices * (DWORD)vb->stride;
    vb->locked++;
    return D3D_OK;
}

static HRESULT WINAPI vb_Unlock(IDirect3DVertexBuffer7 *iface)
{
    d3d_vb *vb = vb_impl(iface);
    if (!vb->locked)
        return D3DERR_VERTEXBUFFERUNLOCKFAILED;
    vb->locked--;
    return D3D_OK;
}

static HRESULT WINAPI vb_ProcessVertices(IDirect3DVertexBuffer7 *iface, DWORD op, DWORD dst_index, DWORD count,
                                         IDirect3DVertexBuffer7 *src, DWORD src_index, IDirect3DDevice7 *dev,
                                         DWORD flags)
{
    FIXME("ddraw: IDirect3DVertexBuffer7::ProcessVertices not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI vb_GetVertexBufferDesc(IDirect3DVertexBuffer7 *iface, D3DVERTEXBUFFERDESC *desc)
{
    if (!desc || desc->dwSize != sizeof *desc)
        return DDERR_INVALIDPARAMS;
    *desc = vb_impl(iface)->desc;
    return D3D_OK;
}

static HRESULT WINAPI vb_Optimize(IDirect3DVertexBuffer7 *iface, IDirect3DDevice7 *dev, DWORD flags)
{
    vb_impl(iface)->desc.dwCaps |= D3DVBCAPS_OPTIMIZED;
    return D3D_OK;
}

static HRESULT WINAPI vb_ProcessVerticesStrided(IDirect3DVertexBuffer7 *iface, DWORD op, DWORD dst_index,
                                                DWORD fvf, D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD src_index,
                                                IDirect3DDevice7 *dev, DWORD flags)
{
    FIXME("ddraw: IDirect3DVertexBuffer7::ProcessVerticesStrided not implemented");
    return DDERR_UNSUPPORTED;
}

static const IDirect3DVertexBuffer7Vtbl vb_vtbl = {
    vb_QueryInterface, vb_AddRef, vb_Release, vb_Lock, vb_Unlock, vb_ProcessVertices,
    vb_GetVertexBufferDesc, vb_Optimize, vb_ProcessVerticesStrided,
};
