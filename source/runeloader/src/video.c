/* Host video and input (include/rl_video.h): one SDL2 window with a GLES2
 * context, the two ways frames reach it (software frames uploaded to a
 * texture and drawn as a letterboxed quad; Direct3D frames drawn by
 * ddraw.dll between rl_video_gl_begin and rl_video_gl_swap), frame dumps,
 * and host input as Windows-style events.
 *
 * Environment:
 *   RL_WINDOW=WxH          desktop window of that size (default: fullscreen
 *                          desktop mode)
 *   RL_VSYNC=0             no vsync (default on)
 *   RL_FILTER=nearest|linear  scaling filter (default linear)
 *   RL_RELMOUSE=1          relative mouse mode in a desktop window too
 *   RL_GL_DEPTH=n          depth bits of the default framebuffer (default
 *                          16; 0 for none)
 *   RL_SOFTCURSOR=0|1      draw the Windows cursor over software frames
 *                          (default: only when fullscreen, where the host
 *                          shows no pointer)
 *   RL_FRAMEDUMP=dir       write every RL_FRAMEDUMP_EVERY-th (default 30)
 *                          presented frame as dir/frame_NNNNN.ppm (binary
 *                          P6, top row first, NNNNN = frame number from 0)
 *   RL_INPUT_SCRIPT=file   scripted input, see below
 *
 * GL functions all come from SDL_GL_GetProcAddress (box64 forwards it to
 * the native driver); libGLESv2 is not linked.
 *
 * GL state: rl_video_present_frame binds framebuffer 0, sets the viewport,
 * disables blending, depth and stencil tests, culling and scissoring,
 * enables all colour writes, sets the clear colour to black, the blend
 * function (SRC_ALPHA, ONE_MINUS_SRC_ALPHA) and GL_UNPACK_ALIGNMENT, and
 * when done leaves program 0, GL_ARRAY_BUFFER 0, texture 0 on GL_TEXTURE0
 * (active) and vertex attribute arrays 0 and 1 disabled (their pointers
 * changed). rl_video_gl_begin binds framebuffer 0 and sets the viewport to
 * the letterbox rectangle; the first call after a swap also clears the
 * whole window to black, so the bars are black (restoring the scissor
 * test, colour mask and clear colour it found). It changes nothing else.
 * Either may follow the other at any time.
 *
 * The software cursor: when the game shows the Windows cursor over the
 * shown window (user32 reports it with rl_video_set_soft_cursor) and the
 * host draws no pointer of its own, software frames get an arrow drawn at
 * the cursor position. Direct3D frames do not: the game only uses
 * Direct3D fullscreen, where it hides the Windows cursor and draws its
 * own.
 *
 * Input script (RL_INPUT_SCRIPT): one event per line, '#' starts a comment;
 * <seconds> is the time since rl_video_init, events run in time order:
 *   <seconds> key <VK> down|up     a key; <VK> is a name (A..Z, 0..9, F1..F24,
 *                                  RETURN/ENTER, ESCAPE/ESC, SPACE, TAB,
 *                                  BACK/BACKSPACE, SHIFT, CONTROL/CTRL,
 *                                  MENU/ALT, LEFT, RIGHT, UP, DOWN, INSERT,
 *                                  DELETE, HOME, END, PRIOR/PGUP, NEXT/PGDN,
 *                                  NUMPAD0..9, CAPITAL, PAUSE, TILDE) or a
 *                                  number (decimal or 0x hex)
 *   <seconds> tap <VK>             down, then up 0.1 s later
 *   <seconds> mouse <dx> <dy>      relative motion in window pixels
 *   <seconds> button left|right|middle down|up
 *   <seconds> wheel <n>            n notches, positive away from the user
 *   <seconds> screenshot           dump the next presented frame
 *   <seconds> quit                 as if the window were closed */
#include "user32_private.h"

#define GL_GLES_PROTOTYPES 0
#include <GLES2/gl2.h>
#include <SDL.h>

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

/* Every entry point realigns the stack: game code calls us with only 4-byte
 * alignment and SDL, Mesa and the GL drivers use SSE on 16-byte aligned stack
 * slots. -mstackrealign alone only realigns frames that need it for their
 * own locals, not for the calls they make. */
#define ENTRY __attribute__((force_align_arg_pointer))

/* ==================================================================== */
/* GL entry points                                                       */
/* ==================================================================== */

#define GL_FUNCS(X)                                                         \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                              \
    X(PFNGLATTACHSHADERPROC, glAttachShader)                                \
    X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation)                    \
    X(PFNGLBINDBUFFERPROC, glBindBuffer)                                    \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                          \
    X(PFNGLBINDTEXTUREPROC, glBindTexture)                                  \
    X(PFNGLBLENDFUNCPROC, glBlendFunc)                                      \
    X(PFNGLBUFFERDATAPROC, glBufferData)                                    \
    X(PFNGLCLEARPROC, glClear)                                              \
    X(PFNGLCLEARCOLORPROC, glClearColor)                                    \
    X(PFNGLCOLORMASKPROC, glColorMask)                                      \
    X(PFNGLCOMPILESHADERPROC, glCompileShader)                              \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                              \
    X(PFNGLCREATESHADERPROC, glCreateShader)                                \
    X(PFNGLDELETESHADERPROC, glDeleteShader)                                \
    X(PFNGLDISABLEPROC, glDisable)                                          \
    X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray)        \
    X(PFNGLDRAWARRAYSPROC, glDrawArrays)                                    \
    X(PFNGLENABLEPROC, glEnable)                                            \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)          \
    X(PFNGLGENBUFFERSPROC, glGenBuffers)                                    \
    X(PFNGLGENTEXTURESPROC, glGenTextures)                                  \
    X(PFNGLGETBOOLEANVPROC, glGetBooleanv)                                  \
    X(PFNGLGETERRORPROC, glGetError)                                        \
    X(PFNGLGETFLOATVPROC, glGetFloatv)                                      \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                      \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                        \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                  \
    X(PFNGLGETSTRINGPROC, glGetString)                                      \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                    \
    X(PFNGLISENABLEDPROC, glIsEnabled)                                      \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                  \
    X(PFNGLPIXELSTOREIPROC, glPixelStorei)                                  \
    X(PFNGLREADPIXELSPROC, glReadPixels)                                    \
    X(PFNGLSHADERSOURCEPROC, glShaderSource)                                \
    X(PFNGLTEXIMAGE2DPROC, glTexImage2D)                                    \
    X(PFNGLTEXPARAMETERIPROC, glTexParameteri)                              \
    X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D)                              \
    X(PFNGLUNIFORM1FPROC, glUniform1f)                                      \
    X(PFNGLUNIFORM1IPROC, glUniform1i)                                      \
    X(PFNGLUSEPROGRAMPROC, glUseProgram)                                    \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                  \
    X(PFNGLVIEWPORTPROC, glViewport)

