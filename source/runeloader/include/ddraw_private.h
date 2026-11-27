/* ddraw.dll internals shared by src/ddraw*.c and src/d3d7*.c: the
 * DirectDraw, surface, Direct3D device and vertex buffer objects, pixel
 * formats, and the GLES2 layer (function table, state cache, render
 * targets, texture uploads, presentation). The behaviour these implement
 * is specified at the top of src/ddraw.c. */
#pragma once

#include "rl.h"
#include "rl_video.h"
#include "ddraw_types.h"

#define GL_GLES_PROTOTYPES 0
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <stddef.h>
#include <stdint.h>

#define DD_IMPL(type, member, ptr) ((type *)((char *)(ptr) - offsetof(type, member)))

/* ==================================================================== */
/* Pixel formats                                                         */
/* ==================================================================== */

enum dd_fmt {
    DDFMT_UNKNOWN = 0,
    DDFMT_ARGB8888,    /* B,G,R,A bytes */
    DDFMT_XRGB8888,    /* B,G,R,X bytes, alpha reads as 1 */
    DDFMT_RGB888,      /* B,G,R bytes */
    DDFMT_RGB565,
    DDFMT_ARGB1555,
    DDFMT_XRGB1555,
    DDFMT_ARGB4444,
    DDFMT_D16,
    DDFMT_D24,
    DDFMT_COUNT
};

enum dd_fmt dd_fmt_from_pf(const DDPIXELFORMAT *pf);
void dd_pf_from_fmt(enum dd_fmt fmt, DDPIXELFORMAT *pf);
int dd_fmt_bytes(enum dd_fmt fmt);
int dd_fmt_is_depth(enum dd_fmt fmt);
/* Converts n pixels between a surface format and R,G,B,A bytes. */
void dd_fmt_to_rgba(enum dd_fmt fmt, const void *src, uint8_t *dst, int n);
void dd_fmt_from_rgba(enum dd_fmt fmt, const uint8_t *src, void *dst, int n);
/* A D3DCOLOR (or 32-bit fill value) as the surface format's pixel value. */
uint32_t dd_fmt_pack_color(enum dd_fmt fmt, D3DCOLOR c);

/* ==================================================================== */
/* GLES2                                                                 */
/* ==================================================================== */

#define DDGL_FUNCS(X)                                                       \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                              \
    X(PFNGLATTACHSHADERPROC, glAttachShader)                                \
    X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation)                    \
    X(PFNGLBINDBUFFERPROC, glBindBuffer)                                    \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                          \
    X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer)                        \
    X(PFNGLBINDTEXTUREPROC, glBindTexture)                                  \
    X(PFNGLBLENDFUNCPROC, glBlendFunc)                                      \
    X(PFNGLBUFFERDATAPROC, glBufferData)                                    \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)            \
    X(PFNGLCLEARPROC, glClear)                                              \
    X(PFNGLCLEARCOLORPROC, glClearColor)                                    \
    X(PFNGLCLEARDEPTHFPROC, glClearDepthf)                                  \
    X(PFNGLCOLORMASKPROC, glColorMask)                                      \
    X(PFNGLCOMPILESHADERPROC, glCompileShader)                              \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                              \
    X(PFNGLCREATESHADERPROC, glCreateShader)                                \
    X(PFNGLCULLFACEPROC, glCullFace)                                        \
    X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers)                              \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                    \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                              \
    X(PFNGLDELETERENDERBUFFERSPROC, glDeleteRenderbuffers)                  \
    X(PFNGLDELETESHADERPROC, glDeleteShader)                                \
    X(PFNGLDELETETEXTURESPROC, glDeleteTextures)                            \
    X(PFNGLDEPTHFUNCPROC, glDepthFunc)                                      \
    X(PFNGLDEPTHMASKPROC, glDepthMask)                                      \
    X(PFNGLDEPTHRANGEFPROC, glDepthRangef)                                  \
    X(PFNGLDISABLEPROC, glDisable)                                          \
    X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray)        \
    X(PFNGLDRAWARRAYSPROC, glDrawArrays)                                    \
    X(PFNGLDRAWELEMENTSPROC, glDrawElements)                                \
    X(PFNGLENABLEPROC, glEnable)                                            \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)          \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer)          \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)                \
    X(PFNGLFRONTFACEPROC, glFrontFace)                                      \
    X(PFNGLGENBUFFERSPROC, glGenBuffers)                                    \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                          \
    X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers)                        \
    X(PFNGLGENTEXTURESPROC, glGenTextures)                                  \
    X(PFNGLGETERRORPROC, glGetError)                                        \
    X(PFNGLGETINTEGERVPROC, glGetIntegerv)                                  \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                      \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                        \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                  \
    X(PFNGLGETSTRINGPROC, glGetString)                                      \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                    \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                  \
    X(PFNGLPIXELSTOREIPROC, glPixelStorei)                                  \
    X(PFNGLPOLYGONOFFSETPROC, glPolygonOffset)                              \
    X(PFNGLREADPIXELSPROC, glReadPixels)                                    \
    X(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage)                  \
    X(PFNGLSCISSORPROC, glScissor)                                          \
    X(PFNGLSHADERSOURCEPROC, glShaderSource)                                \
    X(PFNGLTEXIMAGE2DPROC, glTexImage2D)                                    \
    X(PFNGLTEXPARAMETERIPROC, glTexParameteri)                              \
    X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D)                              \
    X(PFNGLUNIFORM1FPROC, glUniform1f)                                      \
    X(PFNGLUNIFORM1IPROC, glUniform1i)                                      \
    X(PFNGLUNIFORM3FPROC, glUniform3f)                                      \
    X(PFNGLUNIFORM4FPROC, glUniform4f)                                      \
    X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv)                        \
    X(PFNGLUSEPROGRAMPROC, glUseProgram)                                    \
    X(PFNGLVERTEXATTRIB4FPROC, glVertexAttrib4f)                            \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                  \
    X(PFNGLVIEWPORTPROC, glViewport)

