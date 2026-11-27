/* ddraw.dll Direct3D 7 rendering on GLES2: batching of primitives, the
 * fixed-function pipeline as generated GLSL, and Clear.
 *
 * Batching: UE1 sends many small triangle fans. Every draw appends its
 * vertices (copied as they are, in their FVF layout) and triangle-list
 * indices to one pending batch; the batch is drawn with one glDrawElements
 * when a state setter changes a value, the FVF or primitive class changes,
 * or something needs the render target or a bound texture (Clear, Lock,
 * Blt, texture uploads, EndScene, presentation).
 *
 * Pre-transformed (XYZRHW) vertices are mapped to clip space in the vertex
 * shader: D3D's pixel centres are on integer coordinates, GL's on .5, so
 * x + 0.5 and y + 0.5 are mapped from the render target's W x H (y down)
 * to NDC (y up), z (clamped to [0,1]) to [-1,1], and the result is
 * multiplied by w = 1/rhw so texture coordinates and colours interpolate
 * perspective-correctly. Table fog uses w (eye distance) when the
 * projection matrix is W-friendly (_34 != 0, as D3DDrv sets it), else z;
 * it is computed per vertex, which is exact for linear fog because
 * varyings interpolate linearly in eye space. Vertex fog (table mode
 * NONE) takes the factor from the specular alpha.
 *
 * Texture stages follow D3D7 semantics: stages run until the first
 * COLOROP DISABLE (stage 0 disabled: the diffuse colour), each result is
 * clamped to [0,1]; then specular add, fog (mix with the fog colour) and
 * the alpha test (integer comparison of alpha*255 with ALPHAREF). A stage
 * without a texture samples (0,0,0,1). Programs are cached by a key of the
 * stage configuration, fog, alpha test and vertex kind. */
#include "ddraw_private.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float dw2f(DWORD d)
{
    float f;
    memcpy(&f, &d, 4);
    return f;
}

/* ==================================================================== */
/* Programs                                                              */
/* ==================================================================== */

enum { FOG_NONE, FOG_VERTEX, FOG_LINEAR, FOG_EXP, FOG_EXP2 };

struct prog_key {
    uint8_t nstages, xyz, fog, fogw, alpha_func, specular, ntc, pad;
    struct {
        uint8_t cop, ca1, ca2, aop, aa1, aa2, tci, tex;
    } st[D3D_MAX_STAGES];
};

struct prog {
    struct prog_key key;
    int used;
    GLuint name;
    GLint u_tl, u_mvp, u_fog, u_fogcolor, u_tfactor, u_alpharef, u_lodbias;
    float tl[4], fog[4], fogcolor[3], tfactor[4], alpharef, lodbias[4], mvp[16];
    int valid;   /* uniform values above have been set */
};

#define PROG_SLOTS 256
static struct prog progs[PROG_SLOTS];

