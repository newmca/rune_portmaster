/* Smoke test for the loader core: TEB, last error, export lookup, paths. */
#include "rl.h"
#include <stdio.h>
#include <string.h>

int main(void)
{
    snprintf(rl_game_root, sizeof rl_game_root, "/game");
    TEB *t = rl_thread_attach();
    rl_set_last_error(1234);
    int ok = rl_teb() == t && rl_get_last_error() == 1234 && rl_thread_has_teb();
    const struct rl_export *e = rl_builtin_lookup("runeloader.dll", "rl_version", 0);
    ok &= e && !strcmp((const char *)e->addr, "runeloader 0.1");
    char host[512];
    rl_path_to_host_a("C:\\RUNE\\system\\core.DLL", host, sizeof host);
    printf("path: %s\n", host);
    ok &= !strcmp(host, "/game/System/Core.dll");
    WCHAR w[260];
    rl_path_to_win_w("/game/System/Core.dll", w, 260);
    char back[260];
    rl_w2utf8(w, back, sizeof back);
    printf("win: %s\n", back);
    ok &= !strcmp(back, "C:\\Rune\\System\\Core.dll");
    printf("%s\n", ok ? "core ok" : "core FAILED");
    return !ok;
}
