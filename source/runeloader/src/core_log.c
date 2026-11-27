/* Logging, fatal errors and process-exit hooks. */
#include "rl.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

int rl_log_level = RL_LOG_INFO;

static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *const level_names[] = { "err", "warn", "info", "dbg", "trace" };

static void vlog(int level, const char *fmt, va_list ap)
{
    char buf[2048];
    vsnprintf(buf, sizeof buf, fmt, ap);
    size_t n = strlen(buf);
    while (n && buf[n - 1] == '\n')
        buf[--n] = 0;
    pthread_mutex_lock(&log_lock);
    fprintf(stderr, "[rl %s %ld] %s\n", level_names[level], (long)syscall(SYS_gettid), buf);
    pthread_mutex_unlock(&log_lock);
}

void rl_log(int level, const char *fmt, ...)
{
    if (level > rl_log_level)
        return;
    va_list ap;
    va_start(ap, fmt);
    vlog(level, fmt, ap);
    va_end(ap);
}

void rl_fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vlog(RL_LOG_ERROR, fmt, ap);
    va_end(ap);
    fflush(stderr);
    _exit(70);
}

#define MAX_ATEXIT 16
static void (*atexit_fns[MAX_ATEXIT])(void);
static int atexit_count;

void rl_atexit(void (*fn)(void))
{
    if (atexit_count < MAX_ATEXIT)
        atexit_fns[atexit_count++] = fn;
}

void rl_exit_process(UINT code)
{
    static int exiting;
    if (!exiting) {
        exiting = 1;
        for (int i = atexit_count - 1; i >= 0; i--)
            atexit_fns[i]();
    }
    INFO("process exit %u", code);
    fflush(stdout);
    fflush(stderr);
    _exit((int)code);
}