static struct {
#define X(type, name) type name;
    GL_FUNCS(X)
#undef X
} gl;

/* ==================================================================== */
/* State                                                                 */
/* ==================================================================== */

#define EVQ_SIZE 512

struct script_ev { double t; struct rl_input_event ev; int screenshot; };

static struct {
    int ready, failed;
    SDL_Window *window;
    SDL_GLContext ctx;
    int fullscreen;
    int w, h;                   /* drawable size */
    int rel_wanted, rel_on;
    int filter_nearest;
    /* GL objects */
    GLuint prog, tex, vbo, cursor_tex;
    GLint u_swap, u_tex, u_alpha;
    int tex_w, tex_h, tex_bpp;
    uint8_t *stage;
    size_t stage_size;
    int gl_frame_open;          /* rl_video_gl_begin since the last swap */
    /* software cursor: wanted by user32, position in game pixels */
    int soft_cursor;            /* -1 auto (fullscreen only), 0 off, 1 on */
    int cursor_shown, cursor_x, cursor_y;
    /* last frame size (letterbox) and the game's cursor space */
    int frame_w, frame_h, space_w, space_h;
    double mouse_x, mouse_y;    /* scripted absolute position, game pixels */
    /* events */
    struct rl_input_event q[EVQ_SIZE];
    int qhead, qtail;
    BYTE keys[256];
    /* script */
    struct script_ev *script;
    int nscript, script_pos;
    Uint64 t0;
    /* frame dumps */
    const char *dump_dir;
    int dump_every;
    unsigned frame_no;
    int shot_pending;
    uint8_t *dump_buf;
    size_t dump_size;
} V;

ENTRY int rl_video_ready(void) { return V.ready; }

ENTRY void rl_video_default_size(int *w, int *h)
{
    const char *env = getenv("RL_WINDOW");
    int x, y;
    if (env && sscanf(env, "%dx%d", &x, &y) == 2 && x > 0 && y > 0) {
        *w = x;
        *h = y;
    } else {
        *w = 640;
        *h = 480;
    }
}

ENTRY void rl_video_size(int *w, int *h)
{
    if (V.ready) {
        *w = V.w;
        *h = V.h;
    } else {
        rl_video_default_size(w, h);
    }
}

/* ==================================================================== */
/* Input script                                                          */
/* ==================================================================== */

static int vk_from_name(const char *s)
{
    static const struct { const char *name; int vk; } names[] = {
        { "RETURN", VK_RETURN }, { "ENTER", VK_RETURN }, { "ESCAPE", VK_ESCAPE }, { "ESC", VK_ESCAPE },
        { "SPACE", VK_SPACE }, { "TAB", VK_TAB }, { "BACK", VK_BACK }, { "BACKSPACE", VK_BACK },
        { "SHIFT", VK_SHIFT }, { "CONTROL", VK_CONTROL }, { "CTRL", VK_CONTROL }, { "MENU", VK_MENU },
        { "ALT", VK_MENU }, { "LEFT", VK_LEFT }, { "RIGHT", VK_RIGHT }, { "UP", VK_UP }, { "DOWN", VK_DOWN },
        { "INSERT", VK_INSERT }, { "DELETE", VK_DELETE }, { "HOME", VK_HOME }, { "END", VK_END },
        { "PRIOR", VK_PRIOR }, { "PGUP", VK_PRIOR }, { "NEXT", VK_NEXT }, { "PGDN", VK_NEXT },
        { "CAPITAL", VK_CAPITAL }, { "PAUSE", VK_PAUSE }, { "TILDE", VK_OEM_3 },
        { "LSHIFT", VK_LSHIFT }, { "RSHIFT", VK_RSHIFT },
    };
    if (isdigit((unsigned char)s[0]) && s[1])
        return (int)strtol(s, NULL, 0);
    if ((isalpha((unsigned char)s[0]) || isdigit((unsigned char)s[0])) && !s[1])
        return toupper((unsigned char)s[0]);
    if ((s[0] == 'F' || s[0] == 'f') && isdigit((unsigned char)s[1])) {
        int n = atoi(s + 1);
        if (n >= 1 && n <= 24)
            return VK_F1 + n - 1;
    }
    if (!strncasecmp(s, "NUMPAD", 6) && isdigit((unsigned char)s[6]))
        return VK_NUMPAD0 + (s[6] - '0');
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcasecmp(s, names[i].name))
            return names[i].vk;
    return 0;
}

static void script_add(double t, const struct rl_input_event *ev, int shot)
{
    V.script = realloc(V.script, (size_t)(V.nscript + 1) * sizeof *V.script);
    V.script[V.nscript].t = t;
    V.script[V.nscript].ev = *ev;
    V.script[V.nscript].screenshot = shot;
    V.nscript++;
}

static int script_cmp(const void *a, const void *b)
{
    const struct script_ev *x = a, *y = b;
    if (x->t < y->t) return -1;
    if (x->t > y->t) return 1;
    return x < y ? -1 : x > y;
}

