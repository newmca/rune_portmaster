/* Probe: x87 state save/restore paths that runeloader's msvcr90 math uses. */
#include <math.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned char img[108];
    double out1 = 0, out2 = 0, in1 = 2.5, in2 = 7.25;
    /* push two values, fnsave, read ST0/ST1 back from the image */
    __asm__ volatile(
        "fldl %3\n\t"          /* ST1 = 2.5 after next load */
        "fldl %4\n\t"          /* ST0 = 7.25 */
        "fnsave %2\n\t"
        "fldt 28+%2\n\t"       /* ST0 image */
        "fstpl %0\n\t"
        "fldt 38+%2\n\t"       /* ST1 image */
        "fstpl %1\n\t"
        "frstor %2\n\t"
        "fstp %%st(0)\n\t"
        "fstp %%st(0)\n\t"
        : "=m"(out1), "=m"(out2), "=m"(img) : "m"(in1), "m"(in2));
    printf("fnsave image: ST0=%g (want 7.25) ST1=%g (want 2.5)\n", out1, out2);
    unsigned short cw, sw, tw;
    memcpy(&cw, img, 2); memcpy(&sw, img + 4, 2); memcpy(&tw, img + 8, 2);
    printf("fnsave header: cw=%04x sw=%04x tw=%04x\n", cw, sw, tw);

    /* frstor keeps values: push, save, restore, pop */
    double r = 0;
    __asm__ volatile("fldl %1\n\tfnsave %2\n\tfrstor %2\n\tfstpl %0" : "=m"(r) : "m"(in2), "m"(img));
    printf("fnsave/frstor round trip: %g (want 7.25)\n", r);

    volatile double x = 2.0, y = 10.0;
    printf("host pow(2,10) = %g\n", pow(x, y));

    /* fyl2x / f2xm1 / fscale */
    double l = 0, e = 0;
    __asm__ volatile("fld1\n\tfldl %1\n\tfyl2x\n\tfstpl %0" : "=m"(l) : "m"(y));
    printf("fyl2x log2(10) = %.6f (want 3.321928)\n", l);
    double half = 0.5;
    __asm__ volatile("fldl %1\n\tf2xm1\n\tfstpl %0" : "=m"(e) : "m"(half));
    printf("f2xm1(0.5) = %.6f (want 0.414214)\n", e);
    double s = 0, three = 3.0;
    __asm__ volatile("fldl %1\n\tfld1\n\tfscale\n\tfstp %%st(1)\n\tfstpl %0" : "=m"(s) : "m"(three));
    printf("fscale 1*2^3 = %g (want 8)\n", s);
    return 0;
}
