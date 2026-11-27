/* runeloader: runs the Windows build of Rune Classic on Linux by loading its
 * PE modules directly and supplying the Win32 functions they import.
 *
 *   runeloader [--log=LEVEL] [--trace] <game>/System/Rune.exe [game arguments]
 *
 * Environment: RL_LOG (error|warn|info|debug|trace), RL_TRACE=1. */
#include "rl.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

LPWSTR rl_cmdline_w;
LPSTR rl_cmdline_a;
int rl_argc;
char **rl_argv_host;

void rl_crash_init(void);

static int parse_level(const char *s)
{
    static const char *const names[] = { "error", "warn", "info", "debug", "trace" };
    for (int i = 0; i < 5; i++)
        if (!strcmp(s, names[i]))
            return i;
    return RL_LOG_INFO;
}

static void usage(void)
{
    fprintf(stderr, "usage: runeloader [--log=error|warn|info|debug|trace] [--trace] "
                    "<game>/System/Rune.exe [arguments]\n");
    exit(2);
}

/* Windows command line: the exe path in quotes, then the arguments, quoted
 * when they contain spaces. */
static void build_cmdline(const char *exe_host, int argc, char **argv)
{
    char exe_win[1024];
    rl_path_to_win_a(exe_host, exe_win, sizeof exe_win);
    size_t size = strlen(exe_win) + 3;
    for (int i = 0; i < argc; i++)
        size += strlen(argv[i]) + 3;
    char *cl = malloc(size + 1);
    char *p = cl + sprintf(cl, "\"%s\"", exe_win);
    for (int i = 0; i < argc; i++)
        p += sprintf(p, strchr(argv[i], ' ') ? " \"%s\"" : " %s", argv[i]);
    rl_cmdline_a = cl;
    rl_cmdline_w = rl_utf82w_dup(cl);
    rl_argc = argc;
    rl_argv_host = argv;
}

extern char **environ;

/* The kernel puts the argument and environment strings at the top of the
 * initial stack; the page end above the last of them is the stack top. */
static void *initial_stack_top(int argc, char **argv)
{
    uintptr_t top = 0;
    for (int i = 0; i < argc; i++)
        if ((uintptr_t)argv[i] + strlen(argv[i]) + 1 > top)
            top = (uintptr_t)argv[i] + strlen(argv[i]) + 1;
    for (char **e = environ; e && *e; e++)
        if ((uintptr_t)*e + strlen(*e) + 1 > top)
            top = (uintptr_t)*e + strlen(*e) + 1;
    return (void *)((top + 0xfff) & ~(uintptr_t)0xfff);
}

int main(int argc, char **argv)
{
    rl_main_stack_top = initial_stack_top(argc, argv);
    const char *env = getenv("RL_LOG");
    if (env)
        rl_log_level = parse_level(env);
    env = getenv("RL_TRACE");
    if (env && *env && strcmp(env, "0"))
        rl_trace_calls = 1;

    int i = 1;
    for (; i < argc && !strncmp(argv[i], "--", 2); i++) {
        if (!strncmp(argv[i], "--log=", 6))
            rl_log_level = parse_level(argv[i] + 6);
        else if (!strcmp(argv[i], "--trace"))
            rl_trace_calls = 1;
        else if (!strcmp(argv[i], "--"))
            { i++; break; }
        else
            usage();
    }
    if (i >= argc)
        usage();

    char exe[PATH_MAX];
    if (!realpath(argv[i], exe))
        rl_fatal("cannot find %s", argv[i]);

    /* <root>/System/Rune.exe: the game runs from System, as on Windows. */
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", exe);
    char *slash = strrchr(dir, '/');
    *slash = 0;
    if (strlen(dir) >= sizeof rl_game_root)
        rl_fatal("game path too long: %s", dir);
    memcpy(rl_game_root, dir, strlen(dir) + 1);
    slash = strrchr(rl_game_root, '/');
    if (slash && slash != rl_game_root)
        *slash = 0;
    if (chdir(dir))
        rl_fatal("cannot enter %s", dir);
    INFO("game root %s", rl_game_root);

    rl_thread_attach();
    rl_crash_init();
    build_cmdline(exe, argc - i - 1, argv + i + 1);
    INFO("command line: %s", rl_cmdline_a);

    rl_set_exe_path(exe);
    rl_module *m = rl_load_exe(exe);
    if (!m || !m->entry)
        rl_fatal("cannot load %s", exe);

    INFO("starting %s", m->name);
    ((void (*)(void))m->entry)();
    rl_exit_process(0);
}
