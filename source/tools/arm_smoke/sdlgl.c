/* Step 2: box64 must forward SDL2 and GL/EGL to the native libraries. An
 * i386 SDL_Init + offscreen GLES2 window + glGetString(GL_RENDERER), the same
 * calls runeloader's video layer makes. */
#include <SDL.h>
#include <stdio.h>

int main(void)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        printf("SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_version v;
    SDL_GetVersion(&v);
    printf("SDL %d.%d.%d, video driver %s\n", v.major, v.minor, v.patch, SDL_GetCurrentVideoDriver());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window *w = SDL_CreateWindow("probe", 0, 0, 640, 480, SDL_WINDOW_OPENGL);
    if (!w) {
        printf("SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext c = SDL_GL_CreateContext(w);
    if (!c) {
        printf("SDL_GL_CreateContext: %s\n", SDL_GetError());
        return 1;
    }
    const unsigned char *(*gs)(unsigned) = SDL_GL_GetProcAddress("glGetString");
    if (!gs) {
        printf("no glGetString\n");
        return 1;
    }
    printf("GL_RENDERER: %s\nGL_VERSION: %s\n", gs(0x1F01), gs(0x1F02));
    /* A frame: clear to a colour, read a pixel back. */
    void (*clear_color)(float, float, float, float) = SDL_GL_GetProcAddress("glClearColor");
    void (*clear)(unsigned) = SDL_GL_GetProcAddress("glClear");
    void (*read_pixels)(int, int, int, int, unsigned, unsigned, void *) = SDL_GL_GetProcAddress("glReadPixels");
    unsigned char px[4] = {0, 0, 0, 0};
    clear_color(1.0f, 0.5f, 0.0f, 1.0f);
    clear(0x4000);
    read_pixels(10, 10, 1, 1, 0x1908, 0x1401, px);
    SDL_GL_SwapWindow(w);
    printf("pixel after clear: %d,%d,%d,%d\n", px[0], px[1], px[2], px[3]);
    SDL_GL_DeleteContext(c);
    SDL_DestroyWindow(w);
    SDL_Quit();
    return !(px[0] == 255 && px[1] >= 127 && px[1] <= 128 && px[2] == 0);
}
