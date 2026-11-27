/* The process environment as the game sees it: one table, shared by
 * kernel32 (Get/SetEnvironmentVariable, GetEnvironmentStrings) and the C
 * runtime (getenv, _putenv). Names are case-insensitive, as on Windows.
 *
 * The table starts as a copy of the host environment and is kept here
 * rather than read back from environ: under box64's 32-bit mode setenv
 * changes the native environment but not the 32-bit environ array. Changes
 * are still passed on to the host for the libraries that read it. Values
 * stay allocated once handed out, because getenv's callers may hold them. */
#include "rl.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern char **environ;

struct env_var {
    struct env_var *next;
    char *name;
    char *value;   /* NULL: removed */
};

static struct env_var *vars;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int loaded;

static struct env_var *find(const char *name)
{
    struct env_var *v = vars;
    while (v && strcasecmp(v->name, name))
        v = v->next;
    return v;
}

static struct env_var *add(const char *name, size_t len)
{
    struct env_var *v = calloc(1, sizeof *v);
    v->name = strndup(name, len);
    /* Appended, so snapshots keep the host's order. */
    struct env_var **p = &vars;
    while (*p)
        p = &(*p)->next;
    *p = v;
    return v;
}

static void load(void)
{
    if (loaded)
        return;
    loaded = 1;
    for (char **e = environ; e && *e; e++) {
        const char *eq = strchr(*e, '=');
        if (!eq || eq == *e)
            continue;
        char name[256];
        size_t n = (size_t)(eq - *e) < sizeof name - 1 ? (size_t)(eq - *e) : sizeof name - 1;
        memcpy(name, *e, n);
        name[n] = 0;
        if (!find(name))
            add(*e, n)->value = strdup(eq + 1);
    }
}

const char *rl_env_get(const char *name)
{
    pthread_mutex_lock(&lock);
    load();
    struct env_var *v = find(name);
    const char *r = v ? v->value : NULL;
    pthread_mutex_unlock(&lock);
    return r;
}

int rl_env_set(const char *name, const char *value)
{
    if (!name || !*name || strchr(name, '='))
        return -1;
    pthread_mutex_lock(&lock);
    load();
    struct env_var *v = find(name);
    if (!v)
        v = add(name, strlen(name));
    v->value = value ? strdup(value) : NULL;   /* the old one stays allocated */
    if (value)
        setenv(v->name, value, 1);
    else
        unsetenv(v->name);
    pthread_mutex_unlock(&lock);
    return 0;
}

char **rl_env_snapshot(void)
{
    pthread_mutex_lock(&lock);
    load();
    size_t n = 0;
    for (struct env_var *v = vars; v; v = v->next)
        n++;
    char **list = calloc(n + 1, sizeof *list);
    size_t i = 0;
    for (struct env_var *v = vars; v && list; v = v->next) {
        if (!v->value)
            continue;
        size_t ln = strlen(v->name), lv = strlen(v->value);
        char *s = malloc(ln + lv + 2);
        memcpy(s, v->name, ln);
        s[ln] = '=';
        memcpy(s + ln + 1, v->value, lv + 1);
        list[i++] = s;
    }
    pthread_mutex_unlock(&lock);
    return list;
}

void rl_env_snapshot_free(char **list)
{
    for (char **p = list; p && *p; p++)
        free(*p);
    free(list);
}
