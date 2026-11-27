/* ddraw.dll surfaces (IDirectDrawSurface7, IDirectDrawGammaControl) and
 * their GLES2 storage:
 *   - primary: the window; Flip or Blt to it presents a render target;
 *   - render targets (back buffers, 3D offscreen surfaces): a colour
 *     texture + FBO; Lock reads back with glReadPixels, Unlock writes the
 *     changed pixels back;
 *   - z-buffers: a depth renderbuffer attached to the owner's FBO;
 *   - textures in video memory: a GL texture shared by the mip chain,
 *     filled by Load/Blt/Unlock; managed textures also keep memory;
 *   - system-memory and plain offscreen surfaces: memory.
 * Complex chains (flip chains, mip chains) are destroyed when every
 * surface of the chain has no references left. */
#include "ddraw_private.h"

#include <stdlib.h>
#include <string.h>

static const IDirectDrawSurface7Vtbl surf_vtbl;
static const IDirectDrawGammaControlVtbl gamma_vtbl;

#define DDERR_PRIMARYSURFACEALREADYEXISTS MAKE_DDHRESULT(564)

dd_surface *dd_surface_from_iface(IDirectDrawSurface7 *iface)
{
    if (!iface || iface->lpVtbl != &surf_vtbl)
        return NULL;
    return DD_IMPL(dd_surface, iface, iface);
}

static dd_surface *impl(IDirectDrawSurface7 *iface) { return DD_IMPL(dd_surface, iface, iface); }

static int surf_w(const dd_surface *s) { return (int)s->desc.dwWidth; }
static int surf_h(const dd_surface *s) { return (int)s->desc.dwHeight; }
static DWORD surf_caps(const dd_surface *s) { return s->desc.ddsCaps.dwCaps; }

/* Render targets: 3D-capable offscreen surfaces and back buffers. */
static int is_rt(const dd_surface *s)
{
    return (surf_caps(s) & (DDSCAPS_3DDEVICE | DDSCAPS_BACKBUFFER | DDSCAPS_FLIP)) &&
           !(surf_caps(s) & (DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY | DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER));
}

int dd_surface_is_rt(const dd_surface *s)
{
    return is_rt(s);
}

static int is_primary(const dd_surface *s) { return (surf_caps(s) & DDSCAPS_PRIMARYSURFACE) != 0; }
static int is_zbuf(const dd_surface *s) { return (surf_caps(s) & DDSCAPS_ZBUFFER) != 0; }
static int is_texture(const dd_surface *s) { return (surf_caps(s) & DDSCAPS_TEXTURE) != 0; }
static int is_managed(const dd_surface *s)
{
    return is_texture(s) && (s->desc.ddsCaps.dwCaps2 & (DDSCAPS2_TEXTUREMANAGE | DDSCAPS2_D3DTEXTUREMANAGE));
}
/* GL texture storage (video-memory or managed textures). */
static int has_gltex(const dd_surface *s)
{
    return is_texture(s) && !(surf_caps(s) & DDSCAPS_SYSTEMMEMORY);
}

/* ==================================================================== */
/* GL formats for textures                                               */
/* ==================================================================== */

struct glfmt { GLint fmt; GLenum type; int bytes; };

static struct glfmt gl_format(enum dd_fmt f)
{
    switch (f) {
    case DDFMT_ARGB8888: case DDFMT_XRGB8888:
        if (ddgl_caps.bgra)
            return (struct glfmt){ GL_BGRA_EXT, GL_UNSIGNED_BYTE, 4 };
        return (struct glfmt){ GL_RGBA, GL_UNSIGNED_BYTE, 4 };
    case DDFMT_RGB888: return (struct glfmt){ GL_RGB, GL_UNSIGNED_BYTE, 3 };
    case DDFMT_RGB565: return (struct glfmt){ GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 2 };
    case DDFMT_ARGB1555: case DDFMT_XRGB1555: return (struct glfmt){ GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 2 };
    case DDFMT_ARGB4444: return (struct glfmt){ GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 2 };
    default: return (struct glfmt){ GL_RGBA, GL_UNSIGNED_BYTE, 4 };
    }
}

/* n pixels of surface format f to the GL upload layout of gl_format(f). */
static void to_gl(enum dd_fmt f, const uint8_t *src, uint8_t *dst, int n)
{
    const uint16_t *s16 = (const uint16_t *)src;
    uint16_t *d16 = (uint16_t *)dst;
    switch (f) {
    case DDFMT_ARGB8888:
        if (ddgl_caps.bgra)
            memcpy(dst, src, (size_t)n * 4);
        else
            dd_fmt_to_rgba(f, src, dst, n);
        break;
    case DDFMT_XRGB8888:
        if (ddgl_caps.bgra) {
            for (int i = 0; i < n; i++) {
                dst[4 * i] = src[4 * i];
                dst[4 * i + 1] = src[4 * i + 1];
                dst[4 * i + 2] = src[4 * i + 2];
                dst[4 * i + 3] = 255;
            }
        } else {
            dd_fmt_to_rgba(f, src, dst, n);
        }
        break;
    case DDFMT_RGB888:
        for (int i = 0; i < n; i++) {
            dst[3 * i] = src[3 * i + 2];
            dst[3 * i + 1] = src[3 * i + 1];
            dst[3 * i + 2] = src[3 * i];
        }
        break;
    case DDFMT_RGB565:
        memcpy(dst, src, (size_t)n * 2);
        break;
    case DDFMT_ARGB1555:
        for (int i = 0; i < n; i++)
            d16[i] = (uint16_t)((s16[i] << 1) | (s16[i] >> 15));
        break;
    case DDFMT_XRGB1555:
        for (int i = 0; i < n; i++)
            d16[i] = (uint16_t)((s16[i] << 1) | 1);
        break;
    case DDFMT_ARGB4444:
        for (int i = 0; i < n; i++)
            d16[i] = (uint16_t)((s16[i] << 4) | (s16[i] >> 12));
        break;
    default:
        memset(dst, 0, (size_t)n * 4);
        break;
    }
}

/* R,G,B,A bytes to the GL upload layout of gl_format(f). */
static void rgba_to_gl(enum dd_fmt f, const uint8_t *rgba, uint8_t *dst, int n)
{
    uint8_t tmp[4 * 64];
    while (n > 0) {
        int k = n > 64 ? 64 : n;
        dd_fmt_from_rgba(f, rgba, tmp, k);
        to_gl(f, tmp, dst, k);
        rgba += 4 * k;
        dst += (size_t)k * gl_format(f).bytes;
        n -= k;
    }
}

/* Large plain surfaces come and go every frame (D3DDrv creates one per
 * Theora video frame); keep the last freed buffer for the next one. */
static void *spare_mem;
static size_t spare_size;

static void *plain_mem_alloc(size_t n)
{
    if (spare_mem && spare_size == n) {
        void *p = spare_mem;
        spare_mem = NULL;
        return p;
    }
    return malloc(n);
}

static void plain_mem_free(void *p, size_t n)
{
    if (p && n >= 256 * 1024) {
        free(spare_mem);
        spare_mem = p;
        spare_size = n;
    } else {
        free(p);
    }
}

static uint8_t *stage_buf;
static size_t stage_size;

static uint8_t *staging(size_t need)
{
    if (need > stage_size) {
        free(stage_buf);
        stage_size = need < 65536 ? 65536 : need;
        stage_buf = malloc(stage_size);
        if (!stage_buf)
            stage_size = 0;
    }
    return stage_buf;
}

static void set_unpack(int row_bytes)
{
    ddgl.glPixelStorei(GL_UNPACK_ALIGNMENT, (row_bytes & 3) ? ((row_bytes & 1) ? 1 : 2) : 4);
}

static int ilog2(unsigned v)
{
    int n = 0;
    while (v > 1) {
        v >>= 1;
        n++;
    }
    return n;
}

static int is_pow2(unsigned v) { return v && !(v & (v - 1)); }

static struct dd_gltex *gltex_get(dd_surface *root)
{
    if (root->tex)
        return root->tex;
    struct dd_gltex *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    t->w = surf_w(root);
    t->h = surf_h(root);
    t->nlevels = (root->desc.dwFlags & DDSD_MIPMAPCOUNT) && root->desc.dwMipMapCount ? (int)root->desc.dwMipMapCount : 1;
    int pot = is_pow2((unsigned)t->w) && is_pow2((unsigned)t->h);
    if (t->nlevels > 1 && (pot || ddgl_caps.npot))
        t->gl_levels = ilog2((unsigned)(t->w > t->h ? t->w : t->h)) + 1;
    else
        t->gl_levels = 1;
    struct glfmt g = gl_format(root->fmt);
    t->ifmt = g.fmt;
    t->type = g.type;
    ddgl.glGenTextures(1, &t->name);
    ddgl_texture_for_update(t->name);
    t->min_filter = GL_NEAREST;
    t->mag_filter = GL_NEAREST;
    t->wrap_s = t->wrap_t = pot ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, t->min_filter);
    ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, t->mag_filter);
    ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, t->wrap_s);
    ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, t->wrap_t);
    root->tex = t;
    return t;
}

/* Uploads GL-layout pixels (tightly packed rows) into level `level` of t. */
static void gltex_put(struct dd_gltex *t, int level, int x, int y, int w, int h, const void *pixels)
{
    dd_stat_upload_bytes += (uint64_t)w * h * (t->type == GL_UNSIGNED_BYTE ? 4 : 2);
    int lw = t->w >> level, lh = t->h >> level;
    if (lw < 1) lw = 1;
    if (lh < 1) lh = 1;
    ddgl_texture_for_update(t->name);
    int bytes = t->type == GL_UNSIGNED_BYTE ? (t->ifmt == GL_RGB ? 3 : 4) : 2;
    set_unpack(w * bytes);
    if (!(t->defined & (1u << level))) {
        t->bytes += (uint64_t)lw * lh * bytes;
        dd_stat_gl_bytes += (uint64_t)lw * lh * bytes;
        if (x == 0 && y == 0 && w == lw && h == lh) {
            ddgl.glTexImage2D(GL_TEXTURE_2D, level, t->ifmt, lw, lh, 0, (GLenum)t->ifmt, t->type, pixels);
            t->defined |= 1u << level;
            return;
        }
        ddgl.glTexImage2D(GL_TEXTURE_2D, level, t->ifmt, lw, lh, 0, (GLenum)t->ifmt, t->type, NULL);
        t->defined |= 1u << level;
    }
    ddgl.glTexSubImage2D(GL_TEXTURE_2D, level, x, y, w, h, (GLenum)t->ifmt, t->type, pixels);
}

