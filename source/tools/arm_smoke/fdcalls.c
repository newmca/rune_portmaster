/* Probe: which fcntl/ioctl forms box64's 32-bit mode forwards correctly. */
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    int which = argc > 1 ? argv[1][0] - '0' : 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct stat st;
    printf("socket %d, fstat(1) %d\n", s, fstat(1, &st));
    fflush(stdout);
    if (which == 0 || which == 1) { printf("F_GETFD: %d\n", fcntl(1, F_GETFD)); fflush(stdout); }
    if (which == 0 || which == 2) { printf("F_GETFL: %d\n", fcntl(s, F_GETFL)); fflush(stdout); }
    if (which == 0 || which == 3) { printf("F_SETFL: %d\n", fcntl(s, F_SETFL, O_NONBLOCK)); fflush(stdout); }
    if (which == 0 || which == 4) { int on = 1; printf("FIONBIO: %d\n", ioctl(s, FIONBIO, &on)); fflush(stdout); }
    if (which == 0 || which == 5) { int n = -1; printf("FIONREAD: %d n=%d\n", ioctl(s, FIONREAD, &n), n); fflush(stdout); }
    return 0;
}