struct ddgl_funcs {
#define X(type, name) type name;
    DDGL_FUNCS(X)
#undef X
};
extern struct ddgl_funcs ddgl;

/* Capabilities of the GLES2 context, filled by ddgl_init. */
struct ddgl_caps {
    int bgra;          /* EXT_texture_format_BGRA8888 */
    int depth24;       /* OES_depth24 */
    int rgba8_rb;      /* OES_rgb8_rgba8 */
    int npot;          /* OES_texture_npot (full NPOT incl. mipmaps/repeat) */
    int max_tex;       /* GL_MAX_TEXTURE_SIZE */
    int max_rb;        /* GL_MAX_RENDERBUFFER_SIZE */
};
extern struct ddgl_caps ddgl_caps;

/* Makes the context available (rl_video_init) and loads the functions.
 * Returns 0 on success. Safe to call repeatedly. */
int ddgl_init(void);

/* Attribute locations shared by every program. */
enum { DDGL_ATTR_POS, DDGL_ATTR_DIFFUSE, DDGL_ATTR_SPECULAR, DDGL_ATTR_TEX0,
       DDGL_ATTR_COUNT = DDGL_ATTR_TEX0 + 4 };

/* Cached GL state. The cache is dropped (ddgl_state_invalidate) whenever
 * other code may have touched the context: presentation, and every scene
 * start, since gdi32/video.c may present software frames in between. */
void ddgl_state_invalidate(void);
void ddgl_bind_fbo(GLuint fbo);
void ddgl_use_program(GLuint prog);
void ddgl_bind_array_buffer(GLuint buf);
void ddgl_bind_element_buffer(GLuint buf);
void ddgl_bind_texture(int unit, GLuint tex);
/* Binds tex on the upload unit and makes it active, for glTex(Sub)Image2D
 * and glTexParameteri. */
#define DDGL_UPLOAD_UNIT 7
void ddgl_texture_for_update(GLuint tex);
void ddgl_delete_texture(GLuint tex);
void ddgl_delete_fbo(GLuint fbo);
void ddgl_enable(int which, int on);           /* DDGL_CAP_* */
enum { DDGL_CAP_BLEND, DDGL_CAP_DEPTH, DDGL_CAP_CULL, DDGL_CAP_SCISSOR, DDGL_CAP_DITHER,
       DDGL_CAP_POLYOFFSET, DDGL_CAP_COUNT };
void ddgl_blend_func(GLenum src, GLenum dst);
void ddgl_depth_func(GLenum func);
void ddgl_depth_mask(int on);
void ddgl_color_mask_all(void);
void ddgl_cull_face(GLenum face);
void ddgl_polygon_offset(float factor, float units);
void ddgl_viewport(int x, int y, int w, int h);
void ddgl_scissor(int x, int y, int w, int h);
void ddgl_depth_range(float n, float f);
void ddgl_attribs(unsigned mask);              /* enabled vertex attribute arrays */
GLuint ddgl_compile_program(const char *vs, const char *fs, const char *what);

