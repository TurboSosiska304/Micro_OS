/*
 * Minimal 128-bit integer division helpers for freestanding userland programs.
 * The x86-64 guest links with -nostdlib so libgcc is absent; gfx3d uses
 * __int128 arithmetic that may lower to these helpers.
 */
#include <stdint.h>

typedef __int128 ti_int;
typedef unsigned __int128 tu_int;

static tu_int udivmodti4(tu_int a, tu_int b, tu_int *rem)
{
    tu_int q = 0;
    tu_int r = 0;
    int i;

    if (b == 0) {
        if (rem)
            *rem = 0;
        return 0;
    }
    for (i = 127; i >= 0; i--) {
        r <<= 1;
        r |= (a >> i) & 1;
        if (r >= b) {
            r -= b;
            q |= (tu_int)1 << i;
        }
    }
    if (rem)
        *rem = r;
    return q;
}

ti_int __divti3(ti_int a, ti_int b)
{
    int neg = 0;
    tu_int ua, ub, uq;

    if (a < 0) {
        ua = -(tu_int)a;
        neg = !neg;
    } else {
        ua = (tu_int)a;
    }
    if (b < 0) {
        ub = -(tu_int)b;
        neg = !neg;
    } else {
        ub = (tu_int)b;
    }
    uq = udivmodti4(ua, ub, 0);
    return neg ? -(ti_int)uq : (ti_int)uq;
}

tu_int __udivti3(tu_int a, tu_int b)
{
    return udivmodti4(a, b, 0);
}

ti_int __modti3(ti_int a, ti_int b)
{
    int neg = 0;
    tu_int ua, ub, ur;

    if (a < 0) {
        ua = -(tu_int)a;
        neg = 1;
    } else {
        ua = (tu_int)a;
    }
    if (b < 0) {
        ub = -(tu_int)b;
    } else {
        ub = (tu_int)b;
    }
    (void)udivmodti4(ua, ub, &ur);
    return neg ? -(ti_int)ur : (ti_int)ur;
}

tu_int __umodti3(tu_int a, tu_int b)
{
    tu_int r;
    (void)udivmodti4(a, b, &r);
    return r;
}

/* Combined quotient and remainder, used by GCC when both / and % appear. */
ti_int __divmodti4(ti_int a, ti_int b, ti_int *rem)
{
    int negq = 0;
    int negr = 0;
    tu_int ua, ub, uq, ur;

    if (a < 0) {
        ua = -(tu_int)a;
        negq = 1;
        negr = 1;
    } else {
        ua = (tu_int)a;
    }
    if (b < 0) {
        ub = -(tu_int)b;
        negq = !negq;
    } else {
        ub = (tu_int)b;
    }
    uq = udivmodti4(ua, ub, &ur);
    if (rem) {
        *rem = negr ? -(ti_int)ur : (ti_int)ur;
    }
    return negq ? -(ti_int)uq : (ti_int)uq;
}

tu_int __udivmodti4(tu_int a, tu_int b, tu_int *rem)
{
    return udivmodti4(a, b, rem);
}