static void load_script(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        ERR("RL_INPUT_SCRIPT %s: %s", path, strerror(errno));
        return;
    }
    char line[256];
    int lineno = 0;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        char *hash = strchr(line, '#');
        if (hash)
            *hash = 0;
        char cmd[32] = "", a1[32] = "", a2[32] = "";
        double t;
        int n = sscanf(line, "%lf %31s %31s %31s", &t, cmd, a1, a2);
        if (n <= 0)
            continue;
        if (n < 2)
            goto bad;
        struct rl_input_event ev;
        memset(&ev, 0, sizeof ev);
        if (!strcasecmp(cmd, "key") || !strcasecmp(cmd, "tap")) {
            int tap = !strcasecmp(cmd, "tap");
            ev.type = RL_IN_KEY;
            ev.vk = vk_from_name(a1);
            if (!ev.vk || (!tap && n < 4))
                goto bad;
            ev.down = tap || !strcasecmp(a2, "down");
            script_add(t, &ev, 0);
            if (tap) {
                ev.down = 0;
                script_add(t + 0.1, &ev, 0);
            }
        } else if (!strcasecmp(cmd, "mouse")) {
            if (n < 4)
                goto bad;
            ev.type = RL_IN_MOUSE_MOVE;
            ev.dx = atoi(a1);
            ev.dy = atoi(a2);
            script_add(t, &ev, 0);
        } else if (!strcasecmp(cmd, "button")) {
            if (n < 4)
                goto bad;
            ev.type = RL_IN_MOUSE_BUTTON;
            ev.button = !strcasecmp(a1, "right") ? 1 : !strcasecmp(a1, "middle") ? 2 : 0;
            ev.down = !strcasecmp(a2, "down");
            script_add(t, &ev, 0);
        } else if (!strcasecmp(cmd, "wheel")) {
            if (n < 3)
                goto bad;
            ev.type = RL_IN_MOUSE_WHEEL;
            ev.wheel = atoi(a1);
            script_add(t, &ev, 0);
        } else if (!strcasecmp(cmd, "screenshot")) {
            script_add(t, &ev, 1);
        } else if (!strcasecmp(cmd, "quit")) {
            ev.type = RL_IN_QUIT;
            script_add(t, &ev, 0);
        } else {
            goto bad;
        }
        continue;
    bad:
        ERR("RL_INPUT_SCRIPT %s:%d: cannot parse \"%s\"", path, lineno, line);
    }
    fclose(f);
    qsort(V.script, (size_t)V.nscript, sizeof *V.script, script_cmp);
    INFO("input script %s: %d events", path, V.nscript);
}

/* Milliseconds since an arbitrary start. Not SDL_GetTicks64: box64's
 * 32-bit mode does not forward it to the native SDL. */
static Uint64 ticks_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (Uint64)ts.tv_sec * 1000u + (Uint64)(ts.tv_nsec / 1000000);
}

static double now_s(void)
{
    return (double)(ticks_ms() - V.t0) / 1000.0;
}

/* The next due scripted event, if any. */
static int script_take(struct rl_input_event *ev)
{
    while (V.script_pos < V.nscript && V.script[V.script_pos].t <= now_s()) {
        struct script_ev *s = &V.script[V.script_pos++];
        if (s->screenshot) {
            V.shot_pending = 1;
            continue;
        }
        *ev = s->ev;
        if (ev->type == RL_IN_KEY) {
            ev->repeat = ev->down && V.keys[ev->vk & 0xff];
            V.keys[ev->vk & 0xff] = (BYTE)ev->down;
        } else if (ev->type == RL_IN_MOUSE_MOVE) {
            V.mouse_x += ev->dx;
            V.mouse_y += ev->dy;
            if (V.space_w > 0) {
                if (V.mouse_x < 0) V.mouse_x = 0;
                if (V.mouse_x > V.space_w - 1) V.mouse_x = V.space_w - 1;
                if (V.mouse_y < 0) V.mouse_y = 0;
                if (V.mouse_y > V.space_h - 1) V.mouse_y = V.space_h - 1;
            }
        }
        ev->x = (int)V.mouse_x;
        ev->y = (int)V.mouse_y;
        return 1;
    }
    return 0;
}

static int script_wait_ms(void)
{
    if (V.script_pos >= V.nscript)
        return -1;
    double d = V.script[V.script_pos].t - now_s();
    return d <= 0 ? 0 : (int)(d * 1000.0) + 1;
}

/* ==================================================================== */
/* SDL events                                                            */
/* ==================================================================== */