/* GL needs every level down to 1x1; D3DDrv's chains stop at 2 pixels. The
 * missing levels are box-filtered from the last DirectDraw level. */
static void gltex_fill_tail(struct dd_gltex *t, enum dd_fmt fmt, const uint8_t *src, int pitch, int w, int h)
{
    int first = t->nlevels;
    if (first >= t->gl_levels)
        return;
    uint8_t *a = malloc((size_t)w * h * 4), *b = malloc((size_t)w * h * 4 + 4);
    uint8_t *g = malloc((size_t)w * h * 4 + 4);
    if (!a || !b || !g) {
        free(a);
        free(b);
        free(g);
        return;
    }
    for (int yy = 0; yy < h; yy++)
        dd_fmt_to_rgba(fmt, src + (size_t)yy * pitch, a + (size_t)yy * w * 4, w);
    for (int level = first; level < t->gl_levels; level++) {
        int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
        for (int yy = 0; yy < nh; yy++)
            for (int xx = 0; xx < nw; xx++)
                for (int c = 0; c < 4; c++) {
                    int x0 = w > 1 ? 2 * xx : 0, x1 = w > 1 ? 2 * xx + 1 : 0;
                    int y0 = h > 1 ? 2 * yy : 0, y1 = h > 1 ? 2 * yy + 1 : 0;
                    int sum = a[((size_t)y0 * w + x0) * 4 + c] + a[((size_t)y0 * w + x1) * 4 + c] +
                              a[((size_t)y1 * w + x0) * 4 + c] + a[((size_t)y1 * w + x1) * 4 + c];
                    b[((size_t)yy * nw + xx) * 4 + c] = (uint8_t)((sum + 2) / 4);
                }
        rgba_to_gl(fmt, b, g, nw * nh);
        gltex_put(t, level, 0, 0, nw, nh, g);
        uint8_t *tmp = a;
        a = b;
        b = tmp;
        w = nw;
        h = nh;
    }
    free(a);
    free(b);
    free(g);
}

/* Uploads a rectangle of surface-format pixels into texture level dst. */
static void tex_upload(dd_surface *dst, const uint8_t *src, int pitch, enum dd_fmt src_fmt,
                       int x, int y, int w, int h)
{
    dd_surface *root = dst->root;
    if (ddgl_init() || w <= 0 || h <= 0)
        return;
    d3d_texture_changing(root);
    struct dd_gltex *t = gltex_get(root);
    if (!t || dst->level >= t->gl_levels)
        return;
    /* Formats differ (Blt between formats): go through RGBA. */
    uint8_t *conv = NULL;
    if (src_fmt != dst->fmt) {
        int db = dd_fmt_bytes(dst->fmt);
        conv = malloc((size_t)w * h * db + 16);
        uint8_t *row = malloc((size_t)w * 4);
        if (!conv || !row) {
            free(conv);
            free(row);
            return;
        }
        for (int yy = 0; yy < h; yy++) {
            dd_fmt_to_rgba(src_fmt, src + (size_t)yy * pitch, row, w);
            dd_fmt_from_rgba(dst->fmt, row, conv + (size_t)yy * w * db, w);
        }
        free(row);
        src = conv;
        pitch = w * db;
    }
    struct glfmt g = gl_format(dst->fmt);
    /* Formats GLES2 takes as they are need no staging copy. */
    int identity = (dst->fmt == DDFMT_ARGB8888 && ddgl_caps.bgra) || dst->fmt == DDFMT_RGB565;
    uint8_t *buf = identity && pitch == w * g.bytes ? (uint8_t *)src : staging((size_t)w * h * g.bytes + 16);
    if (buf) {
        if (buf != src)
            for (int yy = 0; yy < h; yy++)
                to_gl(dst->fmt, src + (size_t)yy * pitch, buf + (size_t)yy * w * g.bytes, w);
        gltex_put(t, dst->level, x, y, w, h, buf);
        if (dst->level == t->nlevels - 1 && x == 0 && y == 0 && w == surf_w(dst) && h == surf_h(dst))
            gltex_fill_tail(t, dst->fmt, src, pitch, w, h);
    }
    free(conv);
}

struct dd_gltex *dd_surface_gltex(dd_surface *s)
{
    dd_surface *root = s->root;
    if (!has_gltex(root))
        return NULL;
    if (root->dirty && is_managed(root)) {
        root->dirty = 0;
        for (dd_surface *l = root; l; l = l->attached)
            if (l->mem)
                tex_upload(l, l->mem, (int)l->desc.lPitch, l->fmt, 0, 0, surf_w(l), surf_h(l));
    }
    if (!root->tex || !(root->tex->defined & 1))
        return NULL;
    return root->tex;
}

/* ==================================================================== */
/* Render targets                                                        */
/* ==================================================================== */

static int filter_nearest(void)
{
    static int v = -1;
    if (v < 0) {
        const char *f = getenv("RL_FILTER");
        v = f && !strcmp(f, "nearest");
    }
    return v;
}

/* Sampling filter of a render target's colour texture (Blt changes it). */
static void rt_tex_filter(dd_surface *s, GLint f)
{
    if (s->rt_filter == f)
        return;
    ddgl_texture_for_update(s->rt_tex);
    ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
    ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
    s->rt_filter = f;
}

GLuint dd_surface_fbo(dd_surface *s)
{
    if (!is_rt(s) || ddgl_init())
        return 0;
    int w = surf_w(s), h = surf_h(s);
    if (!s->rt_tex) {
        ddgl.glGenTextures(1, &s->rt_tex);
        ddgl_texture_for_update(s->rt_tex);
        s->rt_filter = 0;
        rt_tex_filter(s, filter_nearest() ? GL_NEAREST : GL_LINEAR);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (s->fmt == DDFMT_RGB565)
            ddgl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
        else
            ddgl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        dd_stat_gl_bytes += (uint64_t)w * h * (s->fmt == DDFMT_RGB565 ? 2 : 4);
    }
    int changed = 0;
    if (!s->fbo) {
        ddgl.glGenFramebuffers(1, &s->fbo);
        ddgl_bind_fbo(s->fbo);
        ddgl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->rt_tex, 0);
        changed = 1;
        /* A fresh target starts black, as video memory usually does after
         * a mode set (and Lock before any Clear reads defined pixels). */
        ddgl_enable(DDGL_CAP_SCISSOR, 0);
        ddgl_color_mask_all();
        ddgl.glClearColor(0, 0, 0, 1);
        ddgl.glClear(GL_COLOR_BUFFER_BIT);
    }
    GLuint want = 0;
    if (s->zbuffer && s->zbuffer->depth_rb) {
        if (surf_w(s->zbuffer) == w && surf_h(s->zbuffer) == h)
            want = s->zbuffer->depth_rb;
        else
            FIXME("ddraw: z-buffer %dx%d does not match render target %dx%d; rendering without depth",
                  surf_w(s->zbuffer), surf_h(s->zbuffer), w, h);
    }
    if (s->fbo_depth != want) {
        ddgl_bind_fbo(s->fbo);
        ddgl.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, want);
        s->fbo_depth = want;
        changed = 1;
    }
    if (changed) {
        ddgl_bind_fbo(s->fbo);
        GLenum st = ddgl.glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (st != GL_FRAMEBUFFER_COMPLETE)
            ERR("ddraw: framebuffer %dx%d incomplete (0x%x)", w, h, st);
    }
    return s->fbo;
}