/* ==================================================================== */
/* Objects                                                               */
/* ==================================================================== */

struct dd_surface;
struct d3d_device;

struct dd_mode { int w, h, bpp; };

typedef struct dd_object {
    IDirectDraw7 iface7;
    IDirectDraw iface1;
    IDirect3D7 d3d7;
    LONG ref;
    HWND hwnd;
    DWORD coop;
    struct dd_mode mode;        /* current display mode */
    int mode_set;               /* SetDisplayMode since RestoreDisplayMode */
    uint64_t vidmem_total, vidmem_used;
    struct dd_surface *primary; /* not referenced: cleared when it dies */
    struct dd_surface *front;   /* the last presented surface (weak) */
    DDGAMMARAMP gamma;
    int gamma_identity;
    int gamma_dirty;
} dd_object;

/* GL texture shared by the levels of a mip chain (owned by the root). */
struct dd_gltex {
    GLuint name;
    int w, h;                   /* level 0 size */
    int nlevels;                /* levels in the DirectDraw chain */
    int gl_levels;              /* levels GL needs for mipmapping (to 1x1) */
    unsigned defined;           /* bit per GL level holding data */
    GLint ifmt;                 /* GL internal format (== format in ES2) */
    GLenum type;
    uint64_t bytes;             /* GL storage of the defined levels */
    /* sampler parameters last set on the texture object */
    GLint min_filter, mag_filter, wrap_s, wrap_t;
};

typedef struct dd_surface {
    IDirectDrawSurface7 iface;
    IDirectDrawGammaControl gamma_iface;
    LONG ref;                   /* this interface's references */
    dd_object *dd;              /* referenced by every root surface */
    struct dd_surface *root;    /* complex root (self for a root) */
    struct dd_surface *chain;   /* next surface of the same complex chain */
    struct dd_surface *attached;/* GetAttachedSurface: next mip level or back buffer */
    struct dd_surface *zbuffer; /* AddAttachedSurface'd z-buffer (referenced) */
    struct dd_surface *zowner;  /* the surface this z-buffer is attached to */
    IDirectDrawClipper *clipper;/* referenced */
    DDSURFACEDESC2 desc;        /* caps, size, pixel format, pitch, mipmap count */
    enum dd_fmt fmt;
    int bpp;                    /* bytes per pixel */
    int level;                  /* mip level (0 = top) */
    /* system memory: storage of system-memory/plain surfaces, or a
     * temporary lock buffer for GL-backed ones */
    uint8_t *mem;
    int mem_owned_persistent;   /* mem is the surface's storage */
    int locked;
    RECT lock_rect;
    DWORD lock_flags;
    uint8_t *lock_snap;         /* FBO lock: pixels as read back */
    /* GL */
    struct dd_gltex *tex;       /* textures: the chain's GL texture */
    GLuint rt_tex, fbo;         /* render target colour texture and FBO */
    GLint rt_filter;            /* rt_tex's current sampling filter */
    GLuint depth_rb;            /* z-buffers: renderbuffer */
    GLuint fbo_depth;           /* depth renderbuffer currently attached to fbo */
    uint64_t vidmem;            /* bytes counted against video memory */
    int dirty;                  /* managed texture: memory newer than GL */
    DDCOLORKEY ck_src;
    int ck_src_set;
    DWORD priority, lod;
    DWORD uniqueness;
} dd_surface;

/* A clipper lives while it has COM references or is set on a surface:
 * windowed D3DDrv releases its clipper once after SetClipper and again
 * in UnSetRes, before releasing the primary that still holds it. */
typedef struct dd_clipper {
    IDirectDrawClipper iface;
    LONG ref;
    int attached;
    HWND hwnd;
} dd_clipper;

/* Surface side of clippers (ddraw.c); NULL-safe, ignore foreign objects. */
void dd_clipper_attach(IDirectDrawClipper *c);
void dd_clipper_detach(IDirectDrawClipper *c);
HWND dd_clipper_hwnd(IDirectDrawClipper *c);

/* ---- surfaces (ddraw_surface.c) ---- */
HRESULT dd_surface_create(dd_object *dd, DDSURFACEDESC2 *desc, dd_surface **out);
dd_surface *dd_surface_from_iface(IDirectDrawSurface7 *iface);
/* The GL texture of a texture surface, uploading managed memory first;
 * NULL if the surface has no texture data. level is set to its level. */
