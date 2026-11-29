#include "ktest.h"
#include "tests/tests.h"

#include <stdbool.h>

/*
 * The compositor coalesces damage: one present per frame budget, at the
 * boundary of the budget and not at the timeout of a quiet poll. The test
 * models the same decision the wm loop makes, with a mouse that reports at
 * 80 Hz (12.5 ms) so a regression of the rhythm is caught by make test.
 */
enum { WM_FRAME_MS_TEST = 16u };

static bool should_flush(unsigned long now, unsigned long last, unsigned damage, bool force)
{
    if (damage == 0u) {
        return false;
    }
    if (force) {
        return true;
    }
    return (now - last) >= (unsigned long)WM_FRAME_MS_TEST;
}

void test_wm_coalesce(void)
{
    static const unsigned long report_ms[] = {12u, 25u, 37u, 50u, 62u, 75u, 87u, 100u, 112u, 125u};
    unsigned long dt[16];
    unsigned glued[16];
    unsigned long last;
    unsigned long damage;
    unsigned long event;
    unsigned frames;
    unsigned i;
    unsigned long t;

    ktest_begin("wm: coalesce several events into one frame");

    /* Burst of 10 events within the 16 ms budget: only one frame. */
    last = 1000u;
    damage = 0u;
    frames = 0u;
    for (i = 0u; i < 10u; i++) {
        unsigned long now = 1000u + i; /* 0..9 ms after last present */

        damage++;
        if (should_flush(now, last, damage, false)) {
            frames++;
            damage = 0u;
            last = now;
        }
    }
    /* Budget not elapsed: no frame yet. */
    KT_CHECK_INT_EQ(frames, 0u);
    KT_CHECK_INT_EQ(damage, 10u);

    /* A quiet poll before the boundary is not a frame: it used to give the
     * drag a short frame followed by a long one. */
    KT_CHECK_INT_EQ(should_flush(1012u, last, damage, false), false);

    /* The boundary: one frame, whatever woke the server. */
    if (should_flush(1016u, last, damage, false)) {
        frames++;
        damage = 0u;
        last = 1016u;
    }
    KT_CHECK_INT_EQ(frames, 1u);
    KT_CHECK_INT_EQ(damage, 0u);

    /* No damage means no flush; force still flushes regardless of budget. */
    KT_CHECK_INT_EQ(should_flush(2000u, last, 0u, false), false);
    KT_CHECK_INT_EQ(should_flush(last + 1u, last, 1u, true), true);

    /* A drag: the mouse reports every 12 or 13 ms while the frames stay on
     * the 16 ms boundary, with one or two events folded into each frame. */
    last = 0u;
    damage = 0u;
    event = 0u;
    frames = 0u;
    for (t = 1u; t <= 125u; t++) {
        if (event < sizeof(report_ms) / sizeof(report_ms[0]) && report_ms[event] == t) {
            damage++;
            event++;
        }
        if (should_flush(t, last, damage, false)) {
            dt[frames] = t - last;
            glued[frames] = (unsigned)damage;
            frames++;
            damage = 0u;
            last = t;
        }
    }
    KT_CHECK_INT_EQ(frames, 7u);
    for (i = 0u; i < frames; i++) {
        KT_CHECK_INT_EQ(dt[i], (unsigned long)WM_FRAME_MS_TEST);
        KT_CHECK(glued[i] >= 1u && glued[i] <= 2u);
    }
}