static unsigned key_hash(const struct prog_key *k)
{
    const uint8_t *p = (const uint8_t *)k;
    unsigned h = 2166136261u;
    for (size_t i = 0; i < sizeof *k; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

struct sb { char buf[8192]; size_t n; };

static void sbf(struct sb *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sbf(struct sb *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (s->n < sizeof s->buf)
        s->n += (size_t)vsnprintf(s->buf + s->n, sizeof s->buf - s->n, fmt, ap);
    va_end(ap);
}

/* GLSL for a texture argument (vec4). */
static void arg_expr(struct sb *s, int arg, int stage)
{
    char base[16];
    switch (arg & D3DTA_SELECTMASK) {
    case D3DTA_DIFFUSE: strcpy(base, "v_diffuse"); break;
    case D3DTA_CURRENT: strcpy(base, "cur"); break;
    case D3DTA_TEXTURE: snprintf(base, sizeof base, "t%d", stage); break;
    case D3DTA_TFACTOR: strcpy(base, "u_tfactor"); break;
    case D3DTA_SPECULAR: strcpy(base, "v_specular"); break;
    default: strcpy(base, "cur"); break;
    }
    const char *rep = (arg & D3DTA_ALPHAREPLICATE) ? ".aaaa" : "";
    if (arg & D3DTA_COMPLEMENT)
        sbf(s, "(vec4(1.0) - %s%s)", base, rep);
    else
        sbf(s, "%s%s", base, rep);
}

static int op_uses(int op, int which)  /* which: 1 = arg1, 2 = arg2 */
{
    switch (op) {
    case D3DTOP_SELECTARG1: case D3DTOP_PREMODULATE: case D3DTOP_BUMPENVMAP: case D3DTOP_BUMPENVMAPLUMINANCE:
        return which == 1;
    case D3DTOP_SELECTARG2:
        return which == 2;
    default:
        return 1;
    }
}

static int arg_is_tex(int arg) { return (arg & D3DTA_SELECTMASK) == D3DTA_TEXTURE; }

/* Expression of op applied to a1, a2 (".rgb" or ".a" component c). */
static void op_expr(struct sb *s, int op, const char *c, int stage)
{
    char a1[16], a2[16];
    snprintf(a1, sizeof a1, "a1%s", c);
    snprintf(a2, sizeof a2, "a2%s", c);
    switch (op) {
    case D3DTOP_SELECTARG1: sbf(s, "%s", a1); break;
    case D3DTOP_SELECTARG2: sbf(s, "%s", a2); break;
    case D3DTOP_MODULATE: sbf(s, "%s * %s", a1, a2); break;
    case D3DTOP_MODULATE2X: sbf(s, "%s * %s * 2.0", a1, a2); break;
    case D3DTOP_MODULATE4X: sbf(s, "%s * %s * 4.0", a1, a2); break;
    case D3DTOP_ADD: sbf(s, "%s + %s", a1, a2); break;
    case D3DTOP_ADDSIGNED: sbf(s, "%s + %s - 0.5", a1, a2); break;
    case D3DTOP_ADDSIGNED2X: sbf(s, "(%s + %s - 0.5) * 2.0", a1, a2); break;
    case D3DTOP_SUBTRACT: sbf(s, "%s - %s", a1, a2); break;
    case D3DTOP_ADDSMOOTH: sbf(s, "%s + %s - %s * %s", a1, a2, a1, a2); break;
    case D3DTOP_BLENDDIFFUSEALPHA: sbf(s, "mix(%s, %s, v_diffuse.a)", a2, a1); break;
    case D3DTOP_BLENDTEXTUREALPHA: sbf(s, "mix(%s, %s, t%d.a)", a2, a1, stage); break;
    case D3DTOP_BLENDFACTORALPHA: sbf(s, "mix(%s, %s, u_tfactor.a)", a2, a1); break;
    case D3DTOP_BLENDCURRENTALPHA: sbf(s, "mix(%s, %s, cur.a)", a2, a1); break;
    case D3DTOP_BLENDTEXTUREALPHAPM: sbf(s, "%s + %s * (1.0 - t%d.a)", a1, a2, stage); break;
    case D3DTOP_MODULATEALPHA_ADDCOLOR: sbf(s, "%s + a1.a * %s", a1, a2); break;
    case D3DTOP_MODULATECOLOR_ADDALPHA: sbf(s, "%s * %s + a1.a", a1, a2); break;
    case D3DTOP_MODULATEINVALPHA_ADDCOLOR: sbf(s, "(1.0 - a1.a) * %s + %s", a2, a1); break;
    case D3DTOP_MODULATEINVCOLOR_ADDALPHA: sbf(s, "(1.0 - %s) * %s + a1.a", a1, a2); break;
    case D3DTOP_DOTPRODUCT3: sbf(s, "%s(4.0 * dot(a1.rgb - 0.5, a2.rgb - 0.5))", c[1] == 'r' ? "vec3" : "float"); break;
    default: /* PREMODULATE, BUMPENVMAP*: no GL equivalent */
        sbf(s, "%s", a1);
        break;
    }
}

static void gen_shaders(const struct prog_key *k, struct sb *vs, struct sb *fs)
{
    /* texture coordinate sets the stages read */
    unsigned tcmask = 0;
    for (int i = 0; i < k->nstages; i++)
        if (k->st[i].tex && k->st[i].tci < k->ntc)
            tcmask |= 1u << k->st[i].tci;

    sbf(vs, "attribute vec4 a_pos;\nattribute vec4 a_diffuse;\nattribute vec4 a_specular;\n");
    for (int i = 0; i < D3D_MAX_TEXCOORDS; i++)
        if (tcmask & (1u << i))
            sbf(vs, "attribute vec4 a_tc%d;\nvarying vec2 v_tc%d;\n", i, i);
    sbf(vs, "uniform vec4 u_tl;\nuniform vec4 u_fog;\n");
    if (k->xyz)
        sbf(vs, "uniform mat4 u_mvp;\n");
    sbf(vs, "varying lowp vec4 v_diffuse;\nvarying lowp vec4 v_specular;\n");
    if (k->fog)
        sbf(vs, "varying mediump float v_fog;\n");
    sbf(vs, "void main() {\n");
    if (k->xyz) {
        sbf(vs, "  vec4 p = u_mvp * vec4(a_pos.xyz, 1.0);\n"
                "  gl_Position = vec4(p.x + p.w * u_tl.x, p.y - p.w * u_tl.y, 2.0 * p.z - p.w, p.w);\n"
                "  float fd = %s;\n", k->fogw ? "p.w" : "p.z / p.w");
    } else {
        sbf(vs, "  float w = a_pos.w > 0.0 ? 1.0 / a_pos.w : 1.0;\n"
                "  float z = clamp(a_pos.z, 0.0, 1.0);\n"
                "  gl_Position = vec4((a_pos.x * u_tl.x + u_tl.z) * w, (a_pos.y * u_tl.y + u_tl.w) * w,\n"
                "                     (z * 2.0 - 1.0) * w, w);\n"
                "  float fd = %s;\n", k->fogw ? "w" : "a_pos.z");
    }
    sbf(vs, "  v_diffuse = a_diffuse.bgra;\n  v_specular = a_specular.bgra;\n");
    for (int i = 0; i < D3D_MAX_TEXCOORDS; i++)
        if (tcmask & (1u << i))
            sbf(vs, "  v_tc%d = a_tc%d.xy;\n", i, i);
    switch (k->fog) {
    case FOG_VERTEX: sbf(vs, "  v_fog = a_specular.a;\n"); break;
    case FOG_LINEAR: sbf(vs, "  v_fog = clamp((u_fog.y - fd) * u_fog.w, 0.0, 1.0);\n"); break;
    case FOG_EXP: sbf(vs, "  v_fog = clamp(exp(-u_fog.z * fd), 0.0, 1.0);\n"); break;
    case FOG_EXP2: sbf(vs, "  float fe = u_fog.z * fd;\n  v_fog = clamp(exp(-fe * fe), 0.0, 1.0);\n"); break;
    default: break;
    }
    sbf(vs, "  gl_PointSize = 1.0;\n}\n");

    /* Texture coordinates need highp: UE1 surfaces span tens of texture
     * repeats, and mediump (fp16 on Mali) would put texels off by several
     * pixels. Colours and fog are fine at mediump. */
    sbf(fs, "#ifdef GL_FRAGMENT_PRECISION_HIGH\n#define TCP highp\n#else\n#define TCP mediump\n#endif\n"
            "precision mediump float;\n"
            "varying lowp vec4 v_diffuse;\nvarying lowp vec4 v_specular;\n"
            "uniform lowp vec4 u_tfactor;\nuniform vec3 u_fogcolor;\nuniform float u_alpharef;\n"
            "uniform vec4 u_lodbias;\n");
    for (int i = 0; i < D3D_MAX_TEXCOORDS; i++)
        if (tcmask & (1u << i))
            sbf(fs, "varying TCP vec2 v_tc%d;\n", i);
    for (int i = 0; i < k->nstages; i++)
        if (k->st[i].tex)
            sbf(fs, "uniform sampler2D u_tex%d;\n", i);
    if (k->fog)
        sbf(fs, "varying mediump float v_fog;\n");
    sbf(fs, "void main() {\n  vec4 cur = v_diffuse;\n  vec4 a1, a2;\n");
    static const char comp[] = "xyzw";
    for (int i = 0; i < k->nstages; i++) {
        const typeof(k->st[0]) *st = &k->st[i];
        int needs_tex = (op_uses(st->cop, 1) && arg_is_tex(st->ca1)) || (op_uses(st->cop, 2) && arg_is_tex(st->ca2)) ||
                        st->cop == D3DTOP_BLENDTEXTUREALPHA || st->cop == D3DTOP_BLENDTEXTUREALPHAPM ||
                        (st->aop != D3DTOP_DISABLE &&
                         ((op_uses(st->aop, 1) && arg_is_tex(st->aa1)) || (op_uses(st->aop, 2) && arg_is_tex(st->aa2)) ||
                          st->aop == D3DTOP_BLENDTEXTUREALPHA || st->aop == D3DTOP_BLENDTEXTUREALPHAPM));
        if (needs_tex) {
            if (st->tex && st->tci < k->ntc)
                sbf(fs, "  vec4 t%d = texture2D(u_tex%d, v_tc%d, u_lodbias.%c);\n", i, i, st->tci, comp[i]);
            else if (st->tex)
                sbf(fs, "  vec4 t%d = texture2D(u_tex%d, vec2(0.0), u_lodbias.%c);\n", i, i, comp[i]);
            else
                sbf(fs, "  vec4 t%d = vec4(0.0, 0.0, 0.0, 1.0);\n", i);
        }
        sbf(fs, "  {\n    a1 = ");
        arg_expr(fs, st->ca1, i);
        sbf(fs, ";\n    a2 = ");
        arg_expr(fs, st->ca2, i);
        sbf(fs, ";\n    vec3 c = ");
        op_expr(fs, st->cop, ".rgb", i);
        sbf(fs, ";\n");
        if (st->cop == D3DTOP_DOTPRODUCT3) {
            sbf(fs, "    float a = c.r;\n");
        } else if (st->aop == D3DTOP_DISABLE) {
            sbf(fs, "    float a = cur.a;\n");
        } else {
            sbf(fs, "    a1 = ");
            arg_expr(fs, st->aa1, i);
            sbf(fs, ";\n    a2 = ");
            arg_expr(fs, st->aa2, i);
            sbf(fs, ";\n    float a = ");
            int aop = st->aop;
            if (aop >= D3DTOP_MODULATEALPHA_ADDCOLOR && aop <= D3DTOP_MODULATEINVCOLOR_ADDALPHA)
                aop = D3DTOP_SELECTARG1;
            op_expr(fs, aop, ".a", i);
            sbf(fs, ";\n");
        }
        sbf(fs, "    cur = clamp(vec4(c, a), 0.0, 1.0);\n  }\n");
    }
    if (k->specular)
        sbf(fs, "  cur.rgb = clamp(cur.rgb + v_specular.rgb, 0.0, 1.0);\n");
    if (k->fog)
        sbf(fs, "  cur.rgb = mix(u_fogcolor, cur.rgb, v_fog);\n");
    if (k->alpha_func && k->alpha_func != D3DCMP_ALWAYS) {
        static const char *const cmp[] = { "", "false", "<", "==", "<=", ">", "!=", ">=", "true" };
        sbf(fs, "  float a8 = floor(cur.a * 255.0 + 0.5);\n");
        if (k->alpha_func == D3DCMP_NEVER)
            sbf(fs, "  discard;\n");
        else
            sbf(fs, "  if (!(a8 %s u_alpharef)) discard;\n", cmp[k->alpha_func]);
    }
    sbf(fs, "  gl_FragColor = cur;\n}\n");
}

static struct prog *prog_get(const struct prog_key *k)
{
    unsigned h = key_hash(k) % PROG_SLOTS;
    for (int i = 0; i < PROG_SLOTS; i++) {
        struct prog *p = &progs[(h + (unsigned)i) % PROG_SLOTS];
        if (p->used && !memcmp(&p->key, k, sizeof *k))
            return p->name ? p : NULL;
        if (!p->used) {
            struct sb vs, fs;
            vs.n = fs.n = 0;
            gen_shaders(k, &vs, &fs);
            memset(p, 0, sizeof *p);
            p->used = 1;
            p->key = *k;
            p->name = ddgl_compile_program(vs.buf, fs.buf, "d3d7");
            if (!p->name)
                return NULL;
            DEBUG("ddraw: new program %d (%d stages, fog %d, alpha test %d)", (int)((h + (unsigned)i) % PROG_SLOTS),
                  k->nstages, k->fog, k->alpha_func);
            ddgl_use_program(p->name);
            for (int s = 0; s < D3D_MAX_STAGES; s++) {
                char n[16];
                snprintf(n, sizeof n, "u_tex%d", s);
                GLint loc = ddgl.glGetUniformLocation(p->name, n);
                if (loc >= 0)
                    ddgl.glUniform1i(loc, s);
            }
            p->u_tl = ddgl.glGetUniformLocation(p->name, "u_tl");
            p->u_mvp = ddgl.glGetUniformLocation(p->name, "u_mvp");
            p->u_fog = ddgl.glGetUniformLocation(p->name, "u_fog");
            p->u_fogcolor = ddgl.glGetUniformLocation(p->name, "u_fogcolor");
            p->u_tfactor = ddgl.glGetUniformLocation(p->name, "u_tfactor");
            p->u_alpharef = ddgl.glGetUniformLocation(p->name, "u_alpharef");
            p->u_lodbias = ddgl.glGetUniformLocation(p->name, "u_lodbias");
            return p;
        }
    }
    ERR("ddraw: program cache full");
    return NULL;
}

/* ==================================================================== */
/* Batch                                                                 */
/* ==================================================================== */

static unsigned tex_generation;   /* bumped whenever texture contents change */

/* Per-frame counters, logged with RL_LOG=debug. */
static struct { unsigned frames, draws, gl_draws, verts, programs; } stats;
uint64_t dd_stat_upload_bytes;
uint64_t dd_stat_gl_bytes;

void d3d_stats_frame(void)
{
    if (++stats.frames < 300)
        return;
    if (rl_log_level >= RL_LOG_DEBUG) {
        float n = (float)stats.frames;
        DEBUG("ddraw: per frame (avg of %u): %.0f draws, %.0f GL draw calls, %.0f vertices, %.1f program changes, "
              "%.1f KB texture uploads; GL storage %.1f MB", stats.frames, stats.draws / n, stats.gl_draws / n,
              stats.verts / n, stats.programs / n, (float)dd_stat_upload_bytes / n / 1024.0f,
              (float)dd_stat_gl_bytes / 1048576.0f);
    }
    memset(&stats, 0, sizeof stats);
    dd_stat_upload_bytes = 0;
}

static struct {
    d3d_device *dev;
    struct d3d_fvf fvf;
    GLenum mode;
    uint8_t *vtx;
    size_t vcap, vbytes;
    int nverts;
    uint16_t *idx;
    int icap, nidx;
    GLuint vbo, ibo;
    /* derived state of the last flush */
    d3d_device *key_dev;
    DWORD key_fvf;
    unsigned key_texgen;
    int flushing;
    struct prog_key key;
    struct prog *prog;
} B;

static void build_key(d3d_device *dev, const struct d3d_fvf *f, struct prog_key *k)
{
    memset(k, 0, sizeof *k);
    k->xyz = f->pos_type == D3DFVF_XYZ;
    k->ntc = (uint8_t)f->ntex;
    for (int s = 0; s < D3D_MAX_STAGES; s++) {
        DWORD *t = dev->tss[s];
        if (t[D3DTSS_COLOROP] == D3DTOP_DISABLE || t[D3DTSS_COLOROP] > D3DTOP_DOTPRODUCT3)
            break;
        typeof(k->st[0]) *st = &k->st[s];
        st->cop = (uint8_t)t[D3DTSS_COLOROP];
        st->ca1 = (uint8_t)(op_uses(st->cop, 1) ? t[D3DTSS_COLORARG1] & 0x3f : 0);
        st->ca2 = (uint8_t)(op_uses(st->cop, 2) ? t[D3DTSS_COLORARG2] & 0x3f : 0);
        DWORD aop = t[D3DTSS_ALPHAOP];
        st->aop = (uint8_t)(aop > D3DTOP_DOTPRODUCT3 ? D3DTOP_DISABLE : aop);
        if (st->aop != D3DTOP_DISABLE) {
            st->aa1 = (uint8_t)(op_uses(st->aop, 1) ? t[D3DTSS_ALPHAARG1] & 0x3f : 0);
            st->aa2 = (uint8_t)(op_uses(st->aop, 2) ? t[D3DTSS_ALPHAARG2] & 0x3f : 0);
        }
        st->tci = (uint8_t)(t[D3DTSS_TEXCOORDINDEX] & 0x7);
        st->tex = dev->tex[s] && dd_surface_gltex(dev->tex[s]) ? 1 : 0;
        if (st->cop == D3DTOP_PREMODULATE || st->cop == D3DTOP_BUMPENVMAP || st->cop == D3DTOP_BUMPENVMAPLUMINANCE)
            FIXME("ddraw: texture op %d approximated", st->cop);
        k->nstages = (uint8_t)(s + 1);
    }
    DWORD *rs = dev->rs;
    if (rs[D3DRENDERSTATE_FOGENABLE]) {
        DWORD table = rs[D3DRENDERSTATE_FOGTABLEMODE];
        if (table >= D3DFOG_EXP && table <= D3DFOG_LINEAR) {
            k->fog = table == D3DFOG_LINEAR ? FOG_LINEAR : table == D3DFOG_EXP ? FOG_EXP : FOG_EXP2;
            k->fogw = dev->proj.m[2][3] != 0.0f;
        } else if (!k->xyz || rs[D3DRENDERSTATE_FOGVERTEXMODE] == D3DFOG_NONE) {
            k->fog = f->off_specular >= 0 ? FOG_VERTEX : FOG_NONE;
        } else {
            DWORD vm = rs[D3DRENDERSTATE_FOGVERTEXMODE];
            k->fog = vm == D3DFOG_LINEAR ? FOG_LINEAR : vm == D3DFOG_EXP ? FOG_EXP : FOG_EXP2;
            k->fogw = 1;
        }
    }
    if (rs[D3DRENDERSTATE_ALPHATESTENABLE] && rs[D3DRENDERSTATE_ALPHAFUNC] >= D3DCMP_NEVER &&
        rs[D3DRENDERSTATE_ALPHAFUNC] < D3DCMP_ALWAYS)
        k->alpha_func = (uint8_t)rs[D3DRENDERSTATE_ALPHAFUNC];
    k->specular = rs[D3DRENDERSTATE_SPECULARENABLE] && f->off_specular >= 0;
}

static GLenum gl_blend(DWORD b, int dst_alpha)
{
    switch (b) {
    case D3DBLEND_ZERO: return GL_ZERO;
    case D3DBLEND_ONE: return GL_ONE;
    case D3DBLEND_SRCCOLOR: return GL_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return GL_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return GL_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return dst_alpha ? GL_DST_ALPHA : GL_ONE;
    case D3DBLEND_INVDESTALPHA: return dst_alpha ? GL_ONE_MINUS_DST_ALPHA : GL_ZERO;
    case D3DBLEND_DESTCOLOR: return GL_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return GL_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE;
    }
}

static GLenum gl_cmp(DWORD f)
{
    static const GLenum t[] = { GL_LESS, GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
    return f <= 8 ? t[f] : GL_LEQUAL;
}

static GLint wrap_mode(DWORD a, int pot)
{
    if (!pot)
        return GL_CLAMP_TO_EDGE;
    switch (a) {
    case D3DTADDRESS_MIRROR: return GL_MIRRORED_REPEAT;
    case D3DTADDRESS_CLAMP: case D3DTADDRESS_BORDER: return GL_CLAMP_TO_EDGE;
    default: return GL_REPEAT;
    }
}

static void bind_stage_texture(d3d_device *dev, int s)
{
    struct dd_gltex *t = dd_surface_gltex(dev->tex[s]);
    if (!t)
        return;
    DWORD *ts = dev->tss[s];
    GLint mag = ts[D3DTSS_MAGFILTER] == D3DTFG_POINT ? GL_NEAREST : GL_LINEAR;
    int lin = ts[D3DTSS_MINFILTER] != D3DTFN_POINT;
    GLint min = lin ? GL_LINEAR : GL_NEAREST;
    int complete = t->gl_levels > 1 && t->defined == (1u << t->gl_levels) - 1;
    if (complete && ts[D3DTSS_MIPFILTER] == D3DTFP_POINT)
        min = lin ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST;
    else if (complete && ts[D3DTSS_MIPFILTER] == D3DTFP_LINEAR)
        min = lin ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR;
    int pot = ddgl_caps.npot || (!(t->w & (t->w - 1)) && !(t->h & (t->h - 1)));
    GLint ws = wrap_mode(ts[D3DTSS_ADDRESSU], pot), wt = wrap_mode(ts[D3DTSS_ADDRESSV], pot);
    int params = t->min_filter != min || t->mag_filter != mag || t->wrap_s != ws || t->wrap_t != wt;
    ddgl_bind_texture(s, t->name);
    if (params) {
        /* glTexParameteri acts on the active unit's texture. */
        ddgl_texture_for_update(t->name);
        if (t->min_filter != min)
            ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
        if (t->mag_filter != mag)
            ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
        if (t->wrap_s != ws)
            ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, ws);
        if (t->wrap_t != wt)
            ddgl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wt);
        t->min_filter = min;
        t->mag_filter = mag;
        t->wrap_s = ws;
        t->wrap_t = wt;
    }
}

static void set4(GLint loc, float *cache, const float *v, int *valid)
{
    if (loc < 0)
        return;
    if (*valid && !memcmp(cache, v, 16))
        return;
    memcpy(cache, v, 16);
    ddgl.glUniform4f(loc, v[0], v[1], v[2], v[3]);
}

static void apply_uniforms(d3d_device *dev, struct prog *p, int w, int h)
{
    DWORD *rs = dev->rs;
    int valid = p->valid;
    float tl[4];
    if (p->key.xyz) {
        tl[0] = 1.0f / (float)dev->vp.dwWidth;
        tl[1] = 1.0f / (float)dev->vp.dwHeight;
        tl[2] = tl[3] = 0;
        float m[16];
        /* world * view * projection, D3D row-vector order; uploading the
         * row-major array as a GL column-major matrix transposes it, which
         * turns v*M into M^T*v. */
        D3DMATRIX wv, wvp;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                float s = 0;
                for (int k = 0; k < 4; k++)
                    s += dev->world.m[i][k] * dev->view.m[k][j];
                wv.m[i][j] = s;
            }
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                float s = 0;
                for (int k = 0; k < 4; k++)
                    s += wv.m[i][k] * dev->proj.m[k][j];
                wvp.m[i][j] = s;
            }
        memcpy(m, &wvp, sizeof m);
        if (p->u_mvp >= 0 && (!valid || memcmp(p->mvp, m, sizeof m))) {
            memcpy(p->mvp, m, sizeof m);
            ddgl.glUniformMatrix4fv(p->u_mvp, 1, GL_FALSE, m);
        }
    } else {
        tl[0] = 2.0f / (float)w;
        tl[1] = -2.0f / (float)h;
        tl[2] = 1.0f / (float)w - 1.0f;
        tl[3] = 1.0f - 1.0f / (float)h;
    }
    set4(p->u_tl, p->tl, tl, &valid);
    if (p->key.fog) {
        float start = dw2f(rs[D3DRENDERSTATE_FOGSTART]), end = dw2f(rs[D3DRENDERSTATE_FOGEND]);
        float range = end - start;
        float fog[4] = { start, end, dw2f(rs[D3DRENDERSTATE_FOGDENSITY]), fabsf(range) > 1e-20f ? 1.0f / range : 1e20f };
        set4(p->u_fog, p->fog, fog, &valid);
        D3DCOLOR c = rs[D3DRENDERSTATE_FOGCOLOR];
        float fc[3] = { ((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f };
        if (p->u_fogcolor >= 0 && (!valid || memcmp(p->fogcolor, fc, sizeof fc))) {
            memcpy(p->fogcolor, fc, sizeof fc);
            ddgl.glUniform3f(p->u_fogcolor, fc[0], fc[1], fc[2]);
        }
    }
    D3DCOLOR tf = rs[D3DRENDERSTATE_TEXTUREFACTOR];
    float tfv[4] = { ((tf >> 16) & 255) / 255.0f, ((tf >> 8) & 255) / 255.0f, (tf & 255) / 255.0f, (tf >> 24) / 255.0f };
    set4(p->u_tfactor, p->tfactor, tfv, &valid);
    float aref = (float)(rs[D3DRENDERSTATE_ALPHAREF] & 0xff);
    if (p->u_alpharef >= 0 && (!valid || p->alpharef != aref)) {
        p->alpharef = aref;
        ddgl.glUniform1f(p->u_alpharef, aref);
    }
    float lb[4];
    for (int s = 0; s < 4; s++)
        lb[s] = s < D3D_MAX_STAGES ? dw2f(dev->tss[s][D3DTSS_MIPMAPLODBIAS]) : 0.0f;
    set4(p->u_lodbias, p->lodbias, lb, &valid);
    p->valid = 1;
}

/* Sets every GL state the batch needs (through the cache). Returns 0 if
 * nothing can be drawn. */
static int apply_state(d3d_device *dev, const struct d3d_fvf *f)
{
    dd_surface *rt = dev->rt;
    GLuint fbo = dd_surface_fbo(rt);
    if (!fbo)
        return 0;
    if (dev->derived_dirty || B.key_dev != dev || B.key_fvf != f->fvf || !B.prog || B.key_texgen != tex_generation) {
        build_key(dev, f, &B.key);
        struct prog *before = B.prog;
        B.prog = prog_get(&B.key);
        stats.programs += B.prog != before;
        B.key_dev = dev;
        B.key_fvf = f->fvf;
        B.key_texgen = tex_generation;
        dev->derived_dirty = 0;
    }
    struct prog *p = B.prog;
    if (!p)
        return 0;
    int w = (int)rt->desc.dwWidth, h = (int)rt->desc.dwHeight;
    DWORD *rs = dev->rs;
    ddgl_bind_fbo(fbo);
    D3DVIEWPORT7 *vp = &dev->vp;
    if (f->pos_type == D3DFVF_XYZ) {
        ddgl_viewport((int)vp->dwX, h - (int)(vp->dwY + vp->dwHeight), (int)vp->dwWidth, (int)vp->dwHeight);
        ddgl_depth_range(vp->dvMinZ, vp->dvMaxZ);
        ddgl_enable(DDGL_CAP_SCISSOR, 0);
    } else {
        ddgl_viewport(0, 0, w, h);
        ddgl_depth_range(0.0f, 1.0f);
        /* The rasterizer still clips to a viewport smaller than the target. */
        int full = vp->dwX == 0 && vp->dwY == 0 && (int)vp->dwWidth == w && (int)vp->dwHeight == h;
        ddgl_enable(DDGL_CAP_SCISSOR, !full);
        if (!full)
            ddgl_scissor((int)vp->dwX, h - (int)(vp->dwY + vp->dwHeight), (int)vp->dwWidth, (int)vp->dwHeight);
    }
    int depth = rs[D3DRENDERSTATE_ZENABLE] != D3DZB_FALSE && rt->fbo_depth;
    ddgl_enable(DDGL_CAP_DEPTH, depth);
    if (depth) {
        ddgl_depth_func(gl_cmp(rs[D3DRENDERSTATE_ZFUNC]));
        ddgl_depth_mask(rs[D3DRENDERSTATE_ZWRITEENABLE] != 0);
    }
    if (rs[D3DRENDERSTATE_ALPHABLENDENABLE]) {
        int dst_alpha = rt->fmt == DDFMT_ARGB8888 || rt->fmt == DDFMT_ARGB1555 || rt->fmt == DDFMT_ARGB4444;
        GLenum src, dst;
        if (rs[D3DRENDERSTATE_SRCBLEND] == D3DBLEND_BOTHSRCALPHA) {
            src = GL_SRC_ALPHA;
            dst = GL_ONE_MINUS_SRC_ALPHA;
        } else if (rs[D3DRENDERSTATE_SRCBLEND] == D3DBLEND_BOTHINVSRCALPHA) {
            src = GL_ONE_MINUS_SRC_ALPHA;
            dst = GL_SRC_ALPHA;
        } else {
            src = gl_blend(rs[D3DRENDERSTATE_SRCBLEND], dst_alpha);
            dst = gl_blend(rs[D3DRENDERSTATE_DESTBLEND], dst_alpha);
            if (dst == GL_SRC_ALPHA_SATURATE)
                dst = GL_ONE;
        }
        ddgl_enable(DDGL_CAP_BLEND, 1);
        ddgl_blend_func(src, dst);
    } else {
        ddgl_enable(DDGL_CAP_BLEND, 0);
    }
    DWORD cull = rs[D3DRENDERSTATE_CULLMODE];
    /* D3D's clockwise is on screen (y down); our y flip keeps the image
     * upright, so GL's window-space winding agrees with it. */
    ddgl_enable(DDGL_CAP_CULL, cull == D3DCULL_CW || cull == D3DCULL_CCW);
    if (cull == D3DCULL_CW)
        ddgl_cull_face(GL_BACK);
    else if (cull == D3DCULL_CCW)
        ddgl_cull_face(GL_FRONT);
    DWORD zbias = rs[D3DRENDERSTATE_ZBIAS];
    ddgl_enable(DDGL_CAP_POLYOFFSET, zbias != 0);
    if (zbias)
        ddgl_polygon_offset(-1.0f, -(float)(zbias > 16 ? 16 : zbias));
    ddgl_enable(DDGL_CAP_DITHER, rs[D3DRENDERSTATE_DITHERENABLE] != 0);
    ddgl_color_mask_all();
    ddgl_use_program(p->name);
    for (int s = 0; s < p->key.nstages; s++)
        if (p->key.st[s].tex)
            bind_stage_texture(dev, s);
    apply_uniforms(dev, p, w, h);
    return 1;
}

static void set_pointers(const struct d3d_fvf *f)
{
    unsigned mask = 1u << DDGL_ATTR_POS;
    GLsizei st = (GLsizei)f->stride;
    ddgl.glVertexAttribPointer(DDGL_ATTR_POS, f->pos_type == D3DFVF_XYZRHW ? 4 : 3, GL_FLOAT, GL_FALSE, st, (const void *)0);
    if (f->off_diffuse >= 0) {
        mask |= 1u << DDGL_ATTR_DIFFUSE;
        ddgl.glVertexAttribPointer(DDGL_ATTR_DIFFUSE, 4, GL_UNSIGNED_BYTE, GL_TRUE, st,
                                   (const void *)(intptr_t)f->off_diffuse);
    }
    if (f->off_specular >= 0) {
        mask |= 1u << DDGL_ATTR_SPECULAR;
        ddgl.glVertexAttribPointer(DDGL_ATTR_SPECULAR, 4, GL_UNSIGNED_BYTE, GL_TRUE, st,
                                   (const void *)(intptr_t)f->off_specular);
    }
    for (int i = 0; i < f->ntex; i++) {
        mask |= 1u << (DDGL_ATTR_TEX0 + i);
        ddgl.glVertexAttribPointer(DDGL_ATTR_TEX0 + i, f->dim_tex[i], GL_FLOAT, GL_FALSE, st,
                                   (const void *)(intptr_t)f->off_tex[i]);
    }
    ddgl_attribs(mask);
    /* Constant values of absent components (D3D: white diffuse, black
     * specular with alpha 1, so no vertex fog). */
    if (f->off_diffuse < 0)
        ddgl.glVertexAttrib4f(DDGL_ATTR_DIFFUSE, 1, 1, 1, 1);
    if (f->off_specular < 0)
        ddgl.glVertexAttrib4f(DDGL_ATTR_SPECULAR, 0, 0, 0, 1);
    for (int i = f->ntex; i < D3D_MAX_TEXCOORDS; i++)
        ddgl.glVertexAttrib4f(DDGL_ATTR_TEX0 + i, 0, 0, 0, 1);
}

void d3d_flush(void)
{
    if (!B.nverts)
        return;
    d3d_device *dev = B.dev;
    B.flushing = 1;
    if (B.nidx && apply_state(dev, &B.fvf)) {
        if (!B.vbo) {
            ddgl.glGenBuffers(1, &B.vbo);
            ddgl.glGenBuffers(1, &B.ibo);
        }
        ddgl_bind_array_buffer(B.vbo);
        ddgl.glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)B.vbytes, B.vtx, GL_STREAM_DRAW);
        ddgl_bind_element_buffer(B.ibo);
        ddgl.glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)B.nidx * 2, B.idx, GL_STREAM_DRAW);
        set_pointers(&B.fvf);
        ddgl.glDrawElements(B.mode, B.nidx, GL_UNSIGNED_SHORT, (const void *)0);
        stats.gl_draws++;
    }
    B.flushing = 0;
    B.nverts = 0;
    B.nidx = 0;
    B.vbytes = 0;
}