/* SDL scancode -> Windows VK and PC set-1 scan code (0xE0xx extended). */
static void map_key(SDL_Scancode sc, int *vk, int *scan)
{
    static const struct { SDL_Scancode sdl; BYTE vk; WORD scan; } keys[] = {
        { SDL_SCANCODE_ESCAPE, VK_ESCAPE, 0x01 }, { SDL_SCANCODE_1, '1', 0x02 }, { SDL_SCANCODE_2, '2', 0x03 },
        { SDL_SCANCODE_3, '3', 0x04 }, { SDL_SCANCODE_4, '4', 0x05 }, { SDL_SCANCODE_5, '5', 0x06 },
        { SDL_SCANCODE_6, '6', 0x07 }, { SDL_SCANCODE_7, '7', 0x08 }, { SDL_SCANCODE_8, '8', 0x09 },
        { SDL_SCANCODE_9, '9', 0x0A }, { SDL_SCANCODE_0, '0', 0x0B }, { SDL_SCANCODE_MINUS, VK_OEM_MINUS, 0x0C },
        { SDL_SCANCODE_EQUALS, VK_OEM_PLUS, 0x0D }, { SDL_SCANCODE_BACKSPACE, VK_BACK, 0x0E },
        { SDL_SCANCODE_TAB, VK_TAB, 0x0F }, { SDL_SCANCODE_Q, 'Q', 0x10 }, { SDL_SCANCODE_W, 'W', 0x11 },
        { SDL_SCANCODE_E, 'E', 0x12 }, { SDL_SCANCODE_R, 'R', 0x13 }, { SDL_SCANCODE_T, 'T', 0x14 },
        { SDL_SCANCODE_Y, 'Y', 0x15 }, { SDL_SCANCODE_U, 'U', 0x16 }, { SDL_SCANCODE_I, 'I', 0x17 },
        { SDL_SCANCODE_O, 'O', 0x18 }, { SDL_SCANCODE_P, 'P', 0x19 }, { SDL_SCANCODE_LEFTBRACKET, VK_OEM_4, 0x1A },
        { SDL_SCANCODE_RIGHTBRACKET, VK_OEM_6, 0x1B }, { SDL_SCANCODE_RETURN, VK_RETURN, 0x1C },
        { SDL_SCANCODE_LCTRL, VK_CONTROL, 0x1D }, { SDL_SCANCODE_A, 'A', 0x1E }, { SDL_SCANCODE_S, 'S', 0x1F },
        { SDL_SCANCODE_D, 'D', 0x20 }, { SDL_SCANCODE_F, 'F', 0x21 }, { SDL_SCANCODE_G, 'G', 0x22 },
        { SDL_SCANCODE_H, 'H', 0x23 }, { SDL_SCANCODE_J, 'J', 0x24 }, { SDL_SCANCODE_K, 'K', 0x25 },
        { SDL_SCANCODE_L, 'L', 0x26 }, { SDL_SCANCODE_SEMICOLON, VK_OEM_1, 0x27 },
        { SDL_SCANCODE_APOSTROPHE, VK_OEM_7, 0x28 }, { SDL_SCANCODE_GRAVE, VK_OEM_3, 0x29 },
        { SDL_SCANCODE_LSHIFT, VK_SHIFT, 0x2A }, { SDL_SCANCODE_BACKSLASH, VK_OEM_5, 0x2B },
        { SDL_SCANCODE_Z, 'Z', 0x2C }, { SDL_SCANCODE_X, 'X', 0x2D }, { SDL_SCANCODE_C, 'C', 0x2E },
        { SDL_SCANCODE_V, 'V', 0x2F }, { SDL_SCANCODE_B, 'B', 0x30 }, { SDL_SCANCODE_N, 'N', 0x31 },
        { SDL_SCANCODE_M, 'M', 0x32 }, { SDL_SCANCODE_COMMA, VK_OEM_COMMA, 0x33 },
        { SDL_SCANCODE_PERIOD, VK_OEM_PERIOD, 0x34 }, { SDL_SCANCODE_SLASH, VK_OEM_2, 0x35 },
        { SDL_SCANCODE_RSHIFT, VK_SHIFT, 0x36 }, { SDL_SCANCODE_KP_MULTIPLY, VK_MULTIPLY, 0x37 },
        { SDL_SCANCODE_LALT, VK_MENU, 0x38 }, { SDL_SCANCODE_SPACE, VK_SPACE, 0x39 },
        { SDL_SCANCODE_CAPSLOCK, VK_CAPITAL, 0x3A }, { SDL_SCANCODE_F1, VK_F1, 0x3B },
        { SDL_SCANCODE_F2, VK_F1 + 1, 0x3C }, { SDL_SCANCODE_F3, VK_F1 + 2, 0x3D },
        { SDL_SCANCODE_F4, VK_F1 + 3, 0x3E }, { SDL_SCANCODE_F5, VK_F1 + 4, 0x3F },
        { SDL_SCANCODE_F6, VK_F1 + 5, 0x40 }, { SDL_SCANCODE_F7, VK_F1 + 6, 0x41 },
        { SDL_SCANCODE_F8, VK_F1 + 7, 0x42 }, { SDL_SCANCODE_F9, VK_F1 + 8, 0x43 },
        { SDL_SCANCODE_F10, VK_F1 + 9, 0x44 }, { SDL_SCANCODE_NUMLOCKCLEAR, VK_NUMLOCK, 0x45 },
        { SDL_SCANCODE_SCROLLLOCK, VK_SCROLL, 0x46 }, { SDL_SCANCODE_KP_7, VK_NUMPAD0 + 7, 0x47 },
        { SDL_SCANCODE_KP_8, VK_NUMPAD0 + 8, 0x48 }, { SDL_SCANCODE_KP_9, VK_NUMPAD0 + 9, 0x49 },
        { SDL_SCANCODE_KP_MINUS, VK_SUBTRACT, 0x4A }, { SDL_SCANCODE_KP_4, VK_NUMPAD0 + 4, 0x4B },
        { SDL_SCANCODE_KP_5, VK_NUMPAD0 + 5, 0x4C }, { SDL_SCANCODE_KP_6, VK_NUMPAD0 + 6, 0x4D },
        { SDL_SCANCODE_KP_PLUS, VK_ADD, 0x4E }, { SDL_SCANCODE_KP_1, VK_NUMPAD0 + 1, 0x4F },
        { SDL_SCANCODE_KP_2, VK_NUMPAD0 + 2, 0x50 }, { SDL_SCANCODE_KP_3, VK_NUMPAD0 + 3, 0x51 },
        { SDL_SCANCODE_KP_0, VK_NUMPAD0, 0x52 }, { SDL_SCANCODE_KP_PERIOD, VK_DECIMAL, 0x53 },
        { SDL_SCANCODE_NONUSBACKSLASH, VK_OEM_102, 0x56 }, { SDL_SCANCODE_F11, VK_F1 + 10, 0x57 },
        { SDL_SCANCODE_F12, VK_F1 + 11, 0x58 }, { SDL_SCANCODE_KP_ENTER, VK_RETURN, 0xE01C },
        { SDL_SCANCODE_RCTRL, VK_CONTROL, 0xE01D }, { SDL_SCANCODE_KP_DIVIDE, VK_DIVIDE, 0xE035 },
        { SDL_SCANCODE_PRINTSCREEN, VK_SNAPSHOT, 0xE037 }, { SDL_SCANCODE_RALT, VK_MENU, 0xE038 },
        { SDL_SCANCODE_PAUSE, VK_PAUSE, 0x45 }, { SDL_SCANCODE_HOME, VK_HOME, 0xE047 },
        { SDL_SCANCODE_UP, VK_UP, 0xE048 }, { SDL_SCANCODE_PAGEUP, VK_PRIOR, 0xE049 },
        { SDL_SCANCODE_LEFT, VK_LEFT, 0xE04B }, { SDL_SCANCODE_RIGHT, VK_RIGHT, 0xE04D },
        { SDL_SCANCODE_END, VK_END, 0xE04F }, { SDL_SCANCODE_DOWN, VK_DOWN, 0xE050 },
        { SDL_SCANCODE_PAGEDOWN, VK_NEXT, 0xE051 }, { SDL_SCANCODE_INSERT, VK_INSERT, 0xE052 },
        { SDL_SCANCODE_DELETE, VK_DELETE, 0xE053 }, { SDL_SCANCODE_LGUI, VK_LWIN, 0xE05B },
        { SDL_SCANCODE_RGUI, VK_RWIN, 0xE05C }, { SDL_SCANCODE_APPLICATION, VK_APPS, 0xE05D },
        { SDL_SCANCODE_F13, VK_F1 + 12, 0x64 }, { SDL_SCANCODE_F14, VK_F1 + 13, 0x65 },
        { SDL_SCANCODE_F15, VK_F1 + 14, 0x66 },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (keys[i].sdl == sc) {
            *vk = keys[i].vk;
            *scan = keys[i].scan;
            return;
        }
    *vk = 0;
    *scan = 0;
}

static void letterbox(int fw, int fh, int *x, int *y, int *w, int *h)
{
    if (fw <= 0 || fh <= 0) {
        *x = *y = 0;
        *w = V.w;
        *h = V.h;
        return;
    }
    /* scale = min(W/fw, H/fh), in integers */
    if ((int64_t)V.w * fh <= (int64_t)V.h * fw) {
        *w = V.w;
        *h = (int)((int64_t)V.w * fh / fw);
    } else {
        *h = V.h;
        *w = (int)((int64_t)V.h * fw / fh);
    }
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
    *x = (V.w - *w) / 2;
    *y = (V.h - *h) / 2;
}

/* Host pointer position (window coordinates) to game pixels. */
static void map_pointer(int wx, int wy, int *gx, int *gy)
{
    int ww = 1, wh = 1;
    SDL_GetWindowSize(V.window, &ww, &wh);
    double px = (double)wx * V.w / (ww > 0 ? ww : 1), py = (double)wy * V.h / (wh > 0 ? wh : 1);
    int fw = V.frame_w ? V.frame_w : V.space_w, fh = V.frame_h ? V.frame_h : V.space_h;
    int lx, ly, lw, lh;
    letterbox(fw, fh, &lx, &ly, &lw, &lh);
    int sw = V.space_w > 0 ? V.space_w : (fw > 0 ? fw : V.w), sh = V.space_h > 0 ? V.space_h : (fh > 0 ? fh : V.h);
    double gxf = (px - lx) * sw / lw, gyf = (py - ly) * sh / lh;
    if (gxf < 0) gxf = 0;
    if (gyf < 0) gyf = 0;
    if (gxf > sw - 1) gxf = sw - 1;
    if (gyf > sh - 1) gyf = sh - 1;
    *gx = (int)gxf;
    *gy = (int)gyf;
}

static void apply_relative(void)
{
    int on = V.rel_wanted && (V.fullscreen || (getenv("RL_RELMOUSE") && atoi(getenv("RL_RELMOUSE"))));
    if (on != V.rel_on) {
        if (SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE))
            DEBUG("SDL_SetRelativeMouseMode(%d): %s", on, SDL_GetError());
        V.rel_on = on;
    }
    SDL_ShowCursor(V.rel_wanted || V.fullscreen ? SDL_DISABLE : SDL_ENABLE);
}

