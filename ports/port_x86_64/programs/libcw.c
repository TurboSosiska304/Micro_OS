/* Gate helper: write to libc.mox text VA. Must fault (EFAULT), not survive. */
#include <stdio.h>

int main(void)
{
    volatile unsigned char *p = (volatile unsigned char *)0x08000050UL;

    *p = 0x90;
    puts("SURVIVED");
    return 0;
}
