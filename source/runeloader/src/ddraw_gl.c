/* ddraw.dll GLES2 layer: entry points, a cache of the GL state ddraw sets
 * (so the batched draw path issues few GL calls), and program compilation.
 *
 * The GL context belongs to src/video.c. Its contract (top of video.c):
 * rl_video_present_frame leaves framebuffer 0, blending/depth/culling/
 * scissor off, program 0, texture 0 on unit 0 and attribute arrays 0-1
 * disabled; rl_video_gl_begin binds framebuffer 0 and sets the viewport.
 * Both may run between our calls, so the cache is invalidated at every
 * presentation and scene start and rebuilt lazily. */
#include "ddraw_private.h"

#include <stdlib.h>
#include <string.h>

struct ddgl_funcs ddgl;
struct ddgl_caps ddgl_caps;

static int gl_state;   /* 0 untried, 1 ready, -1 failed */

static int has_ext(const char *exts, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = exts; p && (p = strstr(p, name)); p += n)
        if ((p == exts || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0))
            return 1;
    return 0;
}

int ddgl_init(void)
{
    if (gl_state)
        return gl_state > 0 ? 0 : -1;
    gl_state = -1;
    if (rl_video_init())
        return -1;
#define X(type, name)                                                       \
    ddgl.name = (type)rl_video_gl_proc(#name);                              \
    if (!ddgl.name) {                                                       \
        ERR("ddraw: GLES2 entry point %s missing", #name);                  \
        return -1;                                                          \
    }
    DDGL_FUNCS(X)
#undef X
    const char *exts = (const char *)ddgl.glGetString(GL_EXTENSIONS);
    ddgl_caps.bgra = has_ext(exts, "GL_EXT_texture_format_BGRA8888");
    ddgl_caps.depth24 = has_ext(exts, "GL_OES_depth24");
    ddgl_caps.rgba8_rb = has_ext(exts, "GL_OES_rgb8_rgba8");
    ddgl_caps.npot = has_ext(exts, "GL_OES_texture_npot");
    ddgl.glGetIntegerv(GL_MAX_TEXTURE_SIZE, &ddgl_caps.max_tex);
    ddgl.glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &ddgl_caps.max_rb);
    INFO("ddraw: GLES2 %s; BGRA %d, depth24 %d, npot %d, max texture %d",
         (const char *)ddgl.glGetString(GL_RENDERER), ddgl_caps.bgra, ddgl_caps.depth24,
         ddgl_caps.npot, ddgl_caps.max_tex);
    gl_state = 1;
    ddgl_state_invalidate();
    return 0;
}

/* ==================================================================== */
/* State cache                                                           */
/* ==================================================================== */

#define UNKNOWN 0xdeadbeefu

static struct {
    GLuint fbo, prog, abuf, ebuf;
    int unit;
    GLuint tex[8];
    int cap[DDGL_CAP_COUNT];
    GLenum bsrc, bdst, dfunc, cull;
    int dmask, cmask_all;
    float po_factor, po_units;
    int vp[4], sc[4];
    float dr[2];
    unsigned attribs;
    int attribs_known;
} C;

void ddgl_state_invalidate(void)
{
    C.fbo = C.prog = C.abuf = C.ebuf = UNKNOWN;
    C.unit = -1;
    for (int i = 0; i < 8; i++)
        C.tex[i] = UNKNOWN;
    for (int i = 0; i < DDGL_CAP_COUNT; i++)
        C.cap[i] = -1;
    C.bsrc = C.bdst = C.dfunc = C.cull = UNKNOWN;
    C.dmask = C.cmask_all = -1;
    C.po_factor = C.po_units = -1e30f;
    C.vp[0] = C.sc[0] = -(1 << 30);
    C.dr[0] = -1.0f;
    C.attribs_known = 0;
}

void ddgl_bind_fbo(GLuint fbo)
{
    if (C.fbo != fbo) {
        ddgl.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        C.fbo = fbo;
    }
}

void ddgl_use_program(GLuint prog)
{
    if (C.prog != prog) {
        ddgl.glUseProgram(prog);
        C.prog = prog;
    }
}

void ddgl_bind_array_buffer(GLuint buf)
{
    if (C.abuf != buf) {
        ddgl.glBindBuffer(GL_ARRAY_BUFFER, buf);
        C.abuf = buf;
    }
}

void ddgl_bind_element_buffer(GLuint buf)
{
    if (C.ebuf != buf) {
        ddgl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buf);
        C.ebuf = buf;
    }
}

void ddgl_bind_texture(int unit, GLuint tex)
{
    /* Binding is per unit: the active unit only matters when it changes. */
    if (C.tex[unit] == tex)
        return;
    if (C.unit != unit) {
        ddgl.glActiveTexture(GL_TEXTURE0 + unit);
        C.unit = unit;
    }
    ddgl.glBindTexture(GL_TEXTURE_2D, tex);
    C.tex[unit] = tex;
}

void ddgl_texture_for_update(GLuint tex)
{
    if (C.unit != DDGL_UPLOAD_UNIT) {
        ddgl.glActiveTexture(GL_TEXTURE0 + DDGL_UPLOAD_UNIT);
        C.unit = DDGL_UPLOAD_UNIT;
    }
    if (C.tex[DDGL_UPLOAD_UNIT] != tex) {
        ddgl.glBindTexture(GL_TEXTURE_2D, tex);
        C.tex[DDGL_UPLOAD_UNIT] = tex;
    }
}