/* Reads rect r of an FBO-backed surface into dst (surface format, pitch). */
static void rt_read(dd_surface *src, const RECT *r, uint8_t *dst, int pitch, enum dd_fmt fmt)
{
    int w = r->right - r->left, h = r->bottom - r->top;
    if (w <= 0 || h <= 0)
        return;
    GLuint fbo = dd_surface_fbo(src);
    uint8_t *buf = staging((size_t)w * h * 4);
    if (!fbo || !buf) {
        for (int y = 0; y < h; y++)
            memset(dst + (size_t)y * pitch, 0, (size_t)w * dd_fmt_bytes(fmt));
        return;
    }
    d3d_flush();
    ddgl_bind_fbo(fbo);
    ddgl.glPixelStorei(GL_PACK_ALIGNMENT, 4);
    ddgl.glReadPixels(r->left, surf_h(src) - r->bottom, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    for (int y = 0; y < h; y++)
        dd_fmt_from_rgba(fmt, buf + (size_t)(h - 1 - y) * w * 4, dst + (size_t)y * pitch, w);
}

/* Writes rect r of surface-format pixels into an FBO-backed surface. */
static void rt_write(dd_surface *s, const RECT *r, const uint8_t *src, int pitch, enum dd_fmt fmt)
{
    int w = r->right - r->left, h = r->bottom - r->top;
    if (w <= 0 || h <= 0 || !dd_surface_fbo(s))
        return;
    d3d_flush();
    int out_bytes = s->fmt == DDFMT_RGB565 ? 2 : 4;
    uint8_t *buf = staging((size_t)w * h * 4 + (size_t)w * 4);
    if (!buf)
        return;
    uint8_t *row = buf + (size_t)w * h * 4;
    for (int y = 0; y < h; y++) {
        uint8_t *d = buf + (size_t)(h - 1 - y) * w * out_bytes;
        if (s->fmt == DDFMT_RGB565 && fmt == DDFMT_RGB565) {
            memcpy(d, src + (size_t)y * pitch, (size_t)w * 2);
            continue;
        }
        dd_fmt_to_rgba(fmt, src + (size_t)y * pitch, row, w);
        if (s->fmt == DDFMT_RGB565)
            dd_fmt_from_rgba(DDFMT_RGB565, row, d, w);
        else
            memcpy(d, row, (size_t)w * 4);
    }
    ddgl_texture_for_update(s->rt_tex);
    set_unpack(w * out_bytes);
    ddgl.glTexSubImage2D(GL_TEXTURE_2D, 0, r->left, surf_h(s) - r->bottom, w, h,
                         s->fmt == DDFMT_RGB565 ? GL_RGB : GL_RGBA,
                         s->fmt == DDFMT_RGB565 ? GL_UNSIGNED_SHORT_5_6_5 : GL_UNSIGNED_BYTE, buf);
}

/* ==================================================================== */
/* Textured quads: Blt into render targets and presentation              */
/* ==================================================================== */

static GLuint quad_vbo, prog_blit, prog_gamma, lut_tex;
static GLint u_blit_tex, u_gamma_tex, u_gamma_lut;

static int quad_init(void)
{
    if (prog_blit)
        return 0;
    static const char vs[] =
        "attribute vec4 a_pos;\n"
        "attribute vec2 a_tc0;\n"
        "varying vec2 v_tc;\n"
        "void main() { v_tc = a_tc0; gl_Position = vec4(a_pos.xy, 0.0, 1.0); }\n";
    static const char fs[] =
        "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n"
        "varying vec2 v_tc;\n"
        "uniform sampler2D u_tex;\n"
        "void main() { gl_FragColor = vec4(texture2D(u_tex, v_tc).rgb, 1.0); }\n";
    static const char fs_gamma[] =
        "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n"
        "varying vec2 v_tc;\n"
        "uniform sampler2D u_tex;\n"
        "uniform sampler2D u_lut;\n"
        "void main() {\n"
        "  vec3 c = texture2D(u_tex, v_tc).rgb * (255.0 / 256.0) + 0.5 / 256.0;\n"
        "  gl_FragColor = vec4(texture2D(u_lut, vec2(c.r, 0.5)).r,\n"
        "                      texture2D(u_lut, vec2(c.g, 0.5)).g,\n"
        "                      texture2D(u_lut, vec2(c.b, 0.5)).b, 1.0);\n"
        "}\n";
    prog_blit = ddgl_compile_program(vs, fs, "blit");
    prog_gamma = ddgl_compile_program(vs, fs_gamma, "gamma");
    if (!prog_blit || !prog_gamma)
        return -1;
    u_blit_tex = ddgl.glGetUniformLocation(prog_blit, "u_tex");
    u_gamma_tex = ddgl.glGetUniformLocation(prog_gamma, "u_tex");
    u_gamma_lut = ddgl.glGetUniformLocation(prog_gamma, "u_lut");
    ddgl_use_program(prog_blit);
    ddgl.glUniform1i(u_blit_tex, 0);
    ddgl_use_program(prog_gamma);
    ddgl.glUniform1i(u_gamma_tex, 0);
    ddgl.glUniform1i(u_gamma_lut, 1);
    ddgl.glGenBuffers(1, &quad_vbo);
    return 0;
}

/* Draws tex over the current viewport. (u0, vt) is the texel coordinate
 * shown at the top left, (u1, vb) at the bottom right. */
static void quad_draw(GLuint prog, GLuint tex, float u0, float vt, float u1, float vb)
{
    const GLfloat v[] = {
        -1, 1, u0, vt,   1, 1, u1, vt,   -1, -1, u0, vb,   1, -1, u1, vb,
    };
    ddgl_enable(DDGL_CAP_BLEND, 0);
    ddgl_enable(DDGL_CAP_DEPTH, 0);
    ddgl_enable(DDGL_CAP_CULL, 0);
    ddgl_enable(DDGL_CAP_SCISSOR, 0);
    ddgl_enable(DDGL_CAP_POLYOFFSET, 0);
    ddgl_color_mask_all();
    ddgl_use_program(prog);
    ddgl_bind_texture(0, tex);
    ddgl_bind_array_buffer(quad_vbo);
    ddgl.glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STREAM_DRAW);
    ddgl_attribs((1u << DDGL_ATTR_POS) | (1u << DDGL_ATTR_TEX0));
    ddgl.glVertexAttribPointer(DDGL_ATTR_POS, 2, GL_FLOAT, GL_FALSE, 16, (const void *)0);
    ddgl.glVertexAttribPointer(DDGL_ATTR_TEX0, 2, GL_FLOAT, GL_FALSE, 16, (const void *)8);
    ddgl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    /* The draw path re-specifies its arrays; forget these pointers. */
    ddgl_attribs(0);
}

static void update_lut(dd_object *dd)
{
    if (!lut_tex) {
        ddgl.glGenTextures(1, &lut_tex);
        ddgl_texture_for_update(lut_tex);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        dd->gamma_dirty = 1;
    }
    if (!dd->gamma_dirty)
        return;
    uint8_t lut[256 * 4];
    for (int i = 0; i < 256; i++) {
        lut[4 * i] = (uint8_t)(dd->gamma.red[i] >> 8);
        lut[4 * i + 1] = (uint8_t)(dd->gamma.green[i] >> 8);
        lut[4 * i + 2] = (uint8_t)(dd->gamma.blue[i] >> 8);
        lut[4 * i + 3] = 255;
    }
    ddgl_texture_for_update(lut_tex);
    ddgl.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    ddgl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, lut);
    dd->gamma_dirty = 0;
}

void dd_present(dd_object *dd, dd_surface *src)
{
    if (!src || !dd_surface_fbo(src) || quad_init())
        return;
    d3d_flush();
    if (!dd->gamma_identity)
        update_lut(dd);
    if (rl_video_gl_begin(surf_w(src), surf_h(src)))
        return;
    /* rl_video_gl_begin bound framebuffer 0 and set the viewport itself. */
    ddgl_state_invalidate();
    ddgl_bind_fbo(0);
    rt_tex_filter(src, filter_nearest() ? GL_NEAREST : GL_LINEAR);
    if (dd->gamma_identity) {
        quad_draw(prog_blit, src->rt_tex, 0, 1, 1, 0);
    } else {
        ddgl_bind_texture(1, lut_tex);
        quad_draw(prog_gamma, src->rt_tex, 0, 1, 1, 0);
    }
    rl_video_gl_swap();
    ddgl_state_invalidate();
    dd->front = src;
    d3d_stats_frame();
}

/* Blt from a memory surface or render target into a render target, with
 * scaling: a textured quad into the destination rectangle. */
static void rt_blit(dd_surface *dst, const RECT *dr, dd_surface *src, const RECT *sr)
{
    if (!dd_surface_fbo(dst) || quad_init())
        return;
    int sw = sr->right - sr->left, sh = sr->bottom - sr->top;
    int dw = dr->right - dr->left, dh = dr->bottom - dr->top;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return;
    d3d_flush();
    GLuint tex;
    float u0, u1, vt, vb;
    GLint filter = (sw == dw && sh == dh) ? GL_NEAREST : GL_LINEAR;
    if (src == dst) {
        FIXME("ddraw: Blt within one render target not implemented");
        return;
    }
    if (is_rt(src) && dd_surface_fbo(src)) {
        tex = src->rt_tex;
        rt_tex_filter(src, filter);
        u0 = (float)sr->left / surf_w(src);
        u1 = (float)sr->right / surf_w(src);
        vt = (float)(surf_h(src) - sr->top) / surf_h(src);
        vb = (float)(surf_h(src) - sr->bottom) / surf_h(src);
    } else if (src->mem) {
        /* One shared texture: the source is uploaded at every Blt (each
         * Theora frame is a new surface) and drawn at once. */
        static GLuint blit_tex;
        static int bw, bh;
        static GLenum bfmt, btype;
        if (!blit_tex) {
            ddgl.glGenTextures(1, &blit_tex);
            ddgl_texture_for_update(blit_tex);
            ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        tex = blit_tex;
        ddgl_texture_for_update(tex);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        /* Upload the source rectangle, rows top first: 32-bit and 565
         * sources as they are (the quad ignores alpha), others as RGBA. */
        GLenum fmt = GL_RGBA, type = GL_UNSIGNED_BYTE;
        int bytes = 4;
        int direct = 0;
        if ((src->fmt == DDFMT_XRGB8888 || src->fmt == DDFMT_ARGB8888) && ddgl_caps.bgra) {
            fmt = GL_BGRA_EXT;
            direct = 1;
        } else if (src->fmt == DDFMT_RGB565) {
            fmt = GL_RGB;
            type = GL_UNSIGNED_SHORT_5_6_5;
            bytes = 2;
            direct = 1;
        }
        const uint8_t *first = src->mem + (size_t)sr->top * src->desc.lPitch + (size_t)sr->left * src->bpp;
        const uint8_t *pixels = first;
        if (!direct || src->desc.lPitch != sw * bytes) {
            uint8_t *buf = staging((size_t)sw * sh * 4);
            if (!buf)
                return;
            for (int y = 0; y < sh; y++) {
                const uint8_t *row = first + (size_t)y * src->desc.lPitch;
                if (direct)
                    memcpy(buf + (size_t)y * sw * bytes, row, (size_t)sw * bytes);
                else
                    dd_fmt_to_rgba(src->fmt, row, buf + (size_t)y * sw * 4, sw);
            }
            pixels = buf;
        }
        set_unpack(sw * bytes);
        if (bw != sw || bh != sh || bfmt != fmt || btype != type) {
            ddgl.glTexImage2D(GL_TEXTURE_2D, 0, (GLint)fmt, sw, sh, 0, fmt, type, pixels);
            bw = sw;
            bh = sh;
            bfmt = fmt;
            btype = type;
        } else {
            ddgl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sw, sh, fmt, type, pixels);
        }
        u0 = 0;
        u1 = 1;
        vt = 0;
        vb = 1;
    } else {
        FIXME("ddraw: Blt from this kind of surface (caps 0x%x) not implemented", (unsigned)surf_caps(src));
        return;
    }
    ddgl_bind_fbo(dst->fbo);
    ddgl_viewport(dr->left, surf_h(dst) - dr->bottom, dw, dh);
    quad_draw(prog_blit, tex, u0, vt, u1, vb);
    /* The device sets its own viewport again on its next draw. */
    ddgl_state_invalidate();
}

/* ==================================================================== */
/* Creation and destruction                                              */
/* ==================================================================== */

static dd_surface *surf_alloc(dd_object *dd, const DDSURFACEDESC2 *desc, enum dd_fmt fmt)
{
    dd_surface *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->iface.lpVtbl = &surf_vtbl;
    s->gamma_iface.lpVtbl = &gamma_vtbl;
    s->dd = dd;
    s->root = s;
    s->desc = *desc;
    s->desc.dwSize = sizeof s->desc;
    s->fmt = fmt;
    s->bpp = dd_fmt_bytes(fmt);
    s->desc.lpSurface = NULL;
    s->desc.dwFlags |= DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
    s->desc.lPitch = (LONG)(s->desc.dwWidth * (DWORD)s->bpp);
    dd_pf_from_fmt(fmt, &s->desc.ddpfPixelFormat);
    s->uniqueness = 1;
    return s;
}