ENTRY void rl_video_set_relative_mouse(int on)
{
    V.rel_wanted = on;
    if (V.ready)
        apply_relative();
}

/* Converts one SDL event; returns 1 if it produced ev. */
static int convert(const SDL_Event *e, struct rl_input_event *ev)
{
    memset(ev, 0, sizeof *ev);
    switch (e->type) {
    case SDL_KEYDOWN: case SDL_KEYUP: {
        int vk, scan;
        map_key(e->key.keysym.scancode, &vk, &scan);
        if (!vk)
            return 0;
        ev->type = RL_IN_KEY;
        ev->vk = vk;
        ev->scancode = scan;
        ev->down = e->type == SDL_KEYDOWN;
        ev->repeat = e->key.repeat;
        V.keys[vk] = (BYTE)ev->down;
        return 1;
    }
    case SDL_MOUSEMOTION:
        ev->type = RL_IN_MOUSE_MOVE;
        ev->dx = e->motion.xrel;
        ev->dy = e->motion.yrel;
        map_pointer(e->motion.x, e->motion.y, &ev->x, &ev->y);
        return ev->dx || ev->dy || !V.rel_on;
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: {
        int b = e->button.button;
        if (b != SDL_BUTTON_LEFT && b != SDL_BUTTON_RIGHT && b != SDL_BUTTON_MIDDLE)
            return 0;
        ev->type = RL_IN_MOUSE_BUTTON;
        ev->button = b == SDL_BUTTON_LEFT ? 0 : b == SDL_BUTTON_RIGHT ? 1 : 2;
        ev->down = e->type == SDL_MOUSEBUTTONDOWN;
        V.keys[ev->button == 0 ? VK_LBUTTON : ev->button == 1 ? VK_RBUTTON : VK_MBUTTON] = (BYTE)ev->down;
        map_pointer(e->button.x, e->button.y, &ev->x, &ev->y);
        return 1;
    }
    case SDL_MOUSEWHEEL: {
        int n = e->wheel.y;
        if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
            n = -n;
        if (!n)
            return 0;
        ev->type = RL_IN_MOUSE_WHEEL;
        ev->wheel = n;
        return 1;
    }
    case SDL_QUIT:
        ev->type = RL_IN_QUIT;
        return 1;
    case SDL_WINDOWEVENT:
        switch (e->window.event) {
        case SDL_WINDOWEVENT_FOCUS_GAINED: case SDL_WINDOWEVENT_FOCUS_LOST:
            ev->type = RL_IN_FOCUS;
            ev->down = e->window.event == SDL_WINDOWEVENT_FOCUS_GAINED;
            if (!ev->down)
                memset(V.keys, 0, sizeof V.keys);
            return 1;
        case SDL_WINDOWEVENT_SIZE_CHANGED: case SDL_WINDOWEVENT_RESIZED:
            SDL_GL_GetDrawableSize(V.window, &V.w, &V.h);
            return 0;
        }
        return 0;
    }
    return 0;
}