void ddgl_delete_texture(GLuint tex)
{
    if (!tex)
        return;
    ddgl.glDeleteTextures(1, &tex);
    for (int i = 0; i < 8; i++)
        if (C.tex[i] == tex)
            C.tex[i] = 0;
}

void ddgl_delete_fbo(GLuint fbo)
{
    if (!fbo)
        return;
    ddgl.glDeleteFramebuffers(1, &fbo);
    if (C.fbo == fbo)
        C.fbo = 0;
}

void ddgl_enable(int which, int on)
{
    static const GLenum caps[DDGL_CAP_COUNT] = {
        GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_DITHER, GL_POLYGON_OFFSET_FILL,
    };
    on = !!on;
    if (C.cap[which] != on) {
        (on ? ddgl.glEnable : ddgl.glDisable)(caps[which]);
        C.cap[which] = on;
    }
}

void ddgl_blend_func(GLenum src, GLenum dst)
{
    if (C.bsrc != src || C.bdst != dst) {
        ddgl.glBlendFunc(src, dst);
        C.bsrc = src;
        C.bdst = dst;
    }
}

void ddgl_depth_func(GLenum func)
{
    if (C.dfunc != func) {
        ddgl.glDepthFunc(func);
        C.dfunc = func;
    }
}

void ddgl_depth_mask(int on)
{
    on = !!on;
    if (C.dmask != on) {
        ddgl.glDepthMask(on ? GL_TRUE : GL_FALSE);
        C.dmask = on;
    }
}

void ddgl_color_mask_all(void)
{
    if (C.cmask_all != 1) {
        ddgl.glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        C.cmask_all = 1;
    }
}

void ddgl_cull_face(GLenum face)
{
    if (C.cull != face) {
        ddgl.glCullFace(face);
        ddgl.glFrontFace(GL_CCW);
        C.cull = face;
    }
}

void ddgl_polygon_offset(float factor, float units)
{
    if (C.po_factor != factor || C.po_units != units) {
        ddgl.glPolygonOffset(factor, units);
        C.po_factor = factor;
        C.po_units = units;
    }
}

void ddgl_viewport(int x, int y, int w, int h)
{
    if (C.vp[0] != x || C.vp[1] != y || C.vp[2] != w || C.vp[3] != h) {
        ddgl.glViewport(x, y, w, h);
        C.vp[0] = x; C.vp[1] = y; C.vp[2] = w; C.vp[3] = h;
    }
}

void ddgl_scissor(int x, int y, int w, int h)
{
    if (C.sc[0] != x || C.sc[1] != y || C.sc[2] != w || C.sc[3] != h) {
        ddgl.glScissor(x, y, w, h);
        C.sc[0] = x; C.sc[1] = y; C.sc[2] = w; C.sc[3] = h;
    }
}

void ddgl_depth_range(float n, float f)
{
    if (C.dr[0] != n || C.dr[1] != f) {
        ddgl.glDepthRangef(n, f);
        C.dr[0] = n;
        C.dr[1] = f;
    }
}

void ddgl_attribs(unsigned mask)
{
    unsigned change = C.attribs_known ? (mask ^ C.attribs) : 0xffu;
    for (int i = 0; i < DDGL_ATTR_COUNT; i++) {
        if (!(change & (1u << i)))
            continue;
        if (mask & (1u << i))
            ddgl.glEnableVertexAttribArray(i);
        else
            ddgl.glDisableVertexAttribArray(i);
    }
    C.attribs = mask;
    C.attribs_known = 1;
}

/* ==================================================================== */
/* Programs                                                              */
/* ==================================================================== */

static GLuint compile(GLenum type, const char *src, const char *what)
{
    GLuint s = ddgl.glCreateShader(type);
    ddgl.glShaderSource(s, 1, &src, NULL);
    ddgl.glCompileShader(s);
    GLint ok = 0;
    ddgl.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        ddgl.glGetShaderInfoLog(s, sizeof log, NULL, log);
        ERR("ddraw: %s %s shader: %s\n%s", what, type == GL_VERTEX_SHADER ? "vertex" : "fragment",
            log, src);
    }
    return s;
}

GLuint ddgl_compile_program(const char *vs, const char *fs, const char *what)
{
    static const char *const attr_names[DDGL_ATTR_COUNT] = {
        "a_pos", "a_diffuse", "a_specular", "a_tc0", "a_tc1", "a_tc2", "a_tc3",
    };
    GLuint v = compile(GL_VERTEX_SHADER, vs, what), f = compile(GL_FRAGMENT_SHADER, fs, what);
    GLuint p = ddgl.glCreateProgram();
    ddgl.glAttachShader(p, v);
    ddgl.glAttachShader(p, f);
    for (int i = 0; i < DDGL_ATTR_COUNT; i++)
        ddgl.glBindAttribLocation(p, i, attr_names[i]);
    ddgl.glLinkProgram(p);
    ddgl.glDeleteShader(v);
    ddgl.glDeleteShader(f);
    GLint ok = 0;
    ddgl.glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        ddgl.glGetProgramInfoLog(p, sizeof log, NULL, log);
        ERR("ddraw: %s program link: %s", what, log);
        ddgl.glDeleteProgram(p);
        return 0;
    }
    return p;
}
