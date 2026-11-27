/* The registry of Win32 functions runeloader implements (the rl_exports
 * section, filled by RL_EXPORT next to each implementation). */
#include "rl.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern const struct rl_export __start_rl_exports[];
extern const struct rl_export __stop_rl_exports[];

#define HASH_SIZE 4096
static const struct rl_export *by_name[HASH_SIZE];
static int next_name[8192];   /* chain links, indexed like the section */
static int built;

static unsigned hash_str(unsigned h, const char *s, int fold)
{
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (fold && c >= 'A' && c <= 'Z')
            c += 32;
        h = h * 31 + c;
    }
    return h;
}

static unsigned export_hash(const char *dll, const char *name)
{
    return hash_str(hash_str(17, dll, 1), name, 0) % HASH_SIZE;
}

static void build(void)
{
    int n = (int)(__stop_rl_exports - __start_rl_exports);
    if (n > (int)(sizeof next_name / sizeof next_name[0]))
        rl_fatal("too many exports (%d)", n);
    for (int i = 0; i < HASH_SIZE; i++)
        by_name[i] = NULL;
    for (int i = n - 1; i >= 0; i--) {
        const struct rl_export *e = &__start_rl_exports[i];
        if (!e->name)
            continue;
        unsigned h = export_hash(e->dll, e->name);
        for (const struct rl_export *d = by_name[h]; d;) {
            if (!strcmp(d->name, e->name) && !strcasecmp(d->dll, e->dll))
                WARN("%s!%s is implemented twice", e->dll, e->name);
            int nx = next_name[d - __start_rl_exports];
            d = nx < 0 ? NULL : &__start_rl_exports[nx];
        }
        next_name[i] = by_name[h] ? (int)(by_name[h] - __start_rl_exports) : -1;
        by_name[h] = e;
    }
    built = 1;
    DEBUG("%d built-in exports", n);
}

const struct rl_export *rl_builtin_lookup(const char *dll, const char *name, int ordinal)
{
    if (!built)
        build();
    if (name) {
        const struct rl_export *e = by_name[export_hash(dll, name)];
        while (e) {
            if (!strcmp(e->name, name) && !strcasecmp(e->dll, dll))
                return e;
            int nx = next_name[e - __start_rl_exports];
            e = nx < 0 ? NULL : &__start_rl_exports[nx];
        }
        return NULL;
    }
    for (const struct rl_export *e = __start_rl_exports; e < __stop_rl_exports; e++)
        if (e->ordinal == ordinal && !strcasecmp(e->dll, dll))
            return e;
    return NULL;
}

/* System DLLs runeloader stands in for. Functions it lacks still bind, to
 * stubs that report the call. The game's own OpenAL32.dll and steam_api.dll
 * are replaced too. */
static const char *const system_dlls[] = {
    "kernel32.dll", "ntdll.dll", "user32.dll", "gdi32.dll", "advapi32.dll",
    "shell32.dll", "ole32.dll", "oleaut32.dll", "comctl32.dll", "comdlg32.dll",
    "winmm.dll", "imm32.dll", "wsock32.dll", "ws2_32.dll", "version.dll",
    "msvcr90.dll", "msvcp90.dll", "msvcrt.dll", "ddraw.dll", "dinput.dll",
    "dinput8.dll", "dsound.dll", "opengl32.dll", "openal32.dll", "steam_api.dll",
    NULL,
};

int rl_builtin_dll_exists(const char *dll)
{
    for (int i = 0; system_dlls[i]; i++)
        if (!strcasecmp(system_dlls[i], dll))
            return 1;
    for (const struct rl_export *e = __start_rl_exports; e < __stop_rl_exports; e++)
        if (!strcasecmp(e->dll, dll))
            return 1;
    return 0;
}

/* Keeps the section present even before any API file is linked, and lets
 * the game (or a test) ask which runeloader it runs on. */
static const char rl_version_string[] = "runeloader 0.1";
RL_EXPORT_DATA("runeloader.dll", "rl_version", rl_version_string);