static uint64_t surf_bytes(const dd_surface *s)
{
    return (uint64_t)s->desc.dwWidth * s->desc.dwHeight * (uint64_t)(s->bpp ? s->bpp : 4);
}

static void chain_destroy(dd_surface *root)
{
    dd_object *dd = root->dd;
    dd_surface *s = root, *next;
    for (; s; s = next) {
        next = s->chain;
        d3d_surface_dying(s);
        if (dd->primary == s)
            dd->primary = NULL;
        if (dd->front == s)
            dd->front = NULL;
        if (s->zbuffer) {
            dd_surface *z = s->zbuffer;
            s->zbuffer = NULL;
            z->zowner = NULL;
            z->iface.lpVtbl->Release(&z->iface);
        }
        if (s->zowner && s->zowner->zbuffer == s)
            s->zowner->zbuffer = NULL;
        dd_clipper_detach(s->clipper);
        if (ddgl_init() == 0) {
            if (s->fbo)
                ddgl_delete_fbo(s->fbo);
            ddgl_delete_texture(s->rt_tex);
            if (s->depth_rb)
                ddgl.glDeleteRenderbuffers(1, &s->depth_rb);
            if (s->tex) {
                ddgl_delete_texture(s->tex->name);
                dd_stat_gl_bytes -= s->tex->bytes;
                free(s->tex);
            }
            if (s->rt_tex)
                dd_stat_gl_bytes -= (uint64_t)surf_w(s) * surf_h(s) * (s->fmt == DDFMT_RGB565 ? 2 : 4);
            if (s->depth_rb)
                dd_stat_gl_bytes -= surf_bytes(s);
        }
        dd_vidmem_free(dd, s->vidmem);
        if (s->mem_owned_persistent && !is_texture(s))
            plain_mem_free(s->mem, (size_t)surf_bytes(s));
        else
            free(s->mem);
        free(s->lock_snap);
        free(s);
    }
    dd_unref(dd);
}

static int surf_chain_refs(dd_surface *root)
{
    int n = 0;
    for (dd_surface *s = root; s; s = s->chain)
        n += s->ref;
    return n;
}

/* Appends s to root's chain (destroyed together). */
static void chain_add(dd_surface *root, dd_surface *s)
{
    dd_surface **p = &root->chain;
    while (*p)
        p = &(*p)->chain;
    *p = s;
    s->root = root;
}

static enum dd_fmt mode_fmt(dd_object *dd)
{
    return dd->mode.bpp == 16 ? DDFMT_RGB565 : DDFMT_XRGB8888;
}

static HRESULT create_primary(dd_object *dd, DDSURFACEDESC2 *desc, dd_surface **out)
{
    if (dd->primary)
        return DDERR_PRIMARYSURFACEALREADYEXISTS;
    DWORD caps = desc->ddsCaps.dwCaps;
    if ((desc->dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) || (desc->dwFlags & DDSD_PIXELFORMAT))
        return DDERR_INVALIDPARAMS;
    int nback = 0;
    if (caps & DDSCAPS_FLIP) {
        if (!(caps & DDSCAPS_COMPLEX) || !(desc->dwFlags & DDSD_BACKBUFFERCOUNT) ||
            desc->dwBackBufferCount < 1 || desc->dwBackBufferCount > 3)
            return DDERR_INVALIDPARAMS;
        nback = (int)desc->dwBackBufferCount;
    }
    DDSURFACEDESC2 d = *desc;
    d.dwWidth = dd->mode.w;
    d.dwHeight = dd->mode.h;
    d.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM | DDSCAPS_VISIBLE |
                        (nback ? DDSCAPS_FRONTBUFFER : 0);
    enum dd_fmt fmt = mode_fmt(dd);
    dd_surface *p = surf_alloc(dd, &d, fmt);
    if (!p)
        return DDERR_OUTOFMEMORY;
    p->ref = 1;
    dd_surface *prev = p;
    for (int i = 0; i < nback; i++) {
        DDSURFACEDESC2 bd = d;
        bd.dwFlags &= ~DDSD_BACKBUFFERCOUNT;
        bd.dwBackBufferCount = 0;
        bd.ddsCaps.dwCaps = (caps & ~(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE)) |
                            DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM | (i == 0 ? DDSCAPS_BACKBUFFER : 0);
        dd_surface *b = surf_alloc(dd, &bd, fmt);
        if (!b || !dd_vidmem_alloc(dd, surf_bytes(b))) {
            free(b);
            p->ref = 0;
            dd_ref(dd);
            chain_destroy(p);
            return b ? DDERR_OUTOFVIDEOMEMORY : DDERR_OUTOFMEMORY;
        }
        b->vidmem = surf_bytes(b);
        chain_add(p, b);
        prev->attached = b;
        prev = b;
    }
    dd->primary = p;
    *out = p;
    return DD_OK;
}

static HRESULT create_zbuffer(dd_object *dd, DDSURFACEDESC2 *desc, dd_surface **out)
{
    if ((desc->dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT) || !desc->dwWidth || !desc->dwHeight)
        return DDERR_INVALIDPARAMS;
    DWORD bits = 16;
    if (desc->dwFlags & DDSD_PIXELFORMAT) {
        if (!(desc->ddpfPixelFormat.dwFlags & DDPF_ZBUFFER))
            return DDERR_INVALIDPIXELFORMAT;
        bits = desc->ddpfPixelFormat.dwZBufferBitDepth;
    } else if (desc->dwFlags & DDSD_ZBUFFERBITDEPTH) {
        bits = desc->dwMipMapCount;   /* dwZBufferBitDepth shares this slot */
    }
    enum dd_fmt fmt;
    if (bits == 16)
        fmt = DDFMT_D16;
    else if ((bits == 24 || bits == 32) && ddgl_caps.depth24)
        fmt = DDFMT_D24;
    else
        return DDERR_INVALIDPIXELFORMAT;
    if ((int)desc->dwWidth > ddgl_caps.max_rb || (int)desc->dwHeight > ddgl_caps.max_rb)
        return DDERR_TOOBIGSIZE;
    DDSURFACEDESC2 d = *desc;
    d.dwFlags &= ~DDSD_ZBUFFERBITDEPTH;
    d.ddsCaps.dwCaps = (d.ddsCaps.dwCaps & ~DDSCAPS_SYSTEMMEMORY) | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
    dd_surface *z = surf_alloc(dd, &d, fmt);
    if (!z)
        return DDERR_OUTOFMEMORY;
    if (!dd_vidmem_alloc(dd, surf_bytes(z))) {
        free(z);
        return DDERR_OUTOFVIDEOMEMORY;
    }
    z->vidmem = surf_bytes(z);
    z->ref = 1;
    if (ddgl_init() == 0) {
        /* 16-bit z-buffers get 24-bit storage when the GPU has it: D3DDrv
         * relies on W-buffering (which GLES2 cannot do) to make 16-bit depth
         * usable with its 1 - 1/Z depth values; without it distant surfaces
         * z-fight (seen as dark patches in 16-bit colour modes). */
        ddgl.glGenRenderbuffers(1, &z->depth_rb);
        ddgl.glBindRenderbuffer(GL_RENDERBUFFER, z->depth_rb);
        ddgl.glRenderbufferStorage(GL_RENDERBUFFER, ddgl_caps.depth24 ? GL_DEPTH_COMPONENT24_OES : GL_DEPTH_COMPONENT16,
                                   (GLsizei)d.dwWidth, (GLsizei)d.dwHeight);
        dd_stat_gl_bytes += surf_bytes(z);
        ddgl.glBindRenderbuffer(GL_RENDERBUFFER, 0);
    }
    *out = z;
    return DD_OK;
}

static HRESULT create_texture(dd_object *dd, DDSURFACEDESC2 *desc, enum dd_fmt fmt, dd_surface **out)
{
    DWORD caps = desc->ddsCaps.dwCaps;
    int w = (int)desc->dwWidth, h = (int)desc->dwHeight;
    int levels = 1;
    if (caps & DDSCAPS_MIPMAP) {
        int full = ilog2((unsigned)(w > h ? w : h)) + 1;
        if (desc->dwFlags & DDSD_MIPMAPCOUNT)
            levels = (int)desc->dwMipMapCount;
        else
            levels = full;
        if (levels < 1 || levels > full)
            return DDERR_INVALIDPARAMS;
        if (levels > 1 && !(caps & DDSCAPS_COMPLEX))
            return DDERR_INVALIDCAPS;
    }
    if (w > ddgl_caps.max_tex || h > ddgl_caps.max_tex)
        return DDERR_TOOBIGSIZE;
    int sysmem = (caps & DDSCAPS_SYSTEMMEMORY) != 0;
    int managed = (desc->ddsCaps.dwCaps2 & (DDSCAPS2_TEXTUREMANAGE | DDSCAPS2_D3DTEXTUREMANAGE)) != 0;
    if (sysmem && managed)
        return DDERR_INVALIDCAPS;
    DDSURFACEDESC2 d = *desc;
    d.dwFlags |= levels > 1 || (caps & DDSCAPS_MIPMAP) ? DDSD_MIPMAPCOUNT : 0;
    d.dwMipMapCount = levels;
    if (!sysmem && !managed)
        d.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
    uint64_t total = 0;
    dd_surface *root = NULL, *prev = NULL;
    for (int l = 0; l < levels; l++) {
        DDSURFACEDESC2 ld = d;
        ld.dwWidth = (DWORD)(w >> l ? w >> l : 1);
        ld.dwHeight = (DWORD)(h >> l ? h >> l : 1);
        ld.dwMipMapCount = (DWORD)(levels - l);
        if (l)
            ld.ddsCaps.dwCaps2 |= DDSCAPS2_MIPMAPSUBLEVEL;
        dd_surface *s = surf_alloc(dd, &ld, fmt);
        if (!s) {
            if (root) {
                dd_ref(dd);
                chain_destroy(root);
            }
            return DDERR_OUTOFMEMORY;
        }
        s->level = l;
        total += surf_bytes(s);
        if (sysmem || managed) {
            s->mem = calloc(1, (size_t)surf_bytes(s));
            s->mem_owned_persistent = 1;
            if (!s->mem) {
                free(s);
                if (root) {
                    dd_ref(dd);
                    chain_destroy(root);
                }
                return DDERR_OUTOFMEMORY;
            }
        }
        if (!root) {
            root = s;
            s->ref = 1;
        } else {
            chain_add(root, s);
            prev->attached = s;
        }
        prev = s;
    }
    if (!sysmem) {
        if (!dd_vidmem_alloc(dd, total)) {
            TRACE("ddraw: out of video memory for a %dx%d texture", w, h);
            dd_ref(dd);
            root->ref = 0;
            chain_destroy(root);
            return DDERR_OUTOFVIDEOMEMORY;
        }
        root->vidmem = total;
    }
    *out = root;
    return DD_OK;
}