void d3d_draw_state_changed(d3d_device *dev)
{
    if (B.nverts && B.dev == dev)
        d3d_flush();
    dev->derived_dirty = 1;
}

void d3d_texture_changing(dd_surface *s)
{
    /* Managed textures are uploaded while a flush builds its state. */
    if (B.nverts && B.dev && !B.flushing)
        for (int i = 0; i < D3D_MAX_STAGES; i++)
            if (B.dev->tex[i] && B.dev->tex[i]->root == s->root) {
                d3d_flush();
                break;
            }
    /* A texture becoming usable (or changing completeness) changes the
     * program key and the sampler choice of later batches. */
    tex_generation++;
}

void d3d_surface_dying(dd_surface *s)
{
    if (B.nverts)
        d3d_flush();
}

void d3d_draw_device_gone(d3d_device *dev)
{
    if (B.dev == dev) {
        d3d_flush();
        B.dev = NULL;
    }
    if (B.key_dev == dev) {
        B.key_dev = NULL;
        B.prog = NULL;
    }
}

static int grow(void **p, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap)
        return 1;
    size_t n = *cap ? *cap : 4096;
    while (n < need)
        n *= 2;
    void *q = realloc(*p, n * elem);
    if (!q)
        return 0;
    *p = q;
    *cap = n;
    return 1;
}

