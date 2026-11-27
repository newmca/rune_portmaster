/* Stand-ins for imports the runeloader tree did not implement yet, so that
 * the ARM smoke test can run the game further than the first missing
 * function. arm_smoke.sh build-loader compiles this with -DNEED_<name> for
 * every name that no src/*.c file exports; real implementations always win.
 * Not part of the loader. */
#include "rl.h"

#ifdef NEED_SetUnhandledExceptionFilter
static void *WINAPI stub_SetUnhandledExceptionFilter(void *filter)
{
    (void)filter;
    return NULL;
}
RL_EXPORT("kernel32.dll", "SetUnhandledExceptionFilter", stub_SetUnhandledExceptionFilter);
#endif

#ifdef NEED__set_se_translator
static void *CDECL stub_set_se_translator(void *fn)
{
    (void)fn;
    return NULL;
}
/* msvcr90 exports it under its C++ decorated name */
RL_EXPORT("msvcr90.dll", "?_set_se_translator@@YAP6AXIPAU_EXCEPTION_POINTERS@@@ZP6AXI0@Z@Z", stub_set_se_translator);
#endif

#ifdef NEED_wsprintfW
static int CDECL stub_wsprintfW(WCHAR *buf, const WCHAR *fmt, ...)
{
    (void)fmt;
    if (buf)
        buf[0] = 0;
    return 0;
}
RL_EXPORT("user32.dll", "wsprintfW", stub_wsprintfW);
#endif

/* Functions the loader links against that box64 v0.4.4's Box32 wrappers do
 * not forward (commented out in src/wrapped32/*_private.h): the dynamic
 * linker reports "Symbol ... not found" at the first call. A definition in
 * the executable wins over the library's, so these shims let the smoke test
 * go on. The loader must stop using them (core request in the report). */
#ifdef BOX32_SHIMS
#include <netdb.h>
#include <stdint.h>
#include <time.h>

uint64_t SDL_GetTicks64(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int getservbyname_r(const char *name, const char *proto, struct servent *r, char *buf, size_t len, struct servent **res)
{
    (void)name; (void)proto; (void)r; (void)buf; (void)len;
    *res = NULL;
    return 0;
}

int getservbyport_r(int port, const char *proto, struct servent *r, char *buf, size_t len, struct servent **res)
{
    (void)port; (void)proto; (void)r; (void)buf; (void)len;
    *res = NULL;
    return 0;
}
#endif
