/* Step 3: runeloader's TEB scheme under box32. core_thread.c's install_fs()
 * (copied verbatim below) allocates a GDT TLS entry with set_thread_area and
 * loads it into %fs with a far "mov fs"; PE code then reads fs:[0x18] (the
 * TEB's self pointer) and fs:[0x00] (the SEH chain head). Both main and a
 * second thread must work, and the native %gs/%fs used by glibc's TLS must
 * survive. Mirrors rl_thread_attach() / rl_thread_detach(). */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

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
    if (syscall(SYS_set_thread_area, &d) != 0) {
        printf("set_thread_area failed: %s\n", strerror(errno));
        exit(2);
    }
    fs_entry = (int)d.entry_number;
    pthread_mutex_unlock(&fs_lock);
    unsigned short sel = (unsigned short)((d.entry_number << 3) | 3);
    __asm__ volatile("movw %0, %%fs" ::"r"(sel));
}

struct teb {
    uint32_t seh;          /* 0x00 */
    uint32_t pad[5];
    uint32_t self;         /* 0x18 */
    uint32_t tag;          /* 0x1c */
};

static int check(const char *who)
{
    struct teb *teb = mmap(NULL, 0x2000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    teb->seh = 0xffffffff;
    teb->self = (uint32_t)(uintptr_t)teb;
    teb->tag = (uint32_t)syscall(SYS_gettid);
    install_fs(teb);
    unsigned short sel;
    uint32_t self, seh, tag;
    __asm__ volatile("movw %%fs, %0" : "=r"(sel));
    __asm__ volatile("movl %%fs:0x18, %0" : "=r"(self));
    __asm__ volatile("movl %%fs:0x00, %0" : "=r"(seh));
    __asm__ volatile("movl %%fs:0x1c, %0" : "=r"(tag));
    /* a write through fs: lands in the TEB */
    __asm__ volatile("movl $0x12345678, %%fs:0x20" ::: "memory");
    uint32_t written = *(volatile uint32_t *)((char *)teb + 0x20);
    /* glibc still works (its own TLS segment is untouched): errno, malloc, printf */
    errno = 0;
    void *m = malloc(100);
    int ok = sel == (unsigned short)((fs_entry << 3) | 3) && self == teb->self && seh == 0xffffffffu &&
             tag == teb->tag && written == 0x12345678u && m && errno == 0;
    printf("%-8s fs=%#x entry=%d fs:[0x18]=%#x (teb %p) fs:[0]=%#x fs:[0x20] write %s -> %s\n", who, sel,
           fs_entry, self, (void *)teb, seh, written == 0x12345678u ? "ok" : "LOST", ok ? "ok" : "FAIL");
    free(m);
    unsigned short zero = 0;
    __asm__ volatile("movw %0, %%fs" ::"r"(zero));
    return !ok;
}

static void *thread_main(void *arg)
{
    *(int *)arg = check("thread");
    return NULL;
}

int main(void)
{
    int bad = check("main");
    int tbad = 1;
    pthread_t t;
    pthread_create(&t, NULL, thread_main, &tbad);
    pthread_join(t, NULL);
    bad += tbad;
    /* and once more on the main thread after the thread's entry was reused */
    bad += check("main2");
    printf(bad ? "tebfs: FAIL\n" : "tebfs: OK\n");
    return bad != 0;
}
