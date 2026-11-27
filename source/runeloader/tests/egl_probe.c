#include <SDL.h>
#include <stdio.h>
int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO)) { printf("init: %s\n", SDL_GetError()); return 1; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window *w = SDL_CreateWindow("t", 0, 0, 640, 480, SDL_WINDOW_OPENGL);
    if (!w) { printf("window: %s\n", SDL_GetError()); return 1; }
    SDL_GLContext c = SDL_GL_CreateContext(w);
    if (!c) { printf("ctx: %s\n", SDL_GetError()); return 1; }
    const unsigned char *(*gs)(unsigned) = SDL_GL_GetProcAddress("glGetString");
    printf("driver %s GL: %s / %s\n", SDL_GetCurrentVideoDriver(), gs(0x1F02), gs(0x1F01));
    return 0;
}
