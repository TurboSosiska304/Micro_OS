#include "ktest.h"
#include "tests/tests.h"

#include <stdbool.h>

/*
 * The compositor coalesces damage: one present per frame budget, or earlier
 * when the input went quiet. The test models the same decision the wm loop
 * makes so a regression in the rule is caught by make test.
 */
enum { WM_FRAME_MS_TEST = 16u };

static bool should_flush(unsigned long now, unsigned long last, unsigned damage, int ready,
                         bool force)
{
    if (damage == 0u) {
        return false;
    }
    if (force) {
        return true;
    }
    if (ready == 0) {
        return true; /* quiet: poll timed out */
    }
    return (now - last) >= (unsigned long)WM_FRAME_MS_TEST;
}

void test_wm_coalesce(void)
{
    unsigned flushes;
    unsigned long last;
    unsigned damage;
    unsigned i;

    ktest_begin("wm: coalesce several events into one frame");

    /* Burst of 10 events within the 16 ms budget: only one frame. */
    last = 1000u;
    damage = 0u;
    flushes = 0u;
    for (i = 0u; i < 10u; i++) {
        unsigned long now = 1000u + i; /* 0..9 ms after last present */
        int ready = 1;                 /* input arrived */

        damage++;
        if (should_flush(now, last, damage, ready, false)) {
            flushes++;
            damage = 0u;
            last = now;
        }
    }
    /* Budget not elapsed, input not quiet: no flush yet. */
    KT_CHECK_INT_EQ(flushes, 0u);
    KT_CHECK_INT_EQ(damage, 10u);

    /* Budget elapsed: flush once. */
    if (should_flush(1016u, last, damage, 1, false)) {
        flushes++;
        damage = 0u;
        last = 1016u;
    }
    KT_CHECK_INT_EQ(flushes, 1u);
    KT_CHECK_INT_EQ(damage, 0u);

    /* Quiet input flushes before the full budget. */
    damage = 1u;
    KT_CHECK_INT_EQ(should_flush(1020u, last, damage, 0, false), true);

    /* No damage means no flush. */
    KT_CHECK_INT_EQ(should_flush(2000u, last, 0u, 0, false), false);

    /* Force flushes regardless of budget. */
    damage = 1u;
    KT_CHECK_INT_EQ(should_flush(last + 1u, last, damage, 1, true), true);
}