static int prim_count(DWORD type, DWORD n)
{
    switch (type) {
    case D3DPT_POINTLIST: return (int)n;
    case D3DPT_LINELIST: return (int)(n / 2);
    case D3DPT_LINESTRIP: return n >= 2 ? (int)n - 1 : 0;
    case D3DPT_TRIANGLELIST: return (int)(n / 3);
    case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: return n >= 3 ? (int)n - 2 : 0;
    default: return -1;
    }
}

HRESULT d3d_draw(d3d_device *dev, DWORD type, const struct d3d_fvf *f, const uint8_t *verts, DWORD nverts,
                 const WORD *indices, DWORD nidx)
{
    if (f->pos_type == 0)
        return D3DERR_INVALIDVERTEXFORMAT;
    DWORD n = indices ? nidx : nverts;
    int prims = prim_count(type, n);
    if (prims < 0)
        return DDERR_INVALIDPARAMS;
    if (!prims || !nverts)
        return D3D_OK;
    if (nverts > 65535) {
        FIXME("ddraw: draw of %u vertices not supported", (unsigned)nverts);
        return DDERR_INVALIDPARAMS;
    }
    if (indices)
        for (DWORD i = 0; i < nidx; i++)
            if (indices[i] >= nverts)
                return DDERR_INVALIDPARAMS;
    if (ddgl_init())
        return D3D_OK;
    GLenum mode = type == D3DPT_POINTLIST ? GL_POINTS : (type == D3DPT_LINELIST || type == D3DPT_LINESTRIP) ? GL_LINES
                                                                                                           : GL_TRIANGLES;
    int nout = mode == GL_POINTS ? prims : mode == GL_LINES ? 2 * prims : 3 * prims;
    if (B.nverts && (B.dev != dev || B.fvf.fvf != f->fvf || B.mode != mode || B.nverts + (int)nverts > 65535))
        d3d_flush();
    if (!B.nverts) {
        B.dev = dev;
        B.fvf = *f;
        B.mode = mode;
    }
    size_t bytes = (size_t)nverts * f->stride;
    if (!grow((void **)&B.vtx, &B.vcap, B.vbytes + bytes, 1))
        return DDERR_OUTOFMEMORY;
    size_t icap = (size_t)B.icap;
    if (!grow((void **)&B.idx, &icap, (size_t)B.nidx + nout, sizeof(uint16_t)))
        return DDERR_OUTOFMEMORY;
    B.icap = (int)icap;
    memcpy(B.vtx + B.vbytes, verts, bytes);
    B.vbytes += bytes;
    unsigned base = (unsigned)B.nverts;
    uint16_t *o = B.idx + B.nidx;
#define IDX(i) ((uint16_t)(base + (indices ? indices[i] : (i))))
    switch (type) {
    case D3DPT_POINTLIST:
    case D3DPT_TRIANGLELIST:
    case D3DPT_LINELIST:
        for (int i = 0; i < nout; i++)
            o[i] = IDX(i);
        break;
    case D3DPT_LINESTRIP:
        for (int i = 0; i < prims; i++) {
            o[2 * i] = IDX(i);
            o[2 * i + 1] = IDX(i + 1);
        }
        break;
    case D3DPT_TRIANGLESTRIP:
        for (int i = 0; i < prims; i++) {
            /* odd triangles swap their first two vertices to keep the winding */
            o[3 * i] = IDX(i + (i & 1));
            o[3 * i + 1] = IDX(i + 1 - (i & 1));
            o[3 * i + 2] = IDX(i + 2);
        }
        break;
    case D3DPT_TRIANGLEFAN:
        for (int i = 0; i < prims; i++) {
            o[3 * i] = IDX(0);
            o[3 * i + 1] = IDX(i + 1);
            o[3 * i + 2] = IDX(i + 2);
        }
        break;
    }
#undef IDX
    B.nidx += nout;
    B.nverts += (int)nverts;
    stats.draws++;
    stats.verts += nverts;
    return D3D_OK;
}

