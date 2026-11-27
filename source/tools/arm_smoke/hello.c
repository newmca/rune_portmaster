/* Step 1: a plain i386 program under box64 (libc forwarding, stdio). */
#include <stdio.h>
#include <unistd.h>
int main(void)
{
    printf("hello from i386 (pid %d, sizeof(void*)=%zu)\n", (int)getpid(), sizeof(void *));
    return 0;
}
