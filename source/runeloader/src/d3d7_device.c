/* ddraw.dll IDirect3DDevice7: render and texture stage state, transforms,
 * viewport, textures, scenes and the draw entry points (which hand the
 * vertices to the batching renderer in d3d7_draw.c). State setters flush
 * pending batched primitives when they change a value, so a batch always
 * matches the current state. */
#include "ddraw_private.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const IDirect3DDevice7Vtbl dev_vtbl;

static d3d_device *impl(IDirect3DDevice7 *iface) { return DD_IMPL(d3d_device, iface, iface); }

static DWORD f2dw(float f)
{
    DWORD d;
    memcpy(&d, &f, 4);
    return d;
}

static void identity(D3DMATRIX *m)
{
    memset(m, 0, sizeof *m);
    m->m[0][0] = m->m[1][1] = m->m[2][2] = m->m[3][3] = 1.0f;
}

static void set_defaults(d3d_device *dev)
{
    DWORD *rs = dev->rs;
    rs[D3DRENDERSTATE_ZENABLE] = dev->rt->zbuffer ? D3DZB_TRUE : D3DZB_FALSE;
    rs[D3DRENDERSTATE_FILLMODE] = D3DFILL_SOLID;
    rs[D3DRENDERSTATE_SHADEMODE] = D3DSHADE_GOURAUD;
    rs[D3DRENDERSTATE_LINEPATTERN] = 0;
    rs[D3DRENDERSTATE_ZWRITEENABLE] = TRUE;
    rs[D3DRENDERSTATE_ALPHATESTENABLE] = FALSE;
    rs[D3DRENDERSTATE_LASTPIXEL] = TRUE;
    rs[D3DRENDERSTATE_SRCBLEND] = D3DBLEND_ONE;
    rs[D3DRENDERSTATE_DESTBLEND] = D3DBLEND_ZERO;
    rs[D3DRENDERSTATE_CULLMODE] = D3DCULL_CCW;
    rs[D3DRENDERSTATE_ZFUNC] = D3DCMP_LESSEQUAL;
    rs[D3DRENDERSTATE_ALPHAREF] = 0;
    rs[D3DRENDERSTATE_ALPHAFUNC] = D3DCMP_ALWAYS;
    rs[D3DRENDERSTATE_DITHERENABLE] = FALSE;
    rs[D3DRENDERSTATE_ALPHABLENDENABLE] = FALSE;
    rs[D3DRENDERSTATE_FOGENABLE] = FALSE;
    rs[D3DRENDERSTATE_SPECULARENABLE] = FALSE;
    rs[D3DRENDERSTATE_FOGCOLOR] = 0;
    rs[D3DRENDERSTATE_FOGTABLEMODE] = D3DFOG_NONE;
    rs[D3DRENDERSTATE_FOGSTART] = f2dw(0.0f);
    rs[D3DRENDERSTATE_FOGEND] = f2dw(1.0f);
    rs[D3DRENDERSTATE_FOGDENSITY] = f2dw(1.0f);
    rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] = TRUE;
    rs[D3DRENDERSTATE_TEXTUREADDRESS] = D3DTADDRESS_WRAP;
    rs[D3DRENDERSTATE_TEXTUREADDRESSU] = D3DTADDRESS_WRAP;
    rs[D3DRENDERSTATE_TEXTUREADDRESSV] = D3DTADDRESS_WRAP;
    rs[D3DRENDERSTATE_STENCILFAIL] = 1;
    rs[D3DRENDERSTATE_STENCILZFAIL] = 1;
    rs[D3DRENDERSTATE_STENCILPASS] = 1;
    rs[D3DRENDERSTATE_STENCILFUNC] = D3DCMP_ALWAYS;
    rs[D3DRENDERSTATE_STENCILMASK] = 0xffffffff;
    rs[D3DRENDERSTATE_STENCILWRITEMASK] = 0xffffffff;
    rs[D3DRENDERSTATE_TEXTUREFACTOR] = 0xffffffff;
    rs[D3DRENDERSTATE_CLIPPING] = TRUE;
    rs[D3DRENDERSTATE_LIGHTING] = TRUE;
    rs[D3DRENDERSTATE_FOGVERTEXMODE] = D3DFOG_NONE;
    rs[D3DRENDERSTATE_COLORVERTEX] = TRUE;
    rs[D3DRENDERSTATE_LOCALVIEWER] = TRUE;
    rs[D3DRENDERSTATE_DIFFUSEMATERIALSOURCE] = 1;
    rs[D3DRENDERSTATE_SPECULARMATERIALSOURCE] = 2;
    for (int s = 0; s < D3D_MAX_STAGES; s++) {
        DWORD *t = dev->tss[s];
        t[D3DTSS_COLOROP] = s == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
        t[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
        t[D3DTSS_COLORARG2] = D3DTA_CURRENT;
        t[D3DTSS_ALPHAOP] = s == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
        t[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
        t[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
        t[D3DTSS_TEXCOORDINDEX] = (DWORD)s;
        t[D3DTSS_ADDRESS] = t[D3DTSS_ADDRESSU] = t[D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
        t[D3DTSS_MAGFILTER] = D3DTFG_POINT;
        t[D3DTSS_MINFILTER] = D3DTFN_POINT;
        t[D3DTSS_MIPFILTER] = D3DTFP_NONE;
        t[D3DTSS_MIPMAPLODBIAS] = f2dw(0.0f);
        t[D3DTSS_MAXANISOTROPY] = 1;
    }
    dev->vp.dwX = dev->vp.dwY = 0;
    dev->vp.dwWidth = dev->rt->desc.dwWidth;
    dev->vp.dwHeight = dev->rt->desc.dwHeight;
    dev->vp.dvMinZ = 0.0f;
    dev->vp.dvMaxZ = 1.0f;
    identity(&dev->world);
    identity(&dev->view);
    identity(&dev->proj);
    dev->derived_dirty = 1;
}

HRESULT d3d_device_create(dd_object *dd, dd_surface *rt, d3d_device **out)
{
    d3d_device *dev = calloc(1, sizeof *dev);
    if (!dev)
        return DDERR_OUTOFMEMORY;
    dev->iface.lpVtbl = &dev_vtbl;
    dev->ref = 1;
    dev->dd = dd;
    dd_ref(dd);
    dev->rt = rt;
    rt->iface.lpVtbl->AddRef(&rt->iface);
    set_defaults(dev);
    if (!dd_surface_fbo(rt))
        WARN("ddraw: Direct3D device without a usable render target");
    *out = dev;
    return D3D_OK;
}

static void changed(d3d_device *dev)
{
    d3d_draw_state_changed(dev);
}

/* ==================================================================== */
/* IUnknown, caps                                                        */
/* ==================================================================== */

static HRESULT WINAPI dev_QueryInterface(IDirect3DDevice7 *iface, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (dd_guid_eq(riid, &IID_IUnknown) || dd_guid_eq(riid, &IID_IDirect3DDevice7)) {
        *out = iface;
        impl(iface)->ref++;
        return S_OK;
    }
    *out = NULL;
    WARN("ddraw: device QueryInterface %s: not supported", dd_debugstr_guid(riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI dev_AddRef(IDirect3DDevice7 *iface)
{
    return (ULONG)++impl(iface)->ref;
}

static ULONG WINAPI dev_Release(IDirect3DDevice7 *iface)
{
    d3d_device *dev = impl(iface);
    LONG r = --dev->ref;
    if (r > 0)
        return (ULONG)r;
    d3d_draw_device_gone(dev);
    for (int s = 0; s < D3D_MAX_STAGES; s++)
        if (dev->tex[s])
            dev->tex[s]->iface.lpVtbl->Release(&dev->tex[s]->iface);
    dev->rt->iface.lpVtbl->Release(&dev->rt->iface);
    dd_unref(dev->dd);
    free(dev);
    return 0;
}

static HRESULT WINAPI dev_GetCaps(IDirect3DDevice7 *iface, D3DDEVICEDESC7 *desc)
{
    if (!desc)
        return DDERR_INVALIDPARAMS;
    d3d7_fill_device_desc(desc);
    return D3D_OK;
}

static HRESULT WINAPI dev_EnumTextureFormats(IDirect3DDevice7 *iface, LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx)
{
    static const enum dd_fmt formats[] = {
        DDFMT_ARGB8888, DDFMT_XRGB8888, DDFMT_RGB565, DDFMT_XRGB1555, DDFMT_ARGB1555, DDFMT_ARGB4444,
    };
    if (!cb)
        return DDERR_INVALIDPARAMS;
    for (unsigned i = 0; i < sizeof formats / sizeof formats[0]; i++) {
        DDPIXELFORMAT pf;
        dd_pf_from_fmt(formats[i], &pf);
        if (cb(&pf, ctx) == D3DENUMRET_CANCEL)
            break;
    }
    return D3D_OK;
}

/* ==================================================================== */
/* Scenes, targets, clears                                               */
/* ==================================================================== */

static HRESULT WINAPI dev_BeginScene(IDirect3DDevice7 *iface)
{
    d3d_device *dev = impl(iface);
    if (dev->in_scene)
        return D3DERR_SCENE_IN_SCENE;
    dev->in_scene = 1;
    /* gdi32 may have presented a software frame since the last scene. */
    d3d_flush();
    ddgl_state_invalidate();
    return D3D_OK;
}

static HRESULT WINAPI dev_EndScene(IDirect3DDevice7 *iface)
{
    d3d_device *dev = impl(iface);
    if (!dev->in_scene)
        return D3DERR_SCENE_NOT_IN_SCENE;
    d3d_flush();
    dev->in_scene = 0;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetDirect3D(IDirect3DDevice7 *iface, IDirect3D7 **out)
{
    d3d_device *dev = impl(iface);
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = &dev->dd->d3d7;
    dd_ref(dev->dd);
    return D3D_OK;
}

static HRESULT WINAPI dev_SetRenderTarget(IDirect3DDevice7 *iface, IDirectDrawSurface7 *target, DWORD flags)
{
    d3d_device *dev = impl(iface);
    dd_surface *rt = dd_surface_from_iface(target);
    if (!rt || !dd_surface_is_rt(rt))
        return DDERR_INVALIDPARAMS;
    if (rt == dev->rt)
        return D3D_OK;
    changed(dev);
    rt->iface.lpVtbl->AddRef(&rt->iface);
    dev->rt->iface.lpVtbl->Release(&dev->rt->iface);
    dev->rt = rt;
    dev->vp.dwX = dev->vp.dwY = 0;
    dev->vp.dwWidth = rt->desc.dwWidth;
    dev->vp.dwHeight = rt->desc.dwHeight;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetRenderTarget(IDirect3DDevice7 *iface, IDirectDrawSurface7 **out)
{
    d3d_device *dev = impl(iface);
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = &dev->rt->iface;
    dev->rt->iface.lpVtbl->AddRef(*out);
    return D3D_OK;
}

static HRESULT WINAPI dev_Clear(IDirect3DDevice7 *iface, DWORD count, D3DRECT *rects, DWORD flags, D3DCOLOR color,
                                D3DVALUE z, DWORD stencil)
{
    d3d_device *dev = impl(iface);
    if (count && !rects)
        return DDERR_INVALIDPARAMS;
    if ((flags & D3DCLEAR_ZBUFFER) && !dev->rt->zbuffer)
        return D3DERR_ZBUFFER_NOTPRESENT;
    if (flags & D3DCLEAR_STENCIL) {
        FIXME("ddraw: stencil clear ignored (no stencil buffer)");
        flags &= ~D3DCLEAR_STENCIL;
    }
    d3d_clear(dev, count, rects, flags, color, z);
    return D3D_OK;
}

/* ==================================================================== */
/* Transforms, viewport, material, lights                                */
/* ==================================================================== */

static D3DMATRIX *transform_slot(d3d_device *dev, DWORD type)
{
    switch (type) {
    case D3DTRANSFORMSTATE_WORLD: return &dev->world;
    case D3DTRANSFORMSTATE_VIEW: return &dev->view;
    case D3DTRANSFORMSTATE_PROJECTION: return &dev->proj;
    default: return NULL;
    }
}

static HRESULT WINAPI dev_SetTransform(IDirect3DDevice7 *iface, DWORD type, D3DMATRIX *m)
{
    d3d_device *dev = impl(iface);
    if (!m)
        return DDERR_INVALIDPARAMS;
    D3DMATRIX *slot = transform_slot(dev, type);
    if (!slot) {
        if ((type >= D3DTRANSFORMSTATE_WORLD1 && type <= D3DTRANSFORMSTATE_WORLD3) ||
            (type >= D3DTRANSFORMSTATE_TEXTURE0 && type <= D3DTRANSFORMSTATE_TEXTURE7)) {
            FIXME("ddraw: transform %u stored nowhere (not used for drawing)", (unsigned)type);
            return D3D_OK;
        }
        return DDERR_INVALIDPARAMS;
    }
    if (memcmp(slot, m, sizeof *m)) {
        changed(dev);
        *slot = *m;
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_GetTransform(IDirect3DDevice7 *iface, DWORD type, D3DMATRIX *m)
{
    d3d_device *dev = impl(iface);
    if (!m)
        return DDERR_INVALIDPARAMS;
    D3DMATRIX *slot = transform_slot(dev, type);
    if (!slot) {
        identity(m);
        return (type >= D3DTRANSFORMSTATE_WORLD1 && type <= D3DTRANSFORMSTATE_TEXTURE7) ? D3D_OK
                                                                                        : DDERR_INVALIDPARAMS;
    }
    *m = *slot;
    return D3D_OK;
}

static HRESULT WINAPI dev_MultiplyTransform(IDirect3DDevice7 *iface, DWORD type, D3DMATRIX *m)
{
    d3d_device *dev = impl(iface);
    if (!m)
        return DDERR_INVALIDPARAMS;
    D3DMATRIX *slot = transform_slot(dev, type);
    if (!slot)
        return DDERR_INVALIDPARAMS;
    D3DMATRIX r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float sum = 0;
            for (int k = 0; k < 4; k++)
                sum += m->m[i][k] * slot->m[k][j];
            r.m[i][j] = sum;
        }
    changed(dev);
    *slot = r;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetViewport(IDirect3DDevice7 *iface, D3DVIEWPORT7 *vp)
{
    d3d_device *dev = impl(iface);
    if (!vp)
        return DDERR_INVALIDPARAMS;
    if (vp->dwX + vp->dwWidth > dev->rt->desc.dwWidth || vp->dwY + vp->dwHeight > dev->rt->desc.dwHeight ||
        !vp->dwWidth || !vp->dwHeight)
        return DDERR_INVALIDPARAMS;
    if (memcmp(&dev->vp, vp, sizeof *vp)) {
        changed(dev);
        dev->vp = *vp;
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_GetViewport(IDirect3DDevice7 *iface, D3DVIEWPORT7 *vp)
{
    if (!vp)
        return DDERR_INVALIDPARAMS;
    *vp = impl(iface)->vp;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetMaterial(IDirect3DDevice7 *iface, D3DMATERIAL7 *m)
{
    if (!m)
        return DDERR_INVALIDPARAMS;
    impl(iface)->material = *m;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetMaterial(IDirect3DDevice7 *iface, D3DMATERIAL7 *m)
{
    if (!m)
        return DDERR_INVALIDPARAMS;
    *m = impl(iface)->material;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetLight(IDirect3DDevice7 *iface, DWORD index, D3DLIGHT7 *light)
{
    d3d_device *dev = impl(iface);
    if (!light)
        return DDERR_INVALIDPARAMS;
    if (index >= 8) {
        FIXME("ddraw: light %u beyond the 8 stored", (unsigned)index);
        return D3D_OK;
    }
    dev->lights[index].light = *light;
    dev->lights[index].set = 1;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetLight(IDirect3DDevice7 *iface, DWORD index, D3DLIGHT7 *light)
{
    d3d_device *dev = impl(iface);
    if (!light || index >= 8 || !dev->lights[index].set)
        return DDERR_INVALIDPARAMS;
    *light = dev->lights[index].light;
    return D3D_OK;
}

/* ==================================================================== */
/* Render states                                                         */
/* ==================================================================== */

static HRESULT set_tss(d3d_device *dev, DWORD stage, DWORD state, DWORD value);

static HRESULT WINAPI dev_SetRenderState(IDirect3DDevice7 *iface, DWORD state, DWORD value)
{
    d3d_device *dev = impl(iface);
    TRACE("ddraw: SetRenderState(%u, 0x%x)", (unsigned)state, (unsigned)value);
    if (state == 0 || state >= D3D_MAXRENDERSTATES)
        return DDERR_INVALIDPARAMS;
    switch (state) {
    /* Retired states that are aliases of stage 0 texture states. */
    case D3DRENDERSTATE_TEXTUREADDRESS:
        dev->rs[state] = value;
        return set_tss(dev, 0, D3DTSS_ADDRESS, value);
    case D3DRENDERSTATE_TEXTUREADDRESSU:
        dev->rs[state] = value;
        return set_tss(dev, 0, D3DTSS_ADDRESSU, value);
    case D3DRENDERSTATE_TEXTUREADDRESSV:
        dev->rs[state] = value;
        return set_tss(dev, 0, D3DTSS_ADDRESSV, value);
    case D3DRENDERSTATE_TEXTUREMAG:
        dev->rs[state] = value;
        return set_tss(dev, 0, D3DTSS_MAGFILTER, value == 1 ? D3DTFG_POINT : D3DTFG_LINEAR);
    case D3DRENDERSTATE_TEXTUREMIN: {
        /* D3DFILTER_NEAREST, LINEAR, MIPNEAREST, MIPLINEAR, LINEARMIPNEAREST, LINEARMIPLINEAR */
        static const DWORD minf[7] = { 1, 1, 2, 1, 1, 2, 2 }, mipf[7] = { 1, 1, 1, 2, 3, 2, 3 };
        DWORD v = value < 7 ? value : 1;
        dev->rs[state] = value;
        set_tss(dev, 0, D3DTSS_MINFILTER, minf[v]);
        return set_tss(dev, 0, D3DTSS_MIPFILTER, mipf[v]);
    }
    case D3DRENDERSTATE_TEXTUREMAPBLEND:
        FIXME("ddraw: D3DRENDERSTATE_TEXTUREMAPBLEND %u ignored", (unsigned)value);
        dev->rs[state] = value;
        return D3D_OK;
    case D3DRENDERSTATE_STENCILENABLE:
        if (value)
            FIXME("ddraw: stencil test requested, but there is no stencil buffer");
        break;
    case D3DRENDERSTATE_FILLMODE:
        if (value != D3DFILL_SOLID)
            FIXME("ddraw: fill mode %u drawn solid", (unsigned)value);
        break;
    case D3DRENDERSTATE_COLORKEYENABLE:
        if (value)
            FIXME("ddraw: colour keying not implemented");
        break;
    case D3DRENDERSTATE_SHADEMODE:
        if (value == D3DSHADE_FLAT)
            FIXME("ddraw: flat shading drawn as Gouraud");
        break;
    default:
        break;
    }
    if (dev->rs[state] != value) {
        /* States without effect on the GL pipeline need no flush. */
        switch (state) {
        case D3DRENDERSTATE_CLIPPING: case D3DRENDERSTATE_LIGHTING: case D3DRENDERSTATE_EXTENTS:
        case D3DRENDERSTATE_TEXTUREPERSPECTIVE: case D3DRENDERSTATE_SHADEMODE: case D3DRENDERSTATE_LASTPIXEL:
        case D3DRENDERSTATE_ANTIALIAS: case D3DRENDERSTATE_EDGEANTIALIAS: case D3DRENDERSTATE_MIPMAPLODBIAS:
        case D3DRENDERSTATE_ANISOTROPY: case D3DRENDERSTATE_FLUSHBATCH: case D3DRENDERSTATE_RANGEFOGENABLE:
        case D3DRENDERSTATE_AMBIENT: case D3DRENDERSTATE_COLORVERTEX: case D3DRENDERSTATE_LOCALVIEWER:
        case D3DRENDERSTATE_NORMALIZENORMALS:
            break;
        default:
            changed(dev);
            break;
        }
        dev->rs[state] = value;
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_GetRenderState(IDirect3DDevice7 *iface, DWORD state, DWORD *value)
{
    if (!value || state == 0 || state >= D3D_MAXRENDERSTATES)
        return DDERR_INVALIDPARAMS;
    *value = impl(iface)->rs[state];
    return D3D_OK;
}

static HRESULT WINAPI dev_BeginStateBlock(IDirect3DDevice7 *iface)
{
    FIXME("ddraw: IDirect3DDevice7::BeginStateBlock not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dev_EndStateBlock(IDirect3DDevice7 *iface, DWORD *block)
{
    FIXME("ddraw: IDirect3DDevice7::EndStateBlock not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dev_PreLoad(IDirect3DDevice7 *iface, IDirectDrawSurface7 *tex)
{
    dd_surface *s = dd_surface_from_iface(tex);
    if (!s)
        return DDERR_INVALIDPARAMS;
    dd_surface_gltex(s);
    return D3D_OK;
}

/* ==================================================================== */
/* Drawing                                                               */
/* ==================================================================== */

static HRESULT draw(d3d_device *dev, DWORD type, DWORD fvf, const void *verts, DWORD nverts, const WORD *idx,
                    DWORD nidx)
{
    struct d3d_fvf f;
    if (!verts || !d3d_fvf_parse(fvf, &f))
        return DDERR_INVALIDPARAMS;
    return d3d_draw(dev, type, &f, verts, nverts, idx, nidx);
}

static HRESULT WINAPI dev_DrawPrimitive(IDirect3DDevice7 *iface, DWORD type, DWORD fvf, void *verts, DWORD count,
                                        DWORD flags)
{
    return draw(impl(iface), type, fvf, verts, count, NULL, 0);
}

static HRESULT WINAPI dev_DrawIndexedPrimitive(IDirect3DDevice7 *iface, DWORD type, DWORD fvf, void *verts,
                                               DWORD vcount, WORD *idx, DWORD icount, DWORD flags)
{
    if (!idx)
        return DDERR_INVALIDPARAMS;
    return draw(impl(iface), type, fvf, verts, vcount, idx, icount);
}

static HRESULT WINAPI dev_SetClipStatus(IDirect3DDevice7 *iface, D3DCLIPSTATUS *cs)
{
    if (!cs)
        return DDERR_INVALIDPARAMS;
    impl(iface)->clip_status = *cs;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetClipStatus(IDirect3DDevice7 *iface, D3DCLIPSTATUS *cs)
{
    if (!cs)
        return DDERR_INVALIDPARAMS;
    *cs = impl(iface)->clip_status;
    return D3D_OK;
}

/* Packs strided vertex components into an FVF-layout buffer. */
static uint8_t *gather_strided(DWORD fvf, const D3DDRAWPRIMITIVESTRIDEDDATA *d, DWORD n, struct d3d_fvf *f)
{
    if (!d3d_fvf_parse(fvf, f))
        return NULL;
    uint8_t *buf = malloc((size_t)n * f->stride + 1);
    if (!buf)
        return NULL;
    int posb = f->pos_type == D3DFVF_XYZRHW ? 16 : 12;
    for (DWORD i = 0; i < n; i++) {
        uint8_t *v = buf + (size_t)i * f->stride;
        memset(v, 0, (size_t)f->stride);
        if (d->position.lpvData)
            memcpy(v, (uint8_t *)d->position.lpvData + (size_t)i * d->position.dwStride, (size_t)posb);
        if (f->off_diffuse >= 0 && d->diffuse.lpvData)
            memcpy(v + f->off_diffuse, (uint8_t *)d->diffuse.lpvData + (size_t)i * d->diffuse.dwStride, 4);
        if (f->off_specular >= 0 && d->specular.lpvData)
            memcpy(v + f->off_specular, (uint8_t *)d->specular.lpvData + (size_t)i * d->specular.dwStride, 4);
        for (int t = 0; t < f->ntex; t++)
            if (d->textureCoords[t].lpvData)
                memcpy(v + f->off_tex[t], (uint8_t *)d->textureCoords[t].lpvData + (size_t)i * d->textureCoords[t].dwStride,
                       (size_t)f->dim_tex[t] * 4);
    }
    return buf;
}

static HRESULT WINAPI dev_DrawPrimitiveStrided(IDirect3DDevice7 *iface, DWORD type, DWORD fvf,
                                               D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD count, DWORD flags)
{
    struct d3d_fvf f;
    if (!data)
        return DDERR_INVALIDPARAMS;
    uint8_t *buf = gather_strided(fvf, data, count, &f);
    if (!buf)
        return DDERR_INVALIDPARAMS;
    HRESULT hr = d3d_draw(impl(iface), type, &f, buf, count, NULL, 0);
    free(buf);
    return hr;
}

static HRESULT WINAPI dev_DrawIndexedPrimitiveStrided(IDirect3DDevice7 *iface, DWORD type, DWORD fvf,
                                                      D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD vcount, WORD *idx,
                                                      DWORD icount, DWORD flags)
{
    struct d3d_fvf f;
    if (!data || !idx)
        return DDERR_INVALIDPARAMS;
    uint8_t *buf = gather_strided(fvf, data, vcount, &f);
    if (!buf)
        return DDERR_INVALIDPARAMS;
    HRESULT hr = d3d_draw(impl(iface), type, &f, buf, vcount, idx, icount);
    free(buf);
    return hr;
}

static HRESULT WINAPI dev_DrawPrimitiveVB(IDirect3DDevice7 *iface, DWORD type, IDirect3DVertexBuffer7 *vbi,
                                          DWORD start, DWORD count, DWORD flags)
{
    d3d_vb *vb = d3d_vb_from_iface(vbi);
    if (!vb || start + count > vb->desc.dwNumVertices || start + count < start)
        return DDERR_INVALIDPARAMS;
    return d3d_draw(impl(iface), type, &vb->fvf, vb->data + (size_t)start * vb->stride, count, NULL, 0);
}

static HRESULT WINAPI dev_DrawIndexedPrimitiveVB(IDirect3DDevice7 *iface, DWORD type, IDirect3DVertexBuffer7 *vbi,
                                                 DWORD start, DWORD count, WORD *idx, DWORD icount, DWORD flags)
{
    d3d_vb *vb = d3d_vb_from_iface(vbi);
    if (!vb || !idx || start + count > vb->desc.dwNumVertices || start + count < start)
        return DDERR_INVALIDPARAMS;
    return d3d_draw(impl(iface), type, &vb->fvf, vb->data + (size_t)start * vb->stride, count, idx, icount);
}

static HRESULT WINAPI dev_ComputeSphereVisibility(IDirect3DDevice7 *iface, D3DVECTOR *centers, D3DVALUE *radii,
                                                  DWORD count, DWORD flags, DWORD *results)
{
    FIXME("ddraw: IDirect3DDevice7::ComputeSphereVisibility not implemented");
    return DDERR_UNSUPPORTED;
}

/* ==================================================================== */
/* Textures and texture stage states                                     */
/* ==================================================================== */

static HRESULT WINAPI dev_GetTexture(IDirect3DDevice7 *iface, DWORD stage, IDirectDrawSurface7 **out)
{
    d3d_device *dev = impl(iface);
    if (!out || stage >= 8)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    if (stage < D3D_MAX_STAGES && dev->tex[stage]) {
        *out = &dev->tex[stage]->iface;
        dev->tex[stage]->iface.lpVtbl->AddRef(*out);
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_SetTexture(IDirect3DDevice7 *iface, DWORD stage, IDirectDrawSurface7 *tex)
{
    d3d_device *dev = impl(iface);
    if (stage >= 8)
        return DDERR_INVALIDPARAMS;
    dd_surface *s = NULL;
    if (tex) {
        s = dd_surface_from_iface(tex);
        if (!s || !(s->desc.ddsCaps.dwCaps & DDSCAPS_TEXTURE))
            return DDERR_INVALIDPARAMS;
    }
    if (stage >= D3D_MAX_STAGES) {
        if (s)
            FIXME("ddraw: texture on stage %u ignored (%d stages)", (unsigned)stage, D3D_MAX_STAGES);
        return D3D_OK;
    }
    if (dev->tex[stage] == s)
        return D3D_OK;
    changed(dev);
    if (s)
        s->iface.lpVtbl->AddRef(&s->iface);
    if (dev->tex[stage])
        dev->tex[stage]->iface.lpVtbl->Release(&dev->tex[stage]->iface);
    dev->tex[stage] = s;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetTextureStageState(IDirect3DDevice7 *iface, DWORD stage, DWORD state, DWORD *value)
{
    d3d_device *dev = impl(iface);
    if (!value || stage >= 8 || state == 0 || state >= D3DTSS_COUNT)
        return DDERR_INVALIDPARAMS;
    *value = stage < D3D_MAX_STAGES ? dev->tss[stage][state] : 0;
    return D3D_OK;
}

static HRESULT set_tss(d3d_device *dev, DWORD stage, DWORD state, DWORD value)
{
    if (stage >= 8 || state == 0 || state >= D3DTSS_COUNT)
        return DDERR_INVALIDPARAMS;
    if (stage >= D3D_MAX_STAGES) {
        TRACE("ddraw: texture stage state %u on stage %u ignored", (unsigned)state, (unsigned)stage);
        return D3D_OK;
    }
    DWORD *t = dev->tss[stage];
    if (state == D3DTSS_ADDRESS) {
        if (t[D3DTSS_ADDRESS] != value || t[D3DTSS_ADDRESSU] != value || t[D3DTSS_ADDRESSV] != value) {
            changed(dev);
            t[D3DTSS_ADDRESS] = t[D3DTSS_ADDRESSU] = t[D3DTSS_ADDRESSV] = value;
        }
        return D3D_OK;
    }
    if (t[state] != value) {
        switch (state) {
        case D3DTSS_BUMPENVMAT00: case D3DTSS_BUMPENVMAT01: case D3DTSS_BUMPENVMAT10: case D3DTSS_BUMPENVMAT11:
        case D3DTSS_MAXMIPLEVEL: case D3DTSS_MAXANISOTROPY: case D3DTSS_BUMPENVLSCALE: case D3DTSS_BUMPENVLOFFSET:
        case D3DTSS_BORDERCOLOR:
            break;
        case D3DTSS_TEXTURETRANSFORMFLAGS:
            if (value)
                FIXME("ddraw: texture coordinate transforms not implemented");
            break;
        default:
            changed(dev);
            break;
        }
        t[state] = value;
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_SetTextureStageState(IDirect3DDevice7 *iface, DWORD stage, DWORD state, DWORD value)
{
    TRACE("ddraw: SetTextureStageState(%u, %u, 0x%x)", (unsigned)stage, (unsigned)state, (unsigned)value);
    return set_tss(impl(iface), stage, state, value);
}

static HRESULT WINAPI dev_ValidateDevice(IDirect3DDevice7 *iface, DWORD *passes)
{
    if (passes)
        *passes = 1;
    return D3D_OK;
}

static HRESULT WINAPI dev_ApplyStateBlock(IDirect3DDevice7 *iface, DWORD block)
{
    FIXME("ddraw: IDirect3DDevice7::ApplyStateBlock not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dev_CaptureStateBlock(IDirect3DDevice7 *iface, DWORD block)
{
    FIXME("ddraw: IDirect3DDevice7::CaptureStateBlock not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dev_DeleteStateBlock(IDirect3DDevice7 *iface, DWORD block)
{
    FIXME("ddraw: IDirect3DDevice7::DeleteStateBlock not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dev_CreateStateBlock(IDirect3DDevice7 *iface, DWORD type, DWORD *block)
{
    FIXME("ddraw: IDirect3DDevice7::CreateStateBlock not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI dev_Load(IDirect3DDevice7 *iface, IDirectDrawSurface7 *dst, POINT *pt, IDirectDrawSurface7 *src,
                               RECT *rect, DWORD flags)
{
    dd_surface *d = dd_surface_from_iface(dst), *s = dd_surface_from_iface(src);
    if (!d || !s)
        return DDERR_INVALIDPARAMS;
    if (flags)
        FIXME("ddraw: Load flags 0x%x ignored", (unsigned)flags);
    return dd_surface_load(d, pt, s, rect);
}

static HRESULT WINAPI dev_LightEnable(IDirect3DDevice7 *iface, DWORD index, BOOL enable)
{
    d3d_device *dev = impl(iface);
    if (index >= 8) {
        FIXME("ddraw: light %u beyond the 8 stored", (unsigned)index);
        return D3D_OK;
    }
    dev->lights[index].enabled = enable;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetLightEnable(IDirect3DDevice7 *iface, DWORD index, BOOL *enable)
{
    d3d_device *dev = impl(iface);
    if (!enable || index >= 8)
        return DDERR_INVALIDPARAMS;
    *enable = dev->lights[index].enabled;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetClipPlane(IDirect3DDevice7 *iface, DWORD index, D3DVALUE *plane)
{
    FIXME("ddraw: user clip planes not supported");
    return DDERR_INVALIDPARAMS;
}

static HRESULT WINAPI dev_GetClipPlane(IDirect3DDevice7 *iface, DWORD index, D3DVALUE *plane)
{
    return DDERR_INVALIDPARAMS;
}

static HRESULT WINAPI dev_GetInfo(IDirect3DDevice7 *iface, DWORD id, void *info, DWORD size)
{
    /* No statistics: S_FALSE, as on retail runtimes. */
    return S_FALSE;
}

static const IDirect3DDevice7Vtbl dev_vtbl = {
    dev_QueryInterface, dev_AddRef, dev_Release, dev_GetCaps, dev_EnumTextureFormats, dev_BeginScene,
    dev_EndScene, dev_GetDirect3D, dev_SetRenderTarget, dev_GetRenderTarget, dev_Clear, dev_SetTransform,
    dev_GetTransform, dev_SetViewport, dev_MultiplyTransform, dev_GetViewport, dev_SetMaterial, dev_GetMaterial,
    dev_SetLight, dev_GetLight, dev_SetRenderState, dev_GetRenderState, dev_BeginStateBlock, dev_EndStateBlock,
    dev_PreLoad, dev_DrawPrimitive, dev_DrawIndexedPrimitive, dev_SetClipStatus, dev_GetClipStatus,
    dev_DrawPrimitiveStrided, dev_DrawIndexedPrimitiveStrided, dev_DrawPrimitiveVB, dev_DrawIndexedPrimitiveVB,
    dev_ComputeSphereVisibility, dev_GetTexture, dev_SetTexture, dev_GetTextureStageState,
    dev_SetTextureStageState, dev_ValidateDevice, dev_ApplyStateBlock, dev_CaptureStateBlock,
    dev_DeleteStateBlock, dev_CreateStateBlock, dev_Load, dev_LightEnable, dev_GetLightEnable, dev_SetClipPlane,
    dev_GetClipPlane, dev_GetInfo,
};