static HRESULT create_plain(dd_object *dd, DDSURFACEDESC2 *desc, enum dd_fmt fmt, dd_surface **out)
{
    DDSURFACEDESC2 d = *desc;
    DWORD caps = d.ddsCaps.dwCaps;
    if (!(caps & (DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE)))
        d.ddsCaps.dwCaps |= DDSCAPS_OFFSCREENPLAIN;
    int sysmem = (caps & DDSCAPS_SYSTEMMEMORY) != 0;
    if (!sysmem)
        d.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
    if ((int)d.dwWidth > 16384 || (int)d.dwHeight > 16384)
        return DDERR_TOOBIGSIZE;
    dd_surface *s = surf_alloc(dd, &d, fmt);
    if (!s)
        return DDERR_OUTOFMEMORY;
    if (is_rt(s)) {
        if ((int)d.dwWidth > ddgl_caps.max_tex || (int)d.dwHeight > ddgl_caps.max_tex) {
            free(s);
            return DDERR_TOOBIGSIZE;
        }
        if (!dd_vidmem_alloc(dd, surf_bytes(s))) {
            free(s);
            return DDERR_OUTOFVIDEOMEMORY;
        }
        s->vidmem = surf_bytes(s);
    } else {
        /* Contents of a new surface are undefined, as in video memory. */
        s->mem = plain_mem_alloc((size_t)surf_bytes(s));
        s->mem_owned_persistent = 1;
        if (!s->mem) {
            free(s);
            return DDERR_OUTOFMEMORY;
        }
    }
    s->ref = 1;
    *out = s;
    return DD_OK;
}

HRESULT dd_surface_create(dd_object *dd, DDSURFACEDESC2 *desc, dd_surface **out)
{
    *out = NULL;
    if (!(desc->dwFlags & DDSD_CAPS)) {
        desc->ddsCaps.dwCaps = 0;
        desc->ddsCaps.dwCaps2 = 0;
    }
    DWORD caps = desc->ddsCaps.dwCaps;
    TRACE("ddraw: CreateSurface flags 0x%x caps 0x%x/0x%x %ux%u", (unsigned)desc->dwFlags, (unsigned)caps,
          (unsigned)desc->ddsCaps.dwCaps2, (unsigned)desc->dwWidth, (unsigned)desc->dwHeight);
    if (desc->dwFlags & DDSD_LPSURFACE) {
        FIXME("ddraw: CreateSurface with application memory (DDSD_LPSURFACE) not implemented");
        return DDERR_UNSUPPORTED;
    }
    if ((caps & DDSCAPS_SYSTEMMEMORY) && (caps & DDSCAPS_VIDEOMEMORY))
        return DDERR_INVALIDCAPS;
    HRESULT hr;
    dd_surface *s = NULL;
    if (caps & DDSCAPS_PRIMARYSURFACE) {
        hr = create_primary(dd, desc, &s);
    } else if (caps & DDSCAPS_ZBUFFER) {
        hr = create_zbuffer(dd, desc, &s);
    } else {
        if ((desc->dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT) || !desc->dwWidth ||
            !desc->dwHeight)
            return DDERR_INVALIDPARAMS;
        enum dd_fmt fmt = mode_fmt(dd);
        if (desc->dwFlags & DDSD_PIXELFORMAT) {
            fmt = dd_fmt_from_pf(&desc->ddpfPixelFormat);
            if (fmt == DDFMT_UNKNOWN || dd_fmt_is_depth(fmt)) {
                WARN("ddraw: unsupported pixel format flags 0x%x fourcc 0x%x bits %u masks %x/%x/%x/%x",
                     (unsigned)desc->ddpfPixelFormat.dwFlags, (unsigned)desc->ddpfPixelFormat.dwFourCC,
                     (unsigned)desc->ddpfPixelFormat.dwRGBBitCount, (unsigned)desc->ddpfPixelFormat.dwRBitMask,
                     (unsigned)desc->ddpfPixelFormat.dwGBitMask, (unsigned)desc->ddpfPixelFormat.dwBBitMask,
                     (unsigned)desc->ddpfPixelFormat.dwRGBAlphaBitMask);
                return DDERR_INVALIDPIXELFORMAT;
            }
        }
        if (caps & DDSCAPS_TEXTURE)
            hr = create_texture(dd, desc, fmt, &s);
        else
            hr = create_plain(dd, desc, fmt, &s);
    }
    if (FAILED(hr))
        return hr;
    dd_ref(dd);
    *out = s;
    return DD_OK;
}

/* ==================================================================== */
/* IDirectDrawSurface7                                                   */
/* ==================================================================== */

static HRESULT WINAPI surf_QueryInterface(IDirectDrawSurface7 *iface, REFIID riid, void **out)
{
    dd_surface *s = impl(iface);
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (dd_guid_eq(riid, &IID_IUnknown) || dd_guid_eq(riid, &IID_IDirectDrawSurface7)) {
        *out = &s->iface;
    } else if (dd_guid_eq(riid, &IID_IDirectDrawGammaControl) && is_primary(s)) {
        *out = &s->gamma_iface;
    } else {
        WARN("ddraw: surface QueryInterface %s: not supported", dd_debugstr_guid(riid));
        return E_NOINTERFACE;
    }
    s->ref++;
    return S_OK;
}

static ULONG WINAPI surf_AddRef(IDirectDrawSurface7 *iface)
{
    return (ULONG)++impl(iface)->ref;
}

static ULONG WINAPI surf_Release(IDirectDrawSurface7 *iface)
{
    dd_surface *s = impl(iface);
    if (s->ref <= 0) {
        WARN("ddraw: Release of a surface with no references");
        return 0;
    }
    LONG r = --s->ref;
    if (!surf_chain_refs(s->root))
        chain_destroy(s->root);
    return (ULONG)r;
}

static HRESULT WINAPI surf_AddAttachedSurface(IDirectDrawSurface7 *iface, IDirectDrawSurface7 *att)
{
    dd_surface *s = impl(iface), *z = dd_surface_from_iface(att);
    if (!z)
        return DDERR_INVALIDPARAMS;
    if (!is_zbuf(z)) {
        FIXME("ddraw: AddAttachedSurface of a non z-buffer (caps 0x%x)", (unsigned)surf_caps(z));
        return DDERR_CANNOTATTACHSURFACE;
    }
    if (s->zbuffer)
        return DDERR_SURFACEALREADYATTACHED;
    if (z->zowner)
        return DDERR_SURFACEALREADYATTACHED;
    d3d_flush();
    z->ref++;
    s->zbuffer = z;
    z->zowner = s;
    return DD_OK;
}

static HRESULT WINAPI surf_AddOverlayDirtyRect(IDirectDrawSurface7 *iface, RECT *r)
{
    FIXME("ddraw: IDirectDrawSurface7::AddOverlayDirtyRect not implemented");
    return DDERR_UNSUPPORTED;
}

static int rect_valid(const RECT *r, int w, int h)
{
    return r->left >= 0 && r->top >= 0 && r->left < r->right && r->top < r->bottom && r->right <= w &&
           r->bottom <= h;
}

/* Copies a rectangle between memory buffers with format conversion and
 * nearest-neighbour scaling. */
static void mem_blit(uint8_t *dst, int dpitch, enum dd_fmt dfmt, const RECT *dr,
                     const uint8_t *src, int spitch, enum dd_fmt sfmt, const RECT *sr)
{
    int dw = dr->right - dr->left, dh = dr->bottom - dr->top;
    int sw = sr->right - sr->left, sh = sr->bottom - sr->top;
    int db = dd_fmt_bytes(dfmt), sb = dd_fmt_bytes(sfmt);
    uint8_t *row = malloc((size_t)dw * 4), *srow = malloc((size_t)sw * 4);
    if (!row || !srow) {
        free(row);
        free(srow);
        return;
    }
    for (int y = 0; y < dh; y++) {
        int sy = sr->top + (int)((int64_t)y * sh / dh);
        const uint8_t *sp = src + (size_t)sy * spitch + (size_t)sr->left * sb;
        uint8_t *dp = dst + (size_t)(dr->top + y) * dpitch + (size_t)dr->left * db;
        if (sfmt == dfmt && sw == dw) {
            memcpy(dp, sp, (size_t)dw * db);
            continue;
        }
        dd_fmt_to_rgba(sfmt, sp, srow, sw);
        for (int x = 0; x < dw; x++)
            memcpy(row + 4 * x, srow + 4 * (int)((int64_t)x * sw / dw), 4);
        dd_fmt_from_rgba(dfmt, row, dp, dw);
    }
    free(row);
    free(srow);
}

static HRESULT color_fill(dd_surface *s, const RECT *r, DWORD pixel)
{
    int w = r->right - r->left, h = r->bottom - r->top;
    if (s->mem && s->mem_owned_persistent) {
        for (int y = 0; y < h; y++) {
            uint8_t *p = s->mem + (size_t)(r->top + y) * s->desc.lPitch + (size_t)r->left * s->bpp;
            for (int x = 0; x < w; x++)
                memcpy(p + (size_t)x * s->bpp, &pixel, (size_t)s->bpp);
        }
        if (is_managed(s))
            s->root->dirty = 1;
        return DD_OK;
    }
    uint8_t rgba[4];
    dd_fmt_to_rgba(s->fmt, &pixel, rgba, 1);
    if (is_rt(s)) {
        if (!dd_surface_fbo(s))
            return DDERR_GENERIC;
        d3d_flush();
        ddgl_bind_fbo(s->fbo);
        ddgl_enable(DDGL_CAP_SCISSOR, 1);
        ddgl_scissor(r->left, surf_h(s) - r->bottom, w, h);
        ddgl_color_mask_all();
        ddgl.glClearColor(rgba[0] / 255.0f, rgba[1] / 255.0f, rgba[2] / 255.0f, rgba[3] / 255.0f);
        ddgl.glClear(GL_COLOR_BUFFER_BIT);
        return DD_OK;
    }
    if (has_gltex(s)) {
        uint8_t *buf = malloc((size_t)w * h * s->bpp);
        if (!buf)
            return DDERR_OUTOFMEMORY;
        for (int i = 0; i < w * h; i++)
            memcpy(buf + (size_t)i * s->bpp, &pixel, (size_t)s->bpp);
        tex_upload(s, buf, w * s->bpp, s->fmt, r->left, r->top, w, h);
        free(buf);
        return DD_OK;
    }
    FIXME("ddraw: colour fill of surface caps 0x%x not implemented", (unsigned)surf_caps(s));
    return DDERR_UNSUPPORTED;
}

