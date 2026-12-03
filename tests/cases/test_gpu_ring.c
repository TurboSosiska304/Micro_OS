/*
 * Micro OS — the GPU ring contract (2.8, G8).
 *
 * The ring is a contract before it is a device: batches go in, fences come
 * out, and the simulator executes the work on CPU so the ring, the wrap and
 * the wait can be proven without hardware.
 */
#include "ktest.h"
#include "tests/tests.h"

#include "kernel/errno.h"
#include "kernel/gpu_ring.h"
#include "kernel/sched.h"
#include "kernel/wait.h"

#include <string.h>

#define RING_TEST_BATCHES 1000u
#define RING_TEST_ELEMS 16u

static k_u8_t g_big_ring_buf[64u * 1024u];
static k_u8_t g_small_ring_buf[256u];

struct ring_test_work {
    k_i32_t src[RING_TEST_ELEMS];
    k_i32_t dst[RING_TEST_ELEMS];
    struct k_gpu_work work;
};

static void ring_test_fill(struct ring_test_work *w, k_u32_t seed)
{
    k_u32_t i;

    memset(w->dst, 0xAA, sizeof(w->dst));
    for (i = 0u; i < RING_TEST_ELEMS; i++) {
        w->src[i] = (k_i32_t)(seed * 17u + i * 3u + 1u);
    }
    w->work.dst = w->dst;
    w->work.src = w->src;
    w->work.count = RING_TEST_ELEMS;
    w->work.a = (k_i32_t)(seed % 7u + 1u);
    w->work.b = (k_i32_t)(seed % 11u);
}

static bool ring_test_check(const struct ring_test_work *w)
{
    k_u32_t i;

    for (i = 0u; i < RING_TEST_ELEMS; i++) {
        k_i32_t want = (w->work.a * w->src[i]) + w->work.b;
        if (w->dst[i] != want) {
            return false;
        }
    }
    return true;
}

static void test_gpu_ring_1000(void)
{
    static struct ring_test_work works[RING_TEST_BATCHES];
    static k_u64_t fences[RING_TEST_BATCHES];
    k_u32_t i;
    k_u64_t last = K_GPU_FENCE_NONE;

    ktest_begin("gpu_ring: 1000 batches, 1000 fences, results correct");

    k_gpu_ring_set_buffer(g_big_ring_buf, sizeof(g_big_ring_buf));
    k_gpu_ring_reset();
    k_gpu_ring_set_device(k_gpu_ring_sim_device());

    for (i = 0u; i < RING_TEST_BATCHES; i++) {
        ring_test_fill(&works[i], i);
        fences[i] = k_gpu_ring_submit(&works[i].work, sizeof(works[i].work));
        KT_CHECK(fences[i] != K_GPU_FENCE_NONE);
        if (i > 0u) {
            KT_CHECK(fences[i] > last);
        }
        last = fences[i];
    }

    KT_CHECK(last != K_GPU_FENCE_NONE);
    k_gpu_ring_complete(last);

    for (i = 0u; i < RING_TEST_BATCHES; i++) {
        KT_CHECK_INT_EQ(k_gpu_ring_wait(fences[i], 1000u), 0);
        KT_CHECK(ring_test_check(&works[i]));
    }

    KT_CHECK_INT_EQ(k_gpu_ring_completed_count(), RING_TEST_BATCHES);
    KT_CHECK(k_gpu_ring_completed() >= last);
}

static void test_gpu_ring_wrap(void)
{
    enum { SLOTS = 4u, TOTAL = 40u };
    struct ring_test_work ws[SLOTS];
    k_u64_t fences[SLOTS];
    k_u32_t seeds[SLOTS];
    k_u32_t head = 0u;
    k_u32_t count = 0u;
    k_u32_t done = 0u;
    k_u32_t submitted = 0u;
    k_u64_t prev = K_GPU_FENCE_NONE;

    ktest_begin("gpu_ring: wrap, batches bigger than ring, no loss, in order");

    k_gpu_ring_set_buffer(g_small_ring_buf, sizeof(g_small_ring_buf));
    k_gpu_ring_reset();
    k_gpu_ring_set_device(k_gpu_ring_sim_device());

    while (done < TOTAL) {
        while (submitted < TOTAL && count < SLOTS) {
            k_u32_t slot = (head + count) % SLOTS;
            k_u64_t fence;

            seeds[slot] = 100u + submitted;
            ring_test_fill(&ws[slot], seeds[slot]);
            fence = k_gpu_ring_submit(&ws[slot].work, sizeof(ws[slot].work));
            KT_CHECK(fence != K_GPU_FENCE_NONE);
            if (fence == K_GPU_FENCE_NONE) {
                return;
            }
            if (prev != K_GPU_FENCE_NONE) {
                KT_CHECK(fence > prev);
            }
            prev = fence;
            fences[slot] = fence;
            count++;
            submitted++;
        }

        /* Complete the oldest fence: this frees space and forces wrap. */
        {
            k_u32_t slot = head % SLOTS;
            k_u64_t fence = fences[slot];

            k_gpu_ring_complete(fence);
            KT_CHECK_INT_EQ(k_gpu_ring_wait(fence, 1000u), 0);
            KT_CHECK(ring_test_check(&ws[slot]));
            KT_CHECK(k_gpu_ring_completed() >= fence);

            head = (head + 1u) % SLOTS;
            count--;
            done++;
        }
    }

    KT_CHECK_INT_EQ(k_gpu_ring_completed_count(), TOTAL);
}

