/* Windows <-> host path translation.
 *
 * C:\Rune is the game directory (rl_game_root). Other C: paths land in the
 * directory that holds it; Z: is the host root. Relative paths follow the
 * host's current directory, which SetCurrentDirectory changes. Components
 * that exist are matched case-insensitively, so the game finds its files on
 * case-sensitive file systems too. */
#include "rl.h"

#include <dirent.h>
#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

char rl_game_root[1024];

#define MAX_COMPONENTS 128

static int exists(const char *p)
{
    struct stat st;
    return lstat(p, &st) == 0;
}

/* Appends comp to path (length *len), replacing it with the on-disk spelling
 * when only the case differs. Returns 0, or -1 if out of space. */
static int append_component(char *path, size_t *len, size_t size, const char *comp, int *missing)
{
    size_t clen = strlen(comp);
    int need_slash = *len && path[*len - 1] != '/';
    if (*len + need_slash + clen + 1 > size)
        return -1;
    size_t start = *len + need_slash;
    if (need_slash)
        path[*len] = '/';
    memcpy(path + start, comp, clen + 1);
    if (*missing || !strcmp(comp, "..") || !strcmp(comp, "."))
        goto done;
    if (!exists(path)) {
        /* Look for a case-insensitive match in the parent. */
        path[start] = 0;
        DIR *d = opendir(start ? path : ".");
        int found = 0;
        if (d) {
            struct dirent *de;
            while ((de = readdir(d))) {
                if (!strcasecmp(de->d_name, comp) && strlen(de->d_name) == clen) {
                    memcpy(path + start, de->d_name, clen + 1);
                    found = 1;
                    break;
                }
            }
            closedir(d);
        }
        if (!found) {
            memcpy(path + start, comp, clen + 1);
            *missing = 1;
        }
    }
done:
    *len = start + clen;
    return 0;
}

int rl_path_to_host_a(LPCSTR win, char *out, size_t size)
{
    char tmp[4096];
    size_t n = strlen(win);
    if (n >= sizeof tmp)
        return -1;
    memcpy(tmp, win, n + 1);
    for (char *p = tmp; *p; p++)
        if (*p == '\\')
            *p = '/';
    char *p = tmp;
    if (!strncmp(p, "//?/", 4) || !strncmp(p, "//./", 4))
        p += 4;

    char base[2048];
    int c_drive = 0;
    base[0] = 0;
    if (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':') {
        char drive = (char)(p[0] | 32);
        p += 2;
        if (drive == 'z') {
            strcpy(base, "/");
        } else {
            c_drive = 1;
        }
    } else if (p[0] == '/') {
        /* Rooted without a drive: the current drive, C: for the game. */
        c_drive = 1;
    }

    /* Split into components, resolving . and .. lexically. */
    char *comps[MAX_COMPONENTS];
    int nc = 0;
    for (char *tok = strtok(p, "/"); tok; tok = strtok(NULL, "/")) {
        if (!strcmp(tok, "."))
            continue;
        if (!strcmp(tok, "..") && nc > 0 && strcmp(comps[nc - 1], "..")) {
            nc--;
            continue;
        }
        if (nc >= MAX_COMPONENTS)
            return -1;
        comps[nc++] = tok;
    }

    int first = 0;
    if (c_drive) {
        if (nc > 0 && !strcasecmp(comps[0], "Rune")) {
            snprintf(base, sizeof base, "%s", rl_game_root);
            first = 1;
        } else {
            /* Other C: paths: the directory holding the game. */
            snprintf(base, sizeof base, "%s/..", rl_game_root);
        }
    }

    size_t len = strlen(base);
    if (len >= size)
        return -1;
    memcpy(out, base, len + 1);
    int missing = 0;
    for (int i = first; i < nc; i++)
        if (append_component(out, &len, size, comps[i], &missing))
            return -1;
    if (!len) {
        if (size < 2)
            return -1;
        strcpy(out, ".");
    }
    return 0;
}

int rl_path_to_host_w(LPCWSTR win, char *out, size_t size)
{
    char tmp[4096];
    rl_w2utf8(win, tmp, sizeof tmp);
    return rl_path_to_host_a(tmp, out, size);
}

void rl_path_to_win_a(const char *host, char *out, size_t size)
{
    char abs[4096];
    if (host[0] != '/') {
        char cwd[2048];
        if (!getcwd(cwd, sizeof cwd))
            strcpy(cwd, "/");
        snprintf(abs, sizeof abs, "%s/%s", cwd, host);
    } else {
        snprintf(abs, sizeof abs, "%s", host);
    }
    char real[PATH_MAX];
    const char *src = realpath(abs, real) ? real : abs;
    char root[PATH_MAX];
    if (!realpath(rl_game_root, root))
        snprintf(root, sizeof root, "%s", rl_game_root);
    size_t rl = strlen(root);
    if (!strncmp(src, root, rl) && (src[rl] == '/' || !src[rl]))
        snprintf(out, size, "%s%s", RL_GAME_WROOT_A, src + rl);
    else
        snprintf(out, size, "Z:%s", src);
    for (char *p = out; *p; p++)
        if (*p == '/')
            *p = '\\';
}

void rl_path_to_win_w(const char *host, WCHAR *out, size_t count)
{
    char tmp[4096];
    rl_path_to_win_a(host, tmp, sizeof tmp);
    rl_utf82w(tmp, out, count);
}
