/* Thread environment blocks. Windows code reaches its TEB through fs:, so
 * every thread that runs PE code gets a TEB and an fs selector for it. The
 * selector is a per-thread TLS descriptor (set_thread_area), which native
 * Linux and box64's 32-bit mode both keep per thread. */
#define _GNU_SOURCE
#include "rl.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

PEB *rl_peb;

/* Top of the main thread's initial stack, set by main() from where the
 * kernel put argv and the environment (which sit at the very top). Not
 * glibc's __libc_stack_end: referencing it makes a copy relocation against
 * ld.so, which box64's 32-bit mode cannot honour. */
void *rl_main_stack_top;

struct user_desc_i386 {
    unsigned int entry_number;
    unsigned int base_addr;
    unsigned int limit;
    unsigned int seg_32bit : 1;
    unsigned int contents : 2;
    unsigned int read_exec_only : 1;
    unsigned int limit_in_pages : 1;
    unsigned int seg_not_present : 1;
    unsigned int useable : 1;
};

static int fs_entry = -1;
static pthread_mutex_t fs_lock = PTHREAD_MUTEX_INITIALIZER;

static void install_fs(void *base)
{
    struct user_desc_i386 d;
    memset(&d, 0, sizeof d);
    pthread_mutex_lock(&fs_lock);
    d.entry_number = (unsigned)fs_entry;
    d.base_addr = (unsigned)(uintptr_t)base;
    d.limit = 0xfffff;
    d.seg_32bit = 1;
    d.limit_in_pages = 1;
    d.useable = 1;
    if (syscall(SYS_set_thread_area, &d) != 0)
        rl_fatal("set_thread_area failed: %s", strerror(errno));
    fs_entry = (int)d.entry_number;
    pthread_mutex_unlock(&fs_lock);
    unsigned short sel = (unsigned short)((d.entry_number << 3) | 3);
    __asm__ volatile("movw %0, %%fs" ::"r"(sel));
}

int rl_thread_has_teb(void)
{
    unsigned short sel;
    __asm__ volatile("movw %%fs, %0" : "=r"(sel));
    if (fs_entry < 0 || sel != (unsigned short)((fs_entry << 3) | 3))
        return 0;
    /* A new pthread inherits its creator's fs selector and descriptor:
     * the TEB is only ours if it names this thread. */
    return rl_teb()->UniqueThread == (DWORD)syscall(SYS_gettid);
}

void rl_fpu_init(void)
{
    /* Windows: all exceptions masked, 53-bit precision, round to nearest. */
    unsigned short cw = 0x027f;
    __asm__ volatile("fldcw %0" ::"m"(cw));
}

static void init_peb(void)
{
    rl_peb = mmap(NULL, sizeof(PEB), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (rl_peb == MAP_FAILED)
        rl_fatal("cannot allocate PEB");
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    rl_peb->NumberOfProcessors = ncpu > 0 ? (DWORD)ncpu : 1;
    rl_peb->ProcessHeap = (HANDLE)(uintptr_t)0x00150000;   /* see kernel32 GetProcessHeap */
}

TEB *rl_thread_attach(void)
{
    if (!rl_peb)
        init_peb();
    if (rl_thread_has_teb())
        return rl_teb();
    {
        unsigned short zero = 0;   /* drop an inherited selector */
        __asm__ volatile("movw %0, %%fs" ::"r"(zero));
    }

    TEB *teb = mmap(NULL, sizeof(TEB) + 0x1000, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (teb == MAP_FAILED)
        rl_fatal("cannot allocate TEB");
    struct rl_thread *t = calloc(1, sizeof *t);
    t->teb = teb;
    t->tid = (DWORD)syscall(SYS_gettid);

    /* Stack bounds, for SEH frame validation and the CRT's stack probes.
     * Every frame of game code on this thread lies below this function's
     * own (we are called before any PE code runs on the thread). */
    char here_marker;
    uintptr_t sp = (uintptr_t)&here_marker;
    pthread_attr_t attr;
    void *lo = NULL;
    size_t sz = 0;
    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
        pthread_attr_getstack(&attr, &lo, &sz);
        pthread_attr_destroy(&attr);
    }
    int is_main = getpid() == (pid_t)t->tid;
    if (!lo || sp < (uintptr_t)lo || sp >= (uintptr_t)lo + sz) {
        /* Under box64's 32-bit mode the reported stack is box64's own native
         * one, not the x86 stack we run on: derive the bounds from where we
         * are instead. */
        uintptr_t hi = ((sp + 0xfff) & ~(uintptr_t)0xfff) + 0x10000;
        if (is_main && rl_main_stack_top && (uintptr_t)rl_main_stack_top > sp &&
            (uintptr_t)rl_main_stack_top - sp < 0x100000)
            hi = (uintptr_t)rl_main_stack_top;
        sz = is_main ? 0x800000 : 0x100000;
        lo = (void *)(hi - sz);
        DEBUG("thread %u: stack bounds from sp: %p-%p", t->tid, lo, (void *)hi);
    } else if (is_main) {
        /* pthread_getattr_np puts the main thread's stack top a little
         * below main's first frames. */
        if (rl_main_stack_top && (char *)rl_main_stack_top > (char *)lo + sz)
            sz = (size_t)((char *)rl_main_stack_top - (char *)lo);
        /* The main thread's stack grows on demand up to the rlimit. */
        struct rlimit rl;
        if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY) {
            char *hi = (char *)lo + sz;
            if (rl.rlim_cur > sz) {
                lo = hi - rl.rlim_cur;
                sz = rl.rlim_cur;
            }
        }
    }
    t->stack_lo = lo;
    t->stack_hi = (char *)lo + sz;

    teb->ExceptionList = SEH_CHAIN_END;
    teb->StackBase = t->stack_hi;
    teb->StackLimit = (char *)t->stack_lo + 0x10000;
    teb->Self = teb;
    teb->UniqueProcess = (DWORD)getpid();
    teb->UniqueThread = t->tid;
    teb->Peb = rl_peb;
    teb->ThreadLocalStoragePointer = (void **)calloc(64, sizeof(void *));
    teb->rl = t;

    install_fs(teb);
    rl_fpu_init();
    return teb;
}

void rl_thread_detach(void)
{
    if (!rl_thread_has_teb())
        return;
    TEB *teb = rl_teb();
    struct rl_thread *t = teb->rl;
    unsigned short zero = 0;
    __asm__ volatile("movw %0, %%fs" ::"r"(zero));
    free(teb->ThreadLocalStoragePointer);
    free(t);
    munmap(teb, sizeof(TEB) + 0x1000);
}

DWORD rl_errno_to_win32(int err)
{
    switch (err) {
    case 0: return ERROR_SUCCESS;
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EACCES: case EPERM: case EROFS: return ERROR_ACCESS_DENIED;
    case EEXIST: return ERROR_ALREADY_EXISTS;
    case EBADF: return ERROR_INVALID_HANDLE;
    case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case EMFILE: case ENFILE: return ERROR_TOO_MANY_OPEN_FILES;
    case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    case ENAMETOOLONG: return ERROR_INVALID_NAME;
    case EBUSY: return ERROR_SHARING_VIOLATION;
    case EPIPE: return ERROR_BROKEN_PIPE;
    default: return ERROR_INVALID_FUNCTION;
    }
}