/* ==================================================================== */
/* Clear                                                                 */
/* ==================================================================== */

void d3d_clear(d3d_device *dev, DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z)
{
    d3d_flush();
    dd_surface *rt = dev->rt;
    GLuint fbo = dd_surface_fbo(rt);
    if (!fbo || !(flags & (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER)))
        return;
    int h = (int)rt->desc.dwHeight;
    GLbitfield bits = 0;
    ddgl_bind_fbo(fbo);
    if (flags & D3DCLEAR_TARGET) {
        int has_alpha = rt->fmt == DDFMT_ARGB8888 || rt->fmt == DDFMT_ARGB1555 || rt->fmt == DDFMT_ARGB4444;
        ddgl_color_mask_all();
        ddgl.glClearColor(((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f, (color & 255) / 255.0f,
                          has_alpha ? (color >> 24) / 255.0f : 1.0f);
        bits |= GL_COLOR_BUFFER_BIT;
    }
    if ((flags & D3DCLEAR_ZBUFFER) && rt->fbo_depth) {
        ddgl_depth_mask(1);
        ddgl.glClearDepthf(z < 0 ? 0 : z > 1 ? 1 : z);
        bits |= GL_DEPTH_BUFFER_BIT;
    }
    if (!bits)
        return;
    /* Clears are limited to the viewport, and to the rectangles if any. */
    D3DRECT vr = { (LONG)dev->vp.dwX, (LONG)dev->vp.dwY, (LONG)(dev->vp.dwX + dev->vp.dwWidth),
                   (LONG)(dev->vp.dwY + dev->vp.dwHeight) };
    DWORD n = count ? count : 1;
    ddgl_enable(DDGL_CAP_SCISSOR, 1);
    for (DWORD i = 0; i < n; i++) {
        D3DRECT r = count ? rects[i] : vr;
        if (r.x1 < vr.x1) r.x1 = vr.x1;
        if (r.y1 < vr.y1) r.y1 = vr.y1;
        if (r.x2 > vr.x2) r.x2 = vr.x2;
        if (r.y2 > vr.y2) r.y2 = vr.y2;
        if (r.x2 <= r.x1 || r.y2 <= r.y1)
            continue;
        ddgl_scissor(r.x1, h - r.y2, r.x2 - r.x1, r.y2 - r.y1);
        ddgl.glClear(bits);
    }
}
