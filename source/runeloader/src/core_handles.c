/* Kernel object handle table. Handles are small multiples of 4, like
 * Windows'; 0 and -1 are never valid. */
#include "rl.h"

#include <pthread.h>
#include <stdlib.h>

#define MAX_HANDLES 65536
static struct rl_object *table[MAX_HANDLES];
static int next_free = 1;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static inline int handle_index(HANDLE h)
{
    uintptr_t v = (uintptr_t)h;
    if (v & 3)
        return -1;
    v >>= 2;
    return (v > 0 && v < MAX_HANDLES) ? (int)v : -1;
}

void rl_object_addref(struct rl_object *obj)
{
    __atomic_add_fetch(&obj->refcount, 1, __ATOMIC_SEQ_CST);
}

void rl_object_release(struct rl_object *obj)
{
    if (__atomic_sub_fetch(&obj->refcount, 1, __ATOMIC_SEQ_CST) == 0) {
        if (obj->destroy)
            obj->destroy(obj);
        else
            free(obj);
    }
}

HANDLE rl_handle_new(struct rl_object *obj)
{
    pthread_mutex_lock(&lock);
    int i = next_free;
    while (i < MAX_HANDLES && table[i])
        i++;
    if (i >= MAX_HANDLES) {
        for (i = 1; i < MAX_HANDLES && table[i]; i++)
            ;
        if (i >= MAX_HANDLES) {
            pthread_mutex_unlock(&lock);
            rl_set_last_error(ERROR_TOO_MANY_OPEN_FILES);
            return NULL;
        }
    }
    table[i] = obj;
    next_free = i + 1;
    pthread_mutex_unlock(&lock);
    return (HANDLE)(uintptr_t)(i << 2);
}

struct rl_object *rl_handle_get(HANDLE h, int type)
{
    int i = handle_index(h);
    struct rl_object *obj = NULL;
    pthread_mutex_lock(&lock);
    if (i > 0 && table[i] && (type == RL_H_ANY || table[i]->type == type)) {
        obj = table[i];
        rl_object_addref(obj);
    }
    pthread_mutex_unlock(&lock);
    if (!obj)
        rl_set_last_error(ERROR_INVALID_HANDLE);
    return obj;
}

int rl_handle_close(HANDLE h)
{
    int i = handle_index(h);
    struct rl_object *obj = NULL;
    pthread_mutex_lock(&lock);
    if (i > 0) {
        obj = table[i];
        table[i] = NULL;
        if (i < next_free)
            next_free = i;
    }
    pthread_mutex_unlock(&lock);
    if (!obj) {
        rl_set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    rl_object_release(obj);
    return 1;
}

HANDLE rl_handle_dup(HANDLE h)
{
    struct rl_object *obj = rl_handle_get(h, RL_H_ANY);
    if (!obj)
        return NULL;
    HANDLE n = rl_handle_new(obj);   /* keeps the reference from get */
    if (!n)
        rl_object_release(obj);
    return n;
}