ENTRY int rl_video_poll(struct rl_input_event *ev)
{
    if (!V.ready)
        return 0;
    if (script_take(ev))
        return 1;
    SDL_Event e;
    while (SDL_PollEvent(&e))
        if (convert(&e, ev))
            return 1;
    return 0;
}

ENTRY int rl_video_wait(struct rl_input_event *ev, int timeout_ms)
{
    if (!V.ready) {
        if (timeout_ms > 0)
            SDL_Delay((Uint32)(timeout_ms > 100 ? 100 : timeout_ms));
        return 0;
    }
    Uint64 end = ticks_ms() + (Uint64)(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        if (rl_video_poll(ev))
            return 1;
        int left = timeout_ms < 0 ? 1000 : (int)(end - ticks_ms());
        if (timeout_ms >= 0 && (int64_t)(end - ticks_ms()) <= 0)
            return 0;
        int s = script_wait_ms();
        if (s >= 0 && s < left)
            left = s;
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, left > 0 ? left : 1) && convert(&e, ev))
            return 1;
    }
}

ENTRY void rl_video_wake(void)
{
    if (!V.ready)
        return;
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = SDL_USEREVENT;
    SDL_PushEvent(&e);
}

ENTRY void rl_video_set_cursor_space(int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    if (!V.space_w) {
        V.mouse_x = w / 2;
        V.mouse_y = h / 2;
    }
    V.space_w = w;
    V.space_h = h;
}

ENTRY int rl_video_key_down(int vk)
{
    return vk >= 0 && vk < 256 && V.keys[vk];
}

/* ==================================================================== */
/* GL setup                                                              */
/* ==================================================================== */

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = gl.glCreateShader(type);
    gl.glShaderSource(s, 1, &src, NULL);
    gl.glCompileShader(s);
    GLint ok = 0;
    gl.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        gl.glGetShaderInfoLog(s, sizeof log, NULL, log);
        ERR("GLES2 shader: %s", log);
    }
    return s;
}

/* The standard Windows arrow; 'X' black, '.' white, hot spot at the tip. */
static const char *const cursor_art[] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ",
    "X....X      ", "X.....X     ", "X......X    ", "X.......X   ", "X........X  ",
    "X.....XXXXX ", "X..X..X     ", "X.X X..X    ", "XX  X..X    ", "X    X..X   ",
    "     X..X   ", "      X..X  ", "      X..X  ", "       XX   ",
};
#define CURSOR_W 12
#define CURSOR_H 19

