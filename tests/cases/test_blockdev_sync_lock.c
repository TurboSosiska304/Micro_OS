/*
 * Micro OS — a sync must not hold the lock of the cache across a device wait.
 *
 * The device of this test answers only after another task has read through
 * the cached view. If the write-back or the barrier of a sync keeps the lock
 * of the block layer while it waits, that reader never gets in and the
 * device gives up; the test then fails instead of hanging the suite.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/blockdev.h"
#include "kernel/errno.h"
#include "kernel/sched.h"
#include "kernel/task.h"

#define GATED_SECTORS 16u
#define GATED_SIZE 32u
#define GATED_WAIT_MS 300u

static k_u8_t s_medium[GATED_SECTORS][GATED_SIZE];
static volatile k_u32_t s_request_seq;
static volatile k_u32_t s_answer_seq;
static volatile bool s_helper_done;

/* Wait for a task that has to enter the cache to answer this one request. */
static void gate_wait(void)
{
    k_u32_t want = __atomic_add_fetch(&s_request_seq, 1u, __ATOMIC_RELAXED);
    k_u32_t i;

    for (i = 0; i < GATED_WAIT_MS && __atomic_load_n(&s_answer_seq, __ATOMIC_RELAXED) < want; i++) {
        k_sched_sleep_ms(1);
    }
}

static bool gate_answered(void)
{
    return __atomic_load_n(&s_answer_seq, __ATOMIC_RELAXED) >=
           __atomic_load_n(&s_request_seq, __ATOMIC_RELAXED);
}

static int gated_read(void *ctx, k_u32_t sector, void *buf, k_size_t count)
{
    K_UNUSED(ctx);

    if (sector + count > GATED_SECTORS) {
        return -1;
    }

    memcpy(buf, s_medium[sector], count * GATED_SIZE);

    return 0;
}

static int gated_write(void *ctx, k_u32_t sector, const void *buf, k_size_t count)
{
    K_UNUSED(ctx);

    if (sector + count > GATED_SECTORS) {
        return -1;
    }

    /* The write-back of a sync runs here: the lock of the cache has to be
     * free, or the task that answers cannot read through the view. */
    gate_wait();

    if (!gate_answered()) {
        return KERR_IO;
    }

    memcpy(s_medium[sector], buf, count * GATED_SIZE);

    return 0;
}

static int gated_sync(void *ctx)
{
    K_UNUSED(ctx);

    /* The barrier itself is a device wait as well. cache_sync used to drop
     * its lock here already; the test keeps the two halves together. */
    gate_wait();

    return gate_answered() ? 0 : KERR_IO;
}

static const struct k_blockdev_ops s_ops = {
    .read = gated_read,
    .write = gated_write,
    .erase = NULL,
    .sync = gated_sync,
};

static const struct k_blockdev s_gated = {
    .name = "gated0",
    .sector_size = GATED_SIZE,
    .sectors = GATED_SECTORS,
    .ops = &s_ops,
    .ctx = NULL,
};

static void answer_task(void *arg)
{
    const struct k_blockdev *view = arg;
    k_u8_t buf[GATED_SIZE];
    k_u32_t done = 0;
    k_u32_t i;

    for (;;) {
        for (i = 0; i < GATED_WAIT_MS && __atomic_load_n(&s_request_seq, __ATOMIC_RELAXED) <= done;
             i++) {
            k_sched_sleep_ms(1);
        }

        if (__atomic_load_n(&s_request_seq, __ATOMIC_RELAXED) <= done) {
            break;
        }

        /* A sector outside the dirty run: the answer needs the cache lock,
         * not a write of the box the sync is flushing. */
        view->ops->read(view->ctx, 9, buf, 1);
        done = __atomic_add_fetch(&s_answer_seq, 1u, __ATOMIC_RELAXED);
    }

    s_helper_done = true;
}

void test_blockdev_sync_lock(void)
{
    const struct k_blockdev *view;
    struct task *helper;
    k_u8_t buf[GATED_SIZE];
    k_u32_t i;

    ktest_begin("blockdev-sync-lock");

    memset(s_medium, 0, sizeof(s_medium));
    __atomic_store_n(&s_request_seq, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_answer_seq, 0u, __ATOMIC_RELAXED);
    s_helper_done = false;

    KT_CHECK_INT_EQ(k_blockdev_register_cached_sized(&s_gated, true, 4), 0);

    view = k_blockdev_find("gated0");
    KT_CHECK(view != NULL);

    if (view == NULL) {
        return;
    }

    helper = task_create("gate-answer", answer_task, (void *)view, TASK_PRIO_DEFAULT);
    KT_CHECK(helper != NULL);

    if (helper == NULL) {
        (void)k_blockdev_unregister(view);
        return;
    }

    /*
     * Warm three clean boxes first: the reader of the answer must not evict
     * the dirty box of the sync on its way in, or the test would gate a
     * second, unrelated write-back instead of the one it measures.
     */
    for (i = 0; i < 3u; i++) {
        KT_CHECK_INT_EQ(view->ops->read(view->ctx, 6u + (k_u32_t)i, buf, 1), 0);
    }

    for (i = 0; i < GATED_SIZE; i++) {
        buf[i] = (k_u8_t)(i + 1u);
    }

    /* One dirty box: the sync has to write it back and then ask the device
     * for the barrier. Both waits are gated on the reader. */
    KT_CHECK_INT_EQ(view->ops->write(view->ctx, 2, buf, 1), 0);
    KT_CHECK_INT_EQ(view->ops->sync(view->ctx), 0);
    KT_CHECK_INT_EQ(__atomic_load_n(&s_answer_seq, __ATOMIC_RELAXED), 2u);

    for (i = 0; i < 2u * GATED_WAIT_MS && !s_helper_done; i++) {
        k_sched_sleep_ms(1);
    }

    KT_CHECK(s_helper_done);

    /* A helper that did not finish may still be inside a read of the view. */
    if (s_helper_done) {
        k_u32_t w;

        for (w = 0; w < 2000u; w++) {
            struct task *t = task_by_pid(helper->pid);

            /*
             * The state is read through the accessor that takes the lock of
             * the scheduler: the task writes its own state on the way out
             * (k_sched_task_terminated), and a raw read of the field is the
             * race the race detector found in this poll.
             */
            if (task_state_of(t) == TASK_STATE_ZOMBIE) {
                break;
            }

            k_sched_sleep_ms(1);
        }

        KT_CHECK_INT_EQ(task_reap(helper->pid), 0);
        KT_CHECK_INT_EQ(k_blockdev_unregister(view), 0);
    }
}
