/* Host video and input layer (SDL2 + OpenGL ES 2), src/video.c.
 *
 * There is one host window. It is fullscreen on the device; with
 * RL_WINDOW=WxH it is a desktop window of that size. Its GLES2 context
 * shows both kinds of frames the game produces:
 *   - software frames (SoftDrv drawing into a GDI DIB section), presented by
 *     gdi32 through rl_video_present_frame;
 *   - Direct3D frames, which ddraw.dll draws with GLES2 directly
 *     (rl_video_gl_begin / rl_video_gl_swap).
 * Both are letterboxed to keep the game's aspect ratio.
 *
 * Testing without a display: SDL_VIDEODRIVER=offscreen (EGL pbuffer) and
 * RL_FRAMEDUMP=<dir> writes presented frames as PPM files (every
 * RL_FRAMEDUMP_EVERY-th frame, default 30). RL_INPUT_SCRIPT=<file> plays
 * scripted input; see video.c for the format. */
#pragma once

#include "rl.h"

/* Creates the window and GLES2 context once; later calls return 0 at once.
 * Returns -1 if no window can be created. Main thread only. */
int rl_video_init(void);
/* Drawable size of the host window, in pixels. */
void rl_video_size(int *w, int *h);

/* Software path. pixels: top-down rows; bpp 32 (B,G,R,X bytes) or 16
 * (RGB565); pitch in bytes (negative for bottom-up rows, with pixels
 * pointing at the top row). Scales w x h to fit the window and swaps.
 * The GL state each path changes and leaves is listed at the top of
 * src/video.c. */
void rl_video_present_frame(const void *pixels, int w, int h, int pitch, int bpp);

/* Direct3D path. Makes the GLES2 context current and sets the viewport to
 * the letterboxed rectangle for a w x h back buffer, which the caller then
 * draws into (y up, as GL). Returns 0 on success. */
int rl_video_gl_begin(int w, int h);
/* Presents what was drawn since rl_video_gl_begin. */
void rl_video_gl_swap(void);
/* GLES2 entry points (SDL_GL_GetProcAddress). */
void *rl_video_gl_proc(const char *name);

/* ---- Input ----
 * user32 pumps host events with rl_video_poll and turns them into window
 * messages. Keys come as Windows virtual-key codes. Mouse motion is
 * reported relative (the game's mouse look recenters the cursor). */
enum rl_input_type {
    RL_IN_NONE, RL_IN_KEY, RL_IN_CHAR, RL_IN_MOUSE_MOVE, RL_IN_MOUSE_BUTTON,
    RL_IN_MOUSE_WHEEL, RL_IN_QUIT, RL_IN_FOCUS,
};
struct rl_input_event {
    int type;
    int vk;          /* RL_IN_KEY: Windows VK_* code */
    int scancode;    /* RL_IN_KEY: PC set-1 scan code, for lParam; extended
                        keys (arrows, Ins/Del, Home/End, ...) as 0xE0xx */
    int down;        /* RL_IN_KEY, RL_IN_MOUSE_BUTTON, RL_IN_FOCUS */
    int repeat;      /* RL_IN_KEY */
    int button;      /* RL_IN_MOUSE_BUTTON: 0 left, 1 right, 2 middle */
    int dx, dy;      /* RL_IN_MOUSE_MOVE: relative motion in window pixels */
    int x, y;        /* mouse position in game pixels (see rl_video_set_cursor_space) */
    int wheel;       /* RL_IN_MOUSE_WHEEL: +1 per notch up, -1 down */
    WCHAR ch;        /* RL_IN_CHAR */
};
/* Returns 1 and fills ev if an event is pending, else 0. Non-blocking. */
int rl_video_poll(struct rl_input_event *ev);
/* Blocks up to timeout_ms for an event (GetMessage, MsgWaitFor...). */
int rl_video_wait(struct rl_input_event *ev, int timeout_ms);
/* The size of the game's client area, so mouse positions can be reported in
 * game pixels. */
void rl_video_set_cursor_space(int w, int h);
/* Current pressed state of a Windows VK code (GetKeyState/GetAsyncKeyState). */
int rl_video_key_down(int vk);
/* Relative mouse mode on or off (the game hides and recenters the cursor). */
void rl_video_set_relative_mouse(int on);
/* 1 once rl_video_init has succeeded. */
int rl_video_ready(void);
/* Screen size reported before the window exists (RL_WINDOW or 640x480). */
void rl_video_default_size(int *w, int *h);
/* Wakes a thread blocked in rl_video_wait. */
void rl_video_wake(void);