static HRESULT depth_fill(dd_surface *z, DWORD value)
{
    dd_surface *owner = z->zowner;
    if (!owner || !dd_surface_fbo(owner)) {
        FIXME("ddraw: depth fill of a z-buffer that is not attached to a render target");
        return DD_OK;
    }
    d3d_flush();
    ddgl_bind_fbo(owner->fbo);
    ddgl_enable(DDGL_CAP_SCISSOR, 0);
    ddgl_depth_mask(1);
    ddgl.glClearDepthf(z->fmt == DDFMT_D16 ? value / 65535.0f : value / 16777215.0f);
    ddgl.glClear(GL_DEPTH_BUFFER_BIT);
    return DD_OK;
}

static HRESULT WINAPI surf_Blt(IDirectDrawSurface7 *iface, RECT *dst_rect, IDirectDrawSurface7 *src_iface,
                               RECT *src_rect, DWORD flags, DDBLTFX *fx)
{
    dd_surface *dst = impl(iface), *src = dd_surface_from_iface(src_iface);
    TRACE("ddraw: Blt flags 0x%x", (unsigned)flags);
    RECT dr = { 0, 0, surf_w(dst), surf_h(dst) };
    if (dst_rect)
        dr = *dst_rect;
    if (flags & (DDBLT_COLORFILL | DDBLT_DEPTHFILL)) {
        if (!fx || fx->dwSize != sizeof *fx)
            return DDERR_INVALIDPARAMS;
        if (!rect_valid(&dr, surf_w(dst), surf_h(dst)))
            return DDERR_INVALIDRECT;
        if (flags & DDBLT_DEPTHFILL) {
            if (!is_zbuf(dst))
                return DDERR_INVALIDPARAMS;
            return depth_fill(dst, fx->dwFillDepth);
        }
        return color_fill(dst, &dr, fx->dwFillColor);
    }
    if (!src)
        return DDERR_INVALIDPARAMS;
    if (flags & (DDBLT_KEYSRC | DDBLT_DDFX))
        FIXME("ddraw: Blt flags 0x%x (colour keys, effects) ignored", (unsigned)flags);
    RECT sr = { 0, 0, surf_w(src), surf_h(src) };
    if (src_rect)
        sr = *src_rect;
    if (!rect_valid(&sr, surf_w(src), surf_h(src)))
        return DDERR_INVALIDRECT;
    if (is_primary(dst)) {
        /* Windowed presentation: dst_rect is the client area in screen
         * coordinates; the window shows src scaled anyway. */
        if (is_rt(src)) {
            dd_present(dst->dd, src);
            return DD_OK;
        }
        FIXME("ddraw: Blt to the primary from a non-render-target surface not implemented");
        return DDERR_UNSUPPORTED;
    }
    if (!rect_valid(&dr, surf_w(dst), surf_h(dst)))
        return DDERR_INVALIDRECT;
    int dw = dr.right - dr.left, dh = dr.bottom - dr.top, sw = sr.right - sr.left, sh = sr.bottom - sr.top;
    if (is_rt(dst)) {
        rt_blit(dst, &dr, src, &sr);
        return DD_OK;
    }
    if (has_gltex(dst) && !(dst->mem && dst->mem_owned_persistent)) {
        if (src->mem && src->mem_owned_persistent) {
            if (dw == sw && dh == sh) {
                tex_upload(dst, src->mem + (size_t)sr.top * src->desc.lPitch + (size_t)sr.left * src->bpp,
                           (int)src->desc.lPitch, src->fmt, dr.left, dr.top, dw, dh);
            } else {
                uint8_t *tmp = malloc((size_t)dw * dh * dst->bpp);
                if (!tmp)
                    return DDERR_OUTOFMEMORY;
                RECT tr = { 0, 0, dw, dh };
                mem_blit(tmp, dw * dst->bpp, dst->fmt, &tr, src->mem, (int)src->desc.lPitch, src->fmt, &sr);
                tex_upload(dst, tmp, dw * dst->bpp, dst->fmt, dr.left, dr.top, dw, dh);
                free(tmp);
            }
            return DD_OK;
        }
        FIXME("ddraw: Blt into a video-memory texture from caps 0x%x not implemented", (unsigned)surf_caps(src));
        return DDERR_UNSUPPORTED;
    }
    if (dst->mem && dst->mem_owned_persistent) {
        if (src->mem && src->mem_owned_persistent) {
            mem_blit(dst->mem, (int)dst->desc.lPitch, dst->fmt, &dr, src->mem, (int)src->desc.lPitch, src->fmt, &sr);
        } else if (is_rt(src)) {
            uint8_t *tmp = malloc((size_t)sw * sh * 4);
            if (!tmp)
                return DDERR_OUTOFMEMORY;
            rt_read(src, &sr, tmp, sw * 4, DDFMT_ARGB8888);
            RECT tr = { 0, 0, sw, sh };
            mem_blit(dst->mem, (int)dst->desc.lPitch, dst->fmt, &dr, tmp, sw * 4, DDFMT_ARGB8888, &tr);
            free(tmp);
        } else {
            FIXME("ddraw: Blt from caps 0x%x to memory not implemented", (unsigned)surf_caps(src));
            return DDERR_UNSUPPORTED;
        }
        if (is_managed(dst))
            dst->root->dirty = 1;
        return DD_OK;
    }
    FIXME("ddraw: Blt between caps 0x%x and 0x%x not implemented", (unsigned)surf_caps(src),
          (unsigned)surf_caps(dst));
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_BltBatch(IDirectDrawSurface7 *iface, void *batch, DWORD count, DWORD flags)
{
    FIXME("ddraw: IDirectDrawSurface7::BltBatch not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_BltFast(IDirectDrawSurface7 *iface, DWORD x, DWORD y, IDirectDrawSurface7 *src_iface,
                                   RECT *src_rect, DWORD trans)
{
    dd_surface *src = dd_surface_from_iface(src_iface);
    if (!src)
        return DDERR_INVALIDPARAMS;
    RECT sr = { 0, 0, surf_w(src), surf_h(src) };
    if (src_rect)
        sr = *src_rect;
    RECT dr = { (LONG)x, (LONG)y, (LONG)x + sr.right - sr.left, (LONG)y + sr.bottom - sr.top };
    if (trans & DDBLTFAST_SRCCOLORKEY)
        FIXME("ddraw: BltFast source colour key ignored");
    return surf_Blt(iface, &dr, src_iface, &sr, 0, NULL);
}

static HRESULT WINAPI surf_DeleteAttachedSurface(IDirectDrawSurface7 *iface, DWORD flags, IDirectDrawSurface7 *att)
{
    dd_surface *s = impl(iface), *z = dd_surface_from_iface(att);
    if (!s->zbuffer || (z && z != s->zbuffer))
        return DDERR_SURFACENOTATTACHED;
    d3d_flush();
    z = s->zbuffer;
    s->zbuffer = NULL;
    z->zowner = NULL;
    /* Detach now: a deleted renderbuffer's name may be reused. */
    if (s->fbo && s->fbo_depth) {
        ddgl_bind_fbo(s->fbo);
        ddgl.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
        s->fbo_depth = 0;
    }
    z->iface.lpVtbl->Release(&z->iface);
    return DD_OK;
}

static HRESULT WINAPI surf_EnumAttachedSurfaces(IDirectDrawSurface7 *iface, void *ctx, LPDDENUMSURFACESCALLBACK7 cb)
{
    dd_surface *s = impl(iface);
    if (!cb)
        return DDERR_INVALIDPARAMS;
    dd_surface *list[2] = { s->attached, s->zbuffer };
    for (int i = 0; i < 2; i++) {
        if (!list[i])
            continue;
        list[i]->ref++;
        DDSURFACEDESC2 d = list[i]->desc;
        if (cb(&list[i]->iface, &d, ctx) == DDENUMRET_CANCEL)
            break;
    }
    return DD_OK;
}

static HRESULT WINAPI surf_EnumOverlayZOrders(IDirectDrawSurface7 *iface, DWORD flags, void *ctx,
                                              LPDDENUMSURFACESCALLBACK7 cb)
{
    FIXME("ddraw: IDirectDrawSurface7::EnumOverlayZOrders not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_Flip(IDirectDrawSurface7 *iface, IDirectDrawSurface7 *override, DWORD flags)
{
    dd_surface *s = impl(iface);
    if (!is_primary(s) || !(surf_caps(s) & DDSCAPS_FLIP) || !s->attached)
        return DDERR_NOTFLIPPABLE;
    dd_surface *back = s->attached;
    dd_surface *o = dd_surface_from_iface(override);
    if (o)
        back = o;
    dd_present(s->dd, back);
    return DD_OK;
}

static int caps_match(const dd_surface *s, const DDSCAPS2 *want)
{
    return (s->desc.ddsCaps.dwCaps & want->dwCaps) == want->dwCaps &&
           (s->desc.ddsCaps.dwCaps2 & want->dwCaps2) == want->dwCaps2;
}

static HRESULT WINAPI surf_GetAttachedSurface(IDirectDrawSurface7 *iface, DDSCAPS2 *caps, IDirectDrawSurface7 **out)
{
    dd_surface *s = impl(iface);
    if (!caps || !out)
        return DDERR_INVALIDPARAMS;
    *out = NULL;
    dd_surface *found = NULL;
    if (s->attached && caps_match(s->attached, caps))
        found = s->attached;
    else if (s->zbuffer && caps_match(s->zbuffer, caps))
        found = s->zbuffer;
    if (!found)
        return DDERR_NOTFOUND;
    found->ref++;
    *out = &found->iface;
    return DD_OK;
}

static HRESULT WINAPI surf_GetBltStatus(IDirectDrawSurface7 *iface, DWORD flags)
{
    return DD_OK;
}

static HRESULT WINAPI surf_GetCaps(IDirectDrawSurface7 *iface, DDSCAPS2 *caps)
{
    if (!caps)
        return DDERR_INVALIDPARAMS;
    *caps = impl(iface)->desc.ddsCaps;
    return DD_OK;
}

static HRESULT WINAPI surf_GetClipper(IDirectDrawSurface7 *iface, IDirectDrawClipper **out)
{
    dd_surface *s = impl(iface);
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = s->clipper;
    if (!s->clipper)
        return DDERR_NOCLIPPERATTACHED;
    s->clipper->lpVtbl->AddRef(s->clipper);
    return DD_OK;
}

static HRESULT WINAPI surf_GetColorKey(IDirectDrawSurface7 *iface, DWORD flags, DDCOLORKEY *key)
{
    dd_surface *s = impl(iface);
    if (!key)
        return DDERR_INVALIDPARAMS;
    if (flags != DDCKEY_SRCBLT || !s->ck_src_set)
        return DDERR_COLORKEYNOTSET;
    *key = s->ck_src;
    return DD_OK;
}

static HRESULT WINAPI surf_GetDC(IDirectDrawSurface7 *iface, HDC *dc)
{
    FIXME("ddraw: IDirectDrawSurface7::GetDC not implemented");
    if (dc)
        *dc = NULL;
    return DDERR_CANTCREATEDC;
}

static HRESULT WINAPI surf_GetFlipStatus(IDirectDrawSurface7 *iface, DWORD flags)
{
    return DD_OK;
}

static HRESULT WINAPI surf_GetOverlayPosition(IDirectDrawSurface7 *iface, LONG *x, LONG *y)
{
    FIXME("ddraw: IDirectDrawSurface7::GetOverlayPosition not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_GetPalette(IDirectDrawSurface7 *iface, void **pal)
{
    if (pal)
        *pal = NULL;
    return DDERR_NOPALETTEATTACHED;
}

static HRESULT WINAPI surf_GetPixelFormat(IDirectDrawSurface7 *iface, DDPIXELFORMAT *pf)
{
    if (!pf)
        return DDERR_INVALIDPARAMS;
    *pf = impl(iface)->desc.ddpfPixelFormat;
    return DD_OK;
}

static HRESULT WINAPI surf_GetSurfaceDesc(IDirectDrawSurface7 *iface, DDSURFACEDESC2 *desc)
{
    if (!desc || desc->dwSize != sizeof *desc)
        return DDERR_INVALIDPARAMS;
    *desc = impl(iface)->desc;
    return DD_OK;
}

static HRESULT WINAPI surf_Initialize(IDirectDrawSurface7 *iface, IDirectDraw *dd, DDSURFACEDESC2 *desc)
{
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT WINAPI surf_IsLost(IDirectDrawSurface7 *iface)
{
    return DD_OK;
}

/* Client origin in screen coordinates (user32!ClientToScreen), for locks
 * on the primary with screen rectangles. */
static POINT client_origin(dd_surface *s)
{
    POINT pt = { 0, 0 };
    HWND hwnd = s->dd->hwnd;
    /* Windowed D3DDrv gives DirectDraw no window, only the clipper. */
    if (!hwnd)
        hwnd = dd_clipper_hwnd(s->clipper);
    if (!hwnd)
        return pt;
    const struct rl_export *e = rl_builtin_lookup("user32.dll", "ClientToScreen", 0);
    if (e) {
        BOOL (WINAPI *fn)(HWND, POINT *) = (BOOL (WINAPI *)(HWND, POINT *))e->addr;
        fn(hwnd, &pt);
    }
    return pt;
}

static HRESULT WINAPI surf_Lock(IDirectDrawSurface7 *iface, RECT *rect, DDSURFACEDESC2 *desc, DWORD flags, HANDLE ev)
{
    dd_surface *s = impl(iface);
    if (!desc || desc->dwSize != sizeof *desc)
        return DDERR_INVALIDPARAMS;
    if (s->locked)
        return DDERR_SURFACEBUSY;
    if (is_zbuf(s)) {
        FIXME("ddraw: Lock on a z-buffer not implemented");
        return DDERR_UNSUPPORTED;
    }
    int w = surf_w(s), h = surf_h(s);
    RECT r = { 0, 0, w, h };
    if (rect) {
        r = *rect;
        if (is_primary(s)) {
            POINT o = client_origin(s);
            r.left -= o.x;
            r.right -= o.x;
            r.top -= o.y;
            r.bottom -= o.y;
        }
        if (!rect_valid(&r, w, h))
            return DDERR_INVALIDRECT;
    }
    size_t size = (size_t)w * h * s->bpp;
    if (!s->mem_owned_persistent) {
        if (!s->mem)
            s->mem = calloc(1, size);
        if (!s->mem)
            return DDERR_OUTOFMEMORY;
    }
    int read_only = (flags & DDLOCK_READONLY) != 0;
    int discard = (flags & (DDLOCK_WRITEONLY | DDLOCK_DISCARDCONTENTS)) != 0;
    /* Pending draws may still read a managed texture's memory. */
    if (is_managed(s) && !read_only)
        d3d_texture_changing(s->root);
    if (is_rt(s) || is_primary(s)) {
        dd_surface *src = is_primary(s) ? s->dd->front : s;
        if (src && src->fmt != s->fmt)
            src = NULL;
        int pitch = (int)s->desc.lPitch;
        uint8_t *origin = s->mem + (size_t)r.top * pitch + (size_t)r.left * s->bpp;
        if (!discard) {
            if (src && surf_w(src) >= r.right && surf_h(src) >= r.bottom)
                rt_read(src, &r, origin, pitch, s->fmt);
            else
                for (int y = r.top; y < r.bottom; y++)
                    memset(s->mem + (size_t)y * pitch + (size_t)r.left * s->bpp, 0,
                           (size_t)(r.right - r.left) * s->bpp);
        }
        if (!read_only && !discard) {
            if (!s->lock_snap)
                s->lock_snap = malloc(size);
            if (s->lock_snap)
                for (int y = r.top; y < r.bottom; y++)
                    memcpy(s->lock_snap + (size_t)y * pitch + (size_t)r.left * s->bpp,
                           s->mem + (size_t)y * pitch + (size_t)r.left * s->bpp, (size_t)(r.right - r.left) * s->bpp);
        }
    } else if (has_gltex(s) && !s->mem_owned_persistent) {
        /* Video-memory texture: GLES2 cannot read textures back, so the
         * lock buffer starts zeroed and is uploaded on Unlock. */
        if (!read_only && !discard)
            FIXME("ddraw: read-write Lock of a video-memory texture: previous contents are not read back");
    }
    s->locked = 1;
    s->lock_rect = r;
    s->lock_flags = flags;
    *desc = s->desc;
    desc->dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
    desc->lpSurface = s->mem + (size_t)r.top * s->desc.lPitch + (size_t)r.left * s->bpp;
    return DD_OK;
}

static HRESULT WINAPI surf_ReleaseDC(IDirectDrawSurface7 *iface, HDC dc)
{
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_Restore(IDirectDrawSurface7 *iface)
{
    return DD_OK;
}

static HRESULT WINAPI surf_SetClipper(IDirectDrawSurface7 *iface, IDirectDrawClipper *clipper)
{
    dd_surface *s = impl(iface);
    if (clipper == s->clipper)
        return DD_OK;
    dd_clipper_attach(clipper);
    dd_clipper_detach(s->clipper);
    s->clipper = clipper;
    return DD_OK;
}

static HRESULT WINAPI surf_SetColorKey(IDirectDrawSurface7 *iface, DWORD flags, DDCOLORKEY *key)
{
    dd_surface *s = impl(iface);
    if ((flags & ~0x1u) == DDCKEY_SRCBLT) {
        s->ck_src_set = key != NULL;
        if (key)
            s->ck_src = *key;
        FIXME("ddraw: source colour keys are stored but not applied");
        return DD_OK;
    }
    FIXME("ddraw: SetColorKey(0x%x) not implemented", (unsigned)flags);
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_SetOverlayPosition(IDirectDrawSurface7 *iface, LONG x, LONG y)
{
    FIXME("ddraw: IDirectDrawSurface7::SetOverlayPosition not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_SetPalette(IDirectDrawSurface7 *iface, void *pal)
{
    FIXME("ddraw: IDirectDrawSurface7::SetPalette not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_Unlock(IDirectDrawSurface7 *iface, RECT *rect)
{
    dd_surface *s = impl(iface);
    if (!s->locked)
        return DDERR_NOTLOCKED;
    s->locked = 0;
    s->uniqueness++;
    RECT r = s->lock_rect;
    int pitch = (int)s->desc.lPitch;
    int read_only = (s->lock_flags & DDLOCK_READONLY) != 0;
    if (read_only)
        return DD_OK;
    if (is_rt(s) || is_primary(s)) {
        dd_surface *dst = is_primary(s) ? s->dd->front : s;
        if (!dst || dst->fmt != s->fmt)
            return DD_OK;
        if (is_primary(s))
            FIXME("ddraw: writes to the primary surface go to the last presented frame, not the screen");
        int discard = (s->lock_flags & (DDLOCK_WRITEONLY | DDLOCK_DISCARDCONTENTS)) != 0;
        /* Write back only the pixels that changed (hit testing touches a
         * few), as a bounding box. */
        RECT bb = r;
        if (!discard && s->lock_snap) {
            int top = -1, bottom = -1, left = r.right, right = r.left;
            size_t rowb = (size_t)(r.right - r.left) * s->bpp;
            for (int y = r.top; y < r.bottom; y++) {
                const uint8_t *a = s->mem + (size_t)y * pitch + (size_t)r.left * s->bpp;
                const uint8_t *b = s->lock_snap + (size_t)y * pitch + (size_t)r.left * s->bpp;
                if (!memcmp(a, b, rowb))
                    continue;
                if (top < 0)
                    top = y;
                bottom = y + 1;
                for (int x = 0; x < r.right - r.left; x++)
                    if (memcmp(a + (size_t)x * s->bpp, b + (size_t)x * s->bpp, (size_t)s->bpp)) {
                        if (r.left + x < left)
                            left = r.left + x;
                        if (r.left + x + 1 > right)
                            right = r.left + x + 1;
                    }
            }
            if (top < 0)
                return DD_OK;
            bb.top = top;
            bb.bottom = bottom;
            bb.left = left;
            bb.right = right;
        }
        rt_write(dst, &bb, s->mem + (size_t)bb.top * pitch + (size_t)bb.left * s->bpp, pitch, s->fmt);
        return DD_OK;
    }
    if (s->mem_owned_persistent) {
        if (is_managed(s)) {
            d3d_texture_changing(s->root);
            s->root->dirty = 1;
        }
        return DD_OK;
    }
    if (has_gltex(s) && s->mem) {
        tex_upload(s, s->mem + (size_t)r.top * pitch + (size_t)r.left * s->bpp, pitch, s->fmt, r.left, r.top,
                   r.right - r.left, r.bottom - r.top);
        /* The temporary lock buffer of a video texture is not kept. */
        free(s->mem);
        s->mem = NULL;
    }
    return DD_OK;
}

static HRESULT WINAPI surf_UpdateOverlay(IDirectDrawSurface7 *iface, RECT *src_rect, IDirectDrawSurface7 *dst,
                                         RECT *dst_rect, DWORD flags, void *fx)
{
    FIXME("ddraw: IDirectDrawSurface7::UpdateOverlay not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_UpdateOverlayDisplay(IDirectDrawSurface7 *iface, DWORD flags)
{
    FIXME("ddraw: IDirectDrawSurface7::UpdateOverlayDisplay not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_UpdateOverlayZOrder(IDirectDrawSurface7 *iface, DWORD flags, IDirectDrawSurface7 *ref)
{
    FIXME("ddraw: IDirectDrawSurface7::UpdateOverlayZOrder not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_GetDDInterface(IDirectDrawSurface7 *iface, void **out)
{
    dd_surface *s = impl(iface);
    if (!out)
        return DDERR_INVALIDPARAMS;
    *out = &s->dd->iface7;
    dd_ref(s->dd);
    return DD_OK;
}

static HRESULT WINAPI surf_PageLock(IDirectDrawSurface7 *iface, DWORD flags)
{
    return DD_OK;
}

static HRESULT WINAPI surf_PageUnlock(IDirectDrawSurface7 *iface, DWORD flags)
{
    return DD_OK;
}

static HRESULT WINAPI surf_SetSurfaceDesc(IDirectDrawSurface7 *iface, DDSURFACEDESC2 *desc, DWORD flags)
{
    FIXME("ddraw: IDirectDrawSurface7::SetSurfaceDesc not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_SetPrivateData(IDirectDrawSurface7 *iface, REFGUID tag, void *data, DWORD size, DWORD flags)
{
    FIXME("ddraw: IDirectDrawSurface7::SetPrivateData not implemented");
    return DDERR_UNSUPPORTED;
}

static HRESULT WINAPI surf_GetPrivateData(IDirectDrawSurface7 *iface, REFGUID tag, void *data, DWORD *size)
{
    FIXME("ddraw: IDirectDrawSurface7::GetPrivateData not implemented");
    return DDERR_NOTFOUND;
}

static HRESULT WINAPI surf_FreePrivateData(IDirectDrawSurface7 *iface, REFGUID tag)
{
    return DDERR_NOTFOUND;
}

static HRESULT WINAPI surf_GetUniquenessValue(IDirectDrawSurface7 *iface, DWORD *value)
{
    if (!value)
        return DDERR_INVALIDPARAMS;
    *value = impl(iface)->uniqueness;
    return DD_OK;
}

static HRESULT WINAPI surf_ChangeUniquenessValue(IDirectDrawSurface7 *iface)
{
    impl(iface)->uniqueness++;
    return DD_OK;
}

static HRESULT WINAPI surf_SetPriority(IDirectDrawSurface7 *iface, DWORD prio)
{
    impl(iface)->priority = prio;
    return DD_OK;
}

static HRESULT WINAPI surf_GetPriority(IDirectDrawSurface7 *iface, DWORD *prio)
{
    if (!prio)
        return DDERR_INVALIDPARAMS;
    *prio = impl(iface)->priority;
    return DD_OK;
}

static HRESULT WINAPI surf_SetLOD(IDirectDrawSurface7 *iface, DWORD lod)
{
    impl(iface)->lod = lod;
    return DD_OK;
}

static HRESULT WINAPI surf_GetLOD(IDirectDrawSurface7 *iface, DWORD *lod)
{
    if (!lod)
        return DDERR_INVALIDPARAMS;
    *lod = impl(iface)->lod;
    return DD_OK;
}

static const IDirectDrawSurface7Vtbl surf_vtbl = {
    surf_QueryInterface, surf_AddRef, surf_Release, surf_AddAttachedSurface, surf_AddOverlayDirtyRect,
    surf_Blt, surf_BltBatch, surf_BltFast, surf_DeleteAttachedSurface, surf_EnumAttachedSurfaces,
    surf_EnumOverlayZOrders, surf_Flip, surf_GetAttachedSurface, surf_GetBltStatus, surf_GetCaps,
    surf_GetClipper, surf_GetColorKey, surf_GetDC, surf_GetFlipStatus, surf_GetOverlayPosition,
    surf_GetPalette, surf_GetPixelFormat, surf_GetSurfaceDesc, surf_Initialize, surf_IsLost, surf_Lock,
    surf_ReleaseDC, surf_Restore, surf_SetClipper, surf_SetColorKey, surf_SetOverlayPosition,
    surf_SetPalette, surf_Unlock, surf_UpdateOverlay, surf_UpdateOverlayDisplay, surf_UpdateOverlayZOrder,
    surf_GetDDInterface, surf_PageLock, surf_PageUnlock, surf_SetSurfaceDesc, surf_SetPrivateData,
    surf_GetPrivateData, surf_FreePrivateData, surf_GetUniquenessValue, surf_ChangeUniquenessValue,
    surf_SetPriority, surf_GetPriority, surf_SetLOD, surf_GetLOD,
};

/* ==================================================================== */
/* Device-side texture loading (IDirect3DDevice7::Load)                  */
/* ==================================================================== */

/* Copies level by level from src's chain into dst's chain. */
HRESULT dd_surface_load(dd_surface *dst, const POINT *pt, dd_surface *src, const RECT *rect)
{
    if (!dst || !src)
        return DDERR_INVALIDPARAMS;
    RECT r0 = { 0, 0, surf_w(src), surf_h(src) };
    if (rect)
        r0 = *rect;
    POINT p0 = { 0, 0 };
    if (pt)
        p0 = *pt;
    if (!rect_valid(&r0, surf_w(src), surf_h(src)))
        return DDERR_INVALIDRECT;
    int level = 0;
    for (dd_surface *d = dst, *s = src; d && s; d = d->attached, s = s->attached, level++) {
        if (!is_texture(d) && level > 0)
            break;
        RECT r = { r0.left >> level, r0.top >> level, r0.right >> level, r0.bottom >> level };
        if (r.right <= r.left)
            r.right = r.left + 1;
        if (r.bottom <= r.top)
            r.bottom = r.top + 1;
        int x = p0.x >> level, y = p0.y >> level;
        int w = r.right - r.left, h = r.bottom - r.top;
        if (x + w > surf_w(d) || y + h > surf_h(d) || r.right > surf_w(s) || r.bottom > surf_h(s)) {
            if (level == 0)
                return DDERR_INVALIDPARAMS;
            break;
        }
        const uint8_t *sp;
        int spitch;
        uint8_t *tmp = NULL;
        if (s->mem && s->mem_owned_persistent) {
            sp = s->mem + (size_t)r.top * s->desc.lPitch + (size_t)r.left * s->bpp;
            spitch = (int)s->desc.lPitch;
        } else if (is_rt(s)) {
            tmp = malloc((size_t)w * h * s->bpp);
            if (!tmp)
                return DDERR_OUTOFMEMORY;
            rt_read(s, &r, tmp, w * s->bpp, s->fmt);
            sp = tmp;
            spitch = w * s->bpp;
        } else {
            FIXME("ddraw: Load from a video-memory texture not implemented");
            return DDERR_UNSUPPORTED;
        }
        if (d->mem && d->mem_owned_persistent) {
            RECT dr = { x, y, x + w, y + h }, sr = { 0, 0, w, h };
            mem_blit(d->mem, (int)d->desc.lPitch, d->fmt, &dr, sp, spitch, s->fmt, &sr);
            if (is_managed(d))
                d->root->dirty = 1;
        } else if (has_gltex(d)) {
            tex_upload(d, sp, spitch, s->fmt, x, y, w, h);
        } else {
            free(tmp);
            FIXME("ddraw: Load into caps 0x%x not implemented", (unsigned)surf_caps(d));
            return DDERR_UNSUPPORTED;
        }
        free(tmp);
    }
    return DD_OK;
}

/* ==================================================================== */
/* IDirectDrawGammaControl                                               */
/* ==================================================================== */

static dd_surface *gamma_impl(IDirectDrawGammaControl *iface) { return DD_IMPL(dd_surface, gamma_iface, iface); }

static HRESULT WINAPI gamma_QueryInterface(IDirectDrawGammaControl *iface, REFIID riid, void **out)
{
    return surf_QueryInterface(&gamma_impl(iface)->iface, riid, out);
}

static ULONG WINAPI gamma_AddRef(IDirectDrawGammaControl *iface)
{
    return surf_AddRef(&gamma_impl(iface)->iface);
}

static ULONG WINAPI gamma_Release(IDirectDrawGammaControl *iface)
{
    return surf_Release(&gamma_impl(iface)->iface);
}

static HRESULT WINAPI gamma_GetGammaRamp(IDirectDrawGammaControl *iface, DWORD flags, DDGAMMARAMP *ramp)
{
    if (!ramp)
        return DDERR_INVALIDPARAMS;
    *ramp = gamma_impl(iface)->dd->gamma;
    return DD_OK;
}

static HRESULT WINAPI gamma_SetGammaRamp(IDirectDrawGammaControl *iface, DWORD flags, DDGAMMARAMP *ramp)
{
    dd_object *dd = gamma_impl(iface)->dd;
    if (!ramp)
        return DDERR_INVALIDPARAMS;
    dd->gamma = *ramp;
    int identity = 1;
    for (int i = 0; i < 256 && identity; i++)
        identity = (ramp->red[i] >> 8) == i && (ramp->green[i] >> 8) == i && (ramp->blue[i] >> 8) == i;
    dd->gamma_identity = identity;
    dd->gamma_dirty = 1;
    return DD_OK;
}

static const IDirectDrawGammaControlVtbl gamma_vtbl = {
    gamma_QueryInterface, gamma_AddRef, gamma_Release, gamma_GetGammaRamp, gamma_SetGammaRamp,
};