static void test_gpu_ring_timeout(void)
{
    struct ring_test_work w;
    k_u64_t fence;
    k_u64_t t0;
    k_u64_t dt;
    int rc;

    ktest_begin("gpu_ring: stuck device -> wait returns KERR_TIMEOUT");

    k_gpu_ring_set_buffer(g_big_ring_buf, sizeof(g_big_ring_buf));
    k_gpu_ring_reset();
    k_gpu_ring_set_device(k_gpu_ring_sim_device());

    ring_test_fill(&w, 7u);
    fence = k_gpu_ring_submit(&w.work, sizeof(w.work));
    KT_CHECK(fence != K_GPU_FENCE_NONE);

    /* Do not call complete(): the device is "stuck". */
    t0 = k_sched_uptime_ms();
    rc = k_gpu_ring_wait(fence, 50u);
    dt = k_sched_uptime_ms() - t0;

    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);
    KT_CHECK(dt >= 40u);
    KT_CHECK(dt < 2000u);
    KT_CHECK_INT_EQ(k_gpu_ring_completed_count(), 0u);
}

static void test_gpu_ring_order(void)
{
    struct ring_test_work w1, w2, w3;
    k_u64_t f1, f2, f3;
    int rc;

    ktest_begin("gpu_ring: fence N only after all previous");

    k_gpu_ring_set_buffer(g_big_ring_buf, sizeof(g_big_ring_buf));
    k_gpu_ring_reset();
    k_gpu_ring_set_device(k_gpu_ring_sim_device());

    ring_test_fill(&w1, 1u);
    ring_test_fill(&w2, 2u);
    ring_test_fill(&w3, 3u);

    f1 = k_gpu_ring_submit(&w1.work, sizeof(w1.work));
    f2 = k_gpu_ring_submit(&w2.work, sizeof(w2.work));
    f3 = k_gpu_ring_submit(&w3.work, sizeof(w3.work));
    KT_CHECK(f1 != K_GPU_FENCE_NONE);
    KT_CHECK(f2 > f1);
    KT_CHECK(f3 > f2);

    KT_CHECK_INT_EQ(k_gpu_ring_completed_count(), 0u);
    KT_CHECK(k_gpu_ring_completed() < f1);

    /* Complete only up to f1: f2/f3 must remain pending. */
    k_gpu_ring_complete(f1);
    KT_CHECK_INT_EQ(k_gpu_ring_wait(f1, 1000u), 0);
    KT_CHECK_INT_EQ(k_gpu_ring_completed_count(), 1u);
    KT_CHECK(k_gpu_ring_completed() == f1);
    KT_CHECK(ring_test_check(&w1));

    rc = k_gpu_ring_wait(f2, 20u);
    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);
    KT_CHECK_INT_EQ(k_gpu_ring_completed_count(), 1u);
    KT_CHECK(k_gpu_ring_completed() < f2);

    /* Complete up to f3: f2 then f3, in order. */
    k_gpu_ring_complete(f3);
    KT_CHECK_INT_EQ(k_gpu_ring_wait(f2, 1000u), 0);
    KT_CHECK_INT_EQ(k_gpu_ring_wait(f3, 1000u), 0);
    KT_CHECK_INT_EQ(k_gpu_ring_completed_count(), 3u);
    KT_CHECK(k_gpu_ring_completed() >= f3);
    KT_CHECK(ring_test_check(&w2));
    KT_CHECK(ring_test_check(&w3));
}

void test_gpu_ring(void)
{
    /* Start clean: a leftover handle from a previous run leaks under ASAN. */
    (void)k_gpu_ring_shutdown();

    test_gpu_ring_1000();
    KT_CHECK_INT_EQ(k_gpu_ring_shutdown(), 0);

    test_gpu_ring_wrap();
    KT_CHECK_INT_EQ(k_gpu_ring_shutdown(), 0);

    test_gpu_ring_timeout();
    KT_CHECK_INT_EQ(k_gpu_ring_shutdown(), 0);

    test_gpu_ring_order();
    /* The lock the ring took lazily does not outlive the test. */
    KT_CHECK_INT_EQ(k_gpu_ring_shutdown(), 0);
}