static void cursor_setup(void)
{
    uint8_t px[CURSOR_W * CURSOR_H * 4];
    for (int y = 0; y < CURSOR_H; y++)
        for (int x = 0; x < CURSOR_W; x++) {
            char c = cursor_art[y][x];
            uint8_t *p = px + (y * CURSOR_W + x) * 4;
            p[0] = p[1] = p[2] = c == '.' ? 255 : 0;
            p[3] = c == ' ' ? 0 : 255;
        }
    gl.glGenTextures(1, &V.cursor_tex);
    gl.glBindTexture(GL_TEXTURE_2D, V.cursor_tex);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, CURSOR_W, CURSOR_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

ENTRY void rl_video_set_soft_cursor(int shown, int x, int y)
{
    V.cursor_shown = shown;
    V.cursor_x = x;
    V.cursor_y = y;
}

static int soft_cursor_active(void)
{
    if (!V.cursor_shown || !V.cursor_tex)
        return 0;
    return V.soft_cursor < 0 ? V.fullscreen : V.soft_cursor;
}

/* Draws the arrow over the frame just drawn into the letterbox rectangle
 * (lx, ly, lw, lh); the program, quad buffer and attributes are set up. */
static void draw_soft_cursor(int lx, int ly, int lw, int lh, int fw, int fh)
{
    int sw = V.space_w > 0 ? V.space_w : fw, sh = V.space_h > 0 ? V.space_h : fh;
    if (sw <= 0 || sh <= 0)
        return;
    int scale = (V.h + 240) / 480;
    if (scale < 1)
        scale = 1;
    int x = lx + (int)((int64_t)V.cursor_x * lw / sw);
    int top = ly + lh - (int)((int64_t)V.cursor_y * lh / sh);   /* GL y is up */
    gl.glViewport(x, top - CURSOR_H * scale, CURSOR_W * scale, CURSOR_H * scale);
    gl.glEnable(GL_BLEND);
    gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl.glBindTexture(GL_TEXTURE_2D, V.cursor_tex);
    gl.glUniform1f(V.u_swap, 0.0f);
    gl.glUniform1f(V.u_alpha, 1.0f);
    gl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl.glUniform1f(V.u_alpha, 0.0f);
    gl.glDisable(GL_BLEND);
}

static int gl_setup(void)
{
#define X(type, name)                                                         \
    gl.name = (type)SDL_GL_GetProcAddress(#name);                             \
    if (!gl.name) {                                                           \
        ERR("GLES2 entry point %s missing", #name);                           \
        return -1;                                                            \
    }
    GL_FUNCS(X)
#undef X
    static const char vs[] =
        "attribute vec2 a_pos;\n"
        "attribute vec2 a_uv;\n"
        "varying vec2 v_uv;\n"
        "void main() { v_uv = a_uv; gl_Position = vec4(a_pos, 0.0, 1.0); }\n";
    static const char fs[] =
        "precision mediump float;\n"
        "varying vec2 v_uv;\n"
        "uniform sampler2D u_tex;\n"
        "uniform float u_swap;\n"
        "uniform float u_alpha;\n"
        "void main() {\n"
        "  vec4 c = texture2D(u_tex, v_uv);\n"
        "  gl_FragColor = vec4(mix(c.rgb, c.bgr, u_swap), mix(1.0, c.a, u_alpha));\n"
        "}\n";
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    V.prog = gl.glCreateProgram();
    gl.glAttachShader(V.prog, v);
    gl.glAttachShader(V.prog, f);
    gl.glBindAttribLocation(V.prog, 0, "a_pos");
    gl.glBindAttribLocation(V.prog, 1, "a_uv");
    gl.glLinkProgram(V.prog);
    GLint ok = 0;
    gl.glGetProgramiv(V.prog, GL_LINK_STATUS, &ok);
    gl.glDeleteShader(v);
    gl.glDeleteShader(f);
    if (!ok) {
        char log[512] = "";
        gl.glGetProgramInfoLog(V.prog, sizeof log, NULL, log);
        ERR("GLES2 program: %s", log);
        return -1;
    }
    V.u_swap = gl.glGetUniformLocation(V.prog, "u_swap");
    V.u_tex = gl.glGetUniformLocation(V.prog, "u_tex");
    V.u_alpha = gl.glGetUniformLocation(V.prog, "u_alpha");
    /* Two quads (triangle strips): rows top-down, and rows bottom-up. */
    static const GLfloat quad[] = {
        -1, 1, 0, 0,   1, 1, 1, 0,   -1, -1, 0, 1,   1, -1, 1, 1,
        -1, 1, 0, 1,   1, 1, 1, 1,   -1, -1, 0, 0,   1, -1, 1, 0,
    };
    gl.glGenBuffers(1, &V.vbo);
    gl.glBindBuffer(GL_ARRAY_BUFFER, V.vbo);
    gl.glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    gl.glGenTextures(1, &V.tex);
    gl.glBindTexture(GL_TEXTURE_2D, V.tex);
    GLint filter = V.filter_nearest ? GL_NEAREST : GL_LINEAR;
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    cursor_setup();
    gl.glBindTexture(GL_TEXTURE_2D, 0);
    return 0;
}

ENTRY static void video_shutdown(void)
{
    if (V.ready) {
        V.ready = 0;
        SDL_SetRelativeMouseMode(SDL_FALSE);
        if (V.ctx)
            SDL_GL_DeleteContext(V.ctx);
        if (V.window)
            SDL_DestroyWindow(V.window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

ENTRY int rl_video_init(void)
{
    if (V.ready)
        return 0;
    if (V.failed)
        return -1;
    V.failed = 1;
    if (SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        ERR("SDL video: %s", SDL_GetError());
        return -1;
    }
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    const char *filter = getenv("RL_FILTER");
    V.filter_nearest = filter && !strcasecmp(filter, "nearest");
    const char *soft = getenv("RL_SOFTCURSOR");
    V.soft_cursor = soft && *soft ? atoi(soft) != 0 : -1;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    const char *depth = getenv("RL_GL_DEPTH");
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, depth ? atoi(depth) : 16);
    int w, h;
    const char *env = getenv("RL_WINDOW");
    V.fullscreen = !(env && *env);
    rl_video_default_size(&w, &h);
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | (V.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    V.window = SDL_CreateWindow("Rune", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags);
    if (!V.window && depth == NULL) {
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
        V.window = SDL_CreateWindow("Rune", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags);
    }
    if (!V.window) {
        ERR("SDL_CreateWindow: %s", SDL_GetError());
        return -1;
    }
    V.ctx = SDL_GL_CreateContext(V.window);
    if (!V.ctx && depth == NULL) {
        /* Some EGL drivers have no config with a depth buffer for the
         * window; the software path does not need one. */
        DEBUG("SDL_GL_CreateContext with depth: %s; retrying without", SDL_GetError());
        SDL_DestroyWindow(V.window);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
        V.window = SDL_CreateWindow("Rune", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags);
        V.ctx = V.window ? SDL_GL_CreateContext(V.window) : NULL;
    }
    if (!V.window) {
        ERR("SDL_CreateWindow: %s", SDL_GetError());
        return -1;
    }
    if (!V.ctx) {
        ERR("SDL_GL_CreateContext (GLES 2.0): %s", SDL_GetError());
        SDL_DestroyWindow(V.window);
        V.window = NULL;
        return -1;
    }
    SDL_GL_MakeCurrent(V.window, V.ctx);
    const char *vsync = getenv("RL_VSYNC");
    if (SDL_GL_SetSwapInterval(vsync && !atoi(vsync) ? 0 : 1))
        DEBUG("SDL_GL_SetSwapInterval: %s", SDL_GetError());
    SDL_GL_GetDrawableSize(V.window, &V.w, &V.h);
    if (gl_setup()) {
        SDL_GL_DeleteContext(V.ctx);
        SDL_DestroyWindow(V.window);
        V.window = NULL;
        return -1;
    }
    SDL_StopTextInput();
    INFO("video: %s, %dx%d %s, GL %s (%s)", SDL_GetCurrentVideoDriver(), V.w, V.h,
         V.fullscreen ? "fullscreen" : "window", (const char *)gl.glGetString(GL_VERSION),
         (const char *)gl.glGetString(GL_RENDERER));
    V.dump_dir = getenv("RL_FRAMEDUMP");
    if (V.dump_dir && !*V.dump_dir)
        V.dump_dir = NULL;
    if (V.dump_dir)
        mkdir(V.dump_dir, 0755);
    const char *every = getenv("RL_FRAMEDUMP_EVERY");
    V.dump_every = every && atoi(every) > 0 ? atoi(every) : 30;
    V.t0 = ticks_ms();
    const char *script = getenv("RL_INPUT_SCRIPT");
    if (script && *script)
        load_script(script);
    V.failed = 0;
    V.ready = 1;
    apply_relative();
    rl_atexit(video_shutdown);
    return 0;
}

/* ==================================================================== */
/* Frames                                                                */
/* ==================================================================== */

static void dump_frame(void)
{
    int due = V.dump_dir && V.frame_no % (unsigned)V.dump_every == 0;
    if (!due && !V.shot_pending)
        return;
    V.shot_pending = 0;
    size_t need = (size_t)V.w * (size_t)V.h * 4;
    if (need > V.dump_size) {
        free(V.dump_buf);
        V.dump_buf = malloc(need);
        V.dump_size = V.dump_buf ? need : 0;
        if (!V.dump_buf)
            return;
    }
    gl.glPixelStorei(GL_PACK_ALIGNMENT, 4);
    gl.glReadPixels(0, 0, V.w, V.h, GL_RGBA, GL_UNSIGNED_BYTE, V.dump_buf);
    char path[1024];
    snprintf(path, sizeof path, "%s/frame_%05u.ppm", V.dump_dir ? V.dump_dir : ".", V.frame_no);
    FILE *f = fopen(path, "wb");
    if (!f) {
        ERR("frame dump %s: %s", path, strerror(errno));
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", V.w, V.h);
    uint8_t *row = malloc((size_t)V.w * 3);
    for (int y = V.h - 1; y >= 0; y--) {
        const uint8_t *src = V.dump_buf + (size_t)y * V.w * 4;
        for (int x = 0; x < V.w; x++) {
            row[3 * x] = src[4 * x];
            row[3 * x + 1] = src[4 * x + 1];
            row[3 * x + 2] = src[4 * x + 2];
        }
        fwrite(row, 3, (size_t)V.w, f);
    }
    free(row);
    fclose(f);
    DEBUG("dumped %s", path);
}

static void swap(void)
{
    dump_frame();
    SDL_GL_SwapWindow(V.window);
    V.frame_no++;
    V.gl_frame_open = 0;
}

ENTRY void rl_video_present_frame(const void *pixels, int w, int h, int pitch, int bpp)
{
    if (!pixels || w <= 0 || h <= 0 || (bpp != 32 && bpp != 16))
        return;
    if (!V.ready && rl_video_init())
        return;
    SDL_GL_MakeCurrent(V.window, V.ctx);
    int bytes = bpp / 8, row = w * bytes;
    const uint8_t *base = pixels;
    int flip = 0;
    if (pitch == -row) {
        /* Contiguous bottom-up rows: upload from the lowest address and
         * flip the texture coordinates. */
        base = (const uint8_t *)pixels + (ptrdiff_t)(h - 1) * pitch;
        flip = 1;
    } else if (pitch != row) {
        size_t need = (size_t)row * (size_t)h;
        if (need > V.stage_size) {
            free(V.stage);
            V.stage = malloc(need);
            V.stage_size = V.stage ? need : 0;
            if (!V.stage)
                return;
        }
        for (int y = 0; y < h; y++)
            memcpy(V.stage + (size_t)y * row, (const uint8_t *)pixels + (ptrdiff_t)y * pitch, (size_t)row);
        base = V.stage;
    }
    GLenum format = bpp == 32 ? GL_RGBA : GL_RGB;
    GLenum type = bpp == 32 ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT_5_6_5;

    gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.glDisable(GL_BLEND);
    gl.glDisable(GL_DEPTH_TEST);
    gl.glDisable(GL_STENCIL_TEST);
    gl.glDisable(GL_CULL_FACE);
    gl.glDisable(GL_SCISSOR_TEST);
    gl.glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindTexture(GL_TEXTURE_2D, V.tex);
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, (row & 3) ? ((row & 1) ? 1 : 2) : 4);
    if (V.tex_w != w || V.tex_h != h || V.tex_bpp != bpp) {
        gl.glTexImage2D(GL_TEXTURE_2D, 0, (GLint)format, w, h, 0, format, type, base);
        V.tex_w = w;
        V.tex_h = h;
        V.tex_bpp = bpp;
    } else {
        gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, format, type, base);
    }
    V.frame_w = w;
    V.frame_h = h;
    gl.glViewport(0, 0, V.w, V.h);
    gl.glClearColor(0, 0, 0, 1);
    gl.glClear(GL_COLOR_BUFFER_BIT);
    int lx, ly, lw, lh;
    letterbox(w, h, &lx, &ly, &lw, &lh);
    gl.glViewport(lx, ly, lw, lh);
    gl.glUseProgram(V.prog);
    gl.glUniform1i(V.u_tex, 0);
    gl.glUniform1f(V.u_swap, bpp == 32 ? 1.0f : 0.0f);
    gl.glUniform1f(V.u_alpha, 0.0f);
    gl.glBindBuffer(GL_ARRAY_BUFFER, V.vbo);
    gl.glEnableVertexAttribArray(0);
    gl.glEnableVertexAttribArray(1);
    gl.glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (const void *)0);
    gl.glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (const void *)8);
    gl.glDrawArrays(GL_TRIANGLE_STRIP, flip ? 4 : 0, 4);
    if (soft_cursor_active())
        draw_soft_cursor(lx, ly, lw, lh, w, h);
    gl.glDisableVertexAttribArray(0);
    gl.glDisableVertexAttribArray(1);
    gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    gl.glUseProgram(0);
    gl.glBindTexture(GL_TEXTURE_2D, 0);
    swap();
}

ENTRY int rl_video_gl_begin(int w, int h)
{
    if (!V.ready && rl_video_init())
        return -1;
    if (SDL_GL_MakeCurrent(V.window, V.ctx))
        return -1;
    gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (w > 0 && h > 0) {
        V.frame_w = w;
        V.frame_h = h;
    }
    if (!V.gl_frame_open) {
        /* Black bars: the back buffer's contents are undefined after a
         * swap. Only once per frame, so a second call does not wipe what
         * was drawn since the first. */
        V.gl_frame_open = 1;
        GLboolean scissor = gl.glIsEnabled(GL_SCISSOR_TEST);
        GLboolean mask[4];
        GLfloat clear[4];
        gl.glGetBooleanv(GL_COLOR_WRITEMASK, mask);
        gl.glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
        gl.glDisable(GL_SCISSOR_TEST);
        gl.glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl.glClearColor(0, 0, 0, 1);
        gl.glViewport(0, 0, V.w, V.h);
        gl.glClear(GL_COLOR_BUFFER_BIT);
        gl.glClearColor(clear[0], clear[1], clear[2], clear[3]);
        gl.glColorMask(mask[0], mask[1], mask[2], mask[3]);
        if (scissor)
            gl.glEnable(GL_SCISSOR_TEST);
    }
    int lx, ly, lw, lh;
    letterbox(V.frame_w, V.frame_h, &lx, &ly, &lw, &lh);
    gl.glViewport(lx, ly, lw, lh);
    return 0;
}

ENTRY void rl_video_gl_swap(void)
{
    if (!V.ready)
        return;
    swap();
}

ENTRY void *rl_video_gl_proc(const char *name)
{
    if (!V.ready && rl_video_init())
        return NULL;
    return SDL_GL_GetProcAddress(name);
}
