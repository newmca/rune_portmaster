/* Diagnostic: the fixed low addresses runeloader needs. The game's modules
 * map at 0x10000000-0x11200000; box32 must give a 32-bit process the real
 * low address space (MAP_FIXED_NOREPLACE there, hints below 4 GiB). */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

static int try(const char *what, void *want, size_t len, int flags)
{
    void *p = mmap(want, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | flags, -1, 0);
    if (p == MAP_FAILED) {
        printf("%-34s want %p len %#zx: FAILED (%s)\n", what, want, len, strerror(errno));
        return 1;
    }
    memset(p, 0xa5, len < 0x10000 ? len : 0x10000);
    printf("%-34s want %p len %#zx: got %p%s\n", what, want, len, p, p == want ? "" : " (moved)");
    return want && p != want;
}

int main(void)
{
    int bad = 0;
    bad += try("fixed 0x10000000 (rune.exe)", (void *)0x10000000, 0x1200000, MAP_FIXED_NOREPLACE);
    bad += try("fixed 0x00400000", (void *)0x00400000, 0x100000, MAP_FIXED_NOREPLACE);
    bad += try("fixed 0x00150000", (void *)0x00150000, 0x10000, MAP_FIXED_NOREPLACE);
    bad += try("fixed 0x7c000000", (void *)0x7c000000, 0x100000, MAP_FIXED_NOREPLACE);
    bad += try("hint 0x20000000", (void *)0x20000000, 0x100000, 0);
    void *p = mmap(NULL, 0x100000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    printf("%-34s got %p\n", "anywhere", p);
    bad += (unsigned long)p >= 0x100000000ul;
    printf(bad ? "mmap_fixed: FAIL (%d)\n" : "mmap_fixed: OK\n", bad);
    return bad != 0;
}