struct dd_gltex *dd_surface_gltex(dd_surface *s);
/* Makes sure a render target surface has its FBO (with the attached
 * z-buffer); returns the FBO or 0. */
GLuint dd_surface_fbo(dd_surface *s);
/* Gamma ramp changed, or a frame needs presenting. */
void dd_present(dd_object *dd, dd_surface *src);
int dd_surface_is_rt(const dd_surface *s);
/* IDirect3DDevice7::Load: copies src's mip chain (or a rectangle of it)
 * into dst's. */
HRESULT dd_surface_load(dd_surface *dst, const POINT *pt, dd_surface *src, const RECT *rect);

/* ---- DirectDraw object (ddraw.c) ---- */
void dd_get_caps(DDCAPS *caps, int hel);
int dd_vidmem_alloc(dd_object *dd, uint64_t bytes);
void dd_vidmem_free(dd_object *dd, uint64_t bytes);
void dd_ref(dd_object *dd);
void dd_unref(dd_object *dd);

/* ---- Direct3D (d3d7.c, d3d7_device.c, d3d7_draw.c) ---- */
extern const IDirect3D7Vtbl d3d7_vtbl;
void d3d7_fill_device_desc(D3DDEVICEDESC7 *d);

#define D3D_MAX_STAGES 4
#define D3D_MAX_TEXCOORDS 4

struct d3d_fvf {
    DWORD fvf;
    int stride;
    int pos_type;               /* D3DFVF_XYZ or D3DFVF_XYZRHW (0: unsupported) */
    int off_diffuse, off_specular;   /* -1 if absent */
    int ntex;
    int off_tex[D3D_MAX_TEXCOORDS], dim_tex[D3D_MAX_TEXCOORDS];
};

typedef struct d3d_vb {
    IDirect3DVertexBuffer7 iface;
    LONG ref;
    D3DVERTEXBUFFERDESC desc;
    struct d3d_fvf fvf;         /* parsed desc.dwFVF */
    int stride;
    uint8_t *data;
    int locked;
} d3d_vb;
/* Parses an FVF; returns 0 if it cannot be drawn. */
int d3d_fvf_parse(DWORD fvf, struct d3d_fvf *out);

typedef struct d3d_device {
    IDirect3DDevice7 iface;
    LONG ref;
    dd_object *dd;              /* referenced */
    dd_surface *rt;             /* referenced */
    int in_scene;
    DWORD rs[D3D_MAXRENDERSTATES];
    DWORD tss[D3D_MAX_STAGES][D3DTSS_COUNT];
    dd_surface *tex[D3D_MAX_STAGES];   /* referenced */
    D3DVIEWPORT7 vp;
    D3DMATRIX world, view, proj;
    D3DMATERIAL7 material;
    D3DCLIPSTATUS clip_status;
    struct { D3DLIGHT7 light; BOOL enabled; int set; } lights[8];
    int derived_dirty;          /* states changed since the last flush */
} d3d_device;

HRESULT d3d_device_create(dd_object *dd, dd_surface *rt, d3d_device **out);
d3d_vb *d3d_vb_from_iface(IDirect3DVertexBuffer7 *iface);
/* Issues the device's pending batched primitives. */
void d3d_flush(void);
/* Counts a presented frame (statistics, RL_LOG=debug). */
void d3d_stats_frame(void);
extern uint64_t dd_stat_upload_bytes;
extern uint64_t dd_stat_gl_bytes;   /* GL texture and render target storage */
/* A texture's contents or GL object is about to change. */
void d3d_texture_changing(dd_surface *s);
/* A surface is going away: drop pending work that references it. */
void d3d_surface_dying(dd_surface *s);
/* Batching and drawing (d3d7_draw.c) */
HRESULT d3d_draw(d3d_device *dev, DWORD type, const struct d3d_fvf *f, const uint8_t *verts,
                 DWORD nverts, const WORD *indices, DWORD nidx);
void d3d_draw_state_changed(d3d_device *dev);
void d3d_draw_device_gone(d3d_device *dev);
void d3d_clear(d3d_device *dev, DWORD count, const D3DRECT *rects, DWORD flags,
               D3DCOLOR color, float z);

/* Logs an IID for a FIXME/TRACE. */
const char *dd_debugstr_guid(const GUID *g);
int dd_guid_eq(const GUID *a, const GUID *b);
