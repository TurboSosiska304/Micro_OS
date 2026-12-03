/*
 * Micro OS — the clean end of the machine (ADR 0050).
 *
 * The tests of the file are about the half of a shutdown that has an answer:
 * the sync and the flush. The last step (the port takes the power down)
 * does not return, so a test that reached it would take the process of the
 * whole suite with it; what is checked here is the refusal that keeps the
 * machine alive - the rule of ADR 0041 that the data is worth more than the
 * speed of a shutdown.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/blockdev.h"
#include "kernel/clock.h"
#include "kernel/errno.h"
#include "kernel/ksys.h"
#include "kernel/power.h"
#include "port_host.h"

#define TEST_SECTORS 8
#define TEST_SECTOR_SIZE 16

static int power_read(void *ctx, k_u32_t sector, void *buf, k_size_t count)
{
    K_UNUSED(ctx);
    K_UNUSED(sector);

    memset(buf, 0, count * TEST_SECTOR_SIZE);
    return 0;
}

static int power_write(void *ctx, k_u32_t sector, const void *buf, k_size_t count)
{
    K_UNUSED(ctx);
    K_UNUSED(sector);
    K_UNUSED(buf);
    K_UNUSED(count);

    return 0;
}

static int s_sync_calls;
static int s_sync_answer;

static int power_sync(void *ctx)
{
    K_UNUSED(ctx);

    s_sync_calls++;
    return s_sync_answer;
}

static const struct k_blockdev_ops s_ops = {
    .read = power_read,
    .write = power_write,
    .erase = NULL,
    .sync = power_sync,
};

static const struct k_blockdev s_device = {
    .name = "power0",
    .sector_size = TEST_SECTOR_SIZE,
    .sectors = TEST_SECTORS,
    .ops = &s_ops,
    .ctx = NULL,
};

/* --- the flush of every disk --------------------------------------------- */

static void test_power_sync_all(void)
{
    int rc;

    s_sync_calls = 0;
    s_sync_answer = 0;

    KT_CHECK_INT_EQ(k_blockdev_register(&s_device), 0);

    rc = k_blockdev_sync_all();

    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK(s_sync_calls >= 1);

    KT_CHECK_INT_EQ(k_blockdev_unregister(&s_device), 0);
}

/*
 * The negative of the whole lane: a disk that does not answer the flush is
 * a machine that stays on. The pre-flight sync reports the failure honestly.
 * On a port that cannot power down, k_power_shutdown refuses before the
 * clean sequence for the same reason it must never simulate a shutdown.
 */
static void test_power_flush_failure_keeps_the_machine_on(void)
{
    int rc;

    s_sync_calls = 0;
    s_sync_answer = -1;

    KT_CHECK_INT_EQ(k_blockdev_register(&s_device), 0);

    rc = k_power_sync();
    KT_CHECK_INT_EQ(rc, KERR_IO);
    KT_CHECK(s_sync_calls >= 1);

    rc = k_power_shutdown(K_POWER_OFF, false);
    if (k_port_power_supported(K_POWER_OFF)) {
        KT_CHECK_INT_EQ(rc, KERR_IO);
    } else {
        KT_CHECK_INT_EQ(rc, KERR_NOTSUP);
    }
    KT_CHECK(!k_power_ending());

    KT_CHECK_INT_EQ(k_blockdev_unregister(&s_device), 0);

    s_sync_answer = 0;
}

/* The names the log of the clean end prints. */
static void test_power_action_names(void)
{
    KT_CHECK_STR_EQ(k_power_action_name(K_POWER_HALT), "halt");
    KT_CHECK_STR_EQ(k_power_action_name(K_POWER_OFF), "off");
    KT_CHECK_STR_EQ(k_power_action_name(K_POWER_REBOOT), "reboot");
}

/*
 * The host is a process, not a board: it must refuse power actions honestly
 * instead of exiting and pretending the machine went down.
 */
static void test_power_host_not_supported(void)
{
    if (ksys_name(KSYS_POWER) == NULL) {
        ksys_init();
    }

    KT_CHECK_INT_EQ(k_power_shutdown(K_POWER_OFF, false), KERR_NOTSUP);
    KT_CHECK(!k_power_ending());
    KT_CHECK_INT_EQ(k_power_shutdown(K_POWER_HALT, false), KERR_NOTSUP);
    KT_CHECK(!k_power_ending());
    KT_CHECK_INT_EQ(k_power_shutdown(K_POWER_REBOOT, false), KERR_NOTSUP);
    KT_CHECK(!k_power_ending());

    KT_CHECK_INT_EQ((int)ksys_call(KSYS_POWER, KSYS_POWER_OFF, 0, 0, 0, 0, 0), KERR_NOTSUP);
    KT_CHECK_INT_EQ((int)ksys_call(KSYS_POWER, KSYS_POWER_HALT, 0, 0, 0, 0, 0), KERR_NOTSUP);
    KT_CHECK_INT_EQ((int)ksys_call(KSYS_POWER, KSYS_POWER_REBOOT, KSYS_POWER_FORCE, 0, 0, 0, 0),
                    KERR_NOTSUP);
}

static k_u64_t s_test_clock;

static int test_clock_set(k_u64_t unix_seconds)
{
    s_test_clock = unix_seconds;
    return 0;
}

static void test_power_sleep_fake(void)
{
    k_u64_t before;
    k_u64_t after;
    int rc;

    k_clock_register(test_clock_set);
    s_test_clock = 1000;
    KT_CHECK_INT_EQ(k_clock_set_unix(1000), 0);

    port_host_sleep_set_fake(true);
    before = k_clock_now_unix();

    rc = k_power_sleep(10);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK(port_host_sleep_restore_called());

    /* Host gate: the context was saved and restored (fields checked). */
    KT_CHECK(port_host_sleep_context_restored());
    KT_CHECK(port_host_sleep_saved_rip() != 0u);
    KT_CHECK(port_host_sleep_saved_rsp() != 0u);
    KT_CHECK(port_host_sleep_saved_rbp() != 0u);
    KT_CHECK(port_host_sleep_saved_cr3() != 0u);
    KT_CHECK(port_host_sleep_saved_cr0() != 0u);
    KT_CHECK(port_host_sleep_saved_cr4() != 0u);
    KT_CHECK((port_host_sleep_saved_rflags() & 0x2u) != 0u);

    after = k_clock_now_unix();
    KT_CHECK(after >= before + 10u);

    /* Tasks continue working after the fake sleep. */
    KT_CHECK_INT_EQ(k_power_sync(), 0);

    port_host_sleep_set_fake(false);
    k_clock_register(NULL);
}

static void test_power_sleep_not_supported(void)
{
    port_host_sleep_set_fake(false);
    KT_CHECK_INT_EQ(k_power_sleep(1), KERR_NOTSUP);
}

/*
 * The sleep an uninitialised port cannot take is a refusal, not a page
 * fault: the host port has no fake S3 wired and must answer KERR_NOTSUP.
 */
static void test_power_sleep_uninitialised_port_refused(void)
{
    port_host_sleep_set_fake(false);
    KT_CHECK_INT_EQ(k_power_sleep(10), KERR_NOTSUP);
}

static void test_power_failed_s5_leaves_machine_alive(void)
{
    int rc;

    port_host_power_set_fake(true, KERR_NOTSUP);

    rc = k_power_shutdown(K_POWER_OFF, false);
    KT_CHECK_INT_EQ(rc, KERR_NOTSUP);
    KT_CHECK(!k_power_ending());

    /* The machine is still alive: a sync still works. */
    KT_CHECK_INT_EQ(k_power_sync(), 0);

    port_host_power_set_fake(false, 0);
}

void test_power(void)
{
    test_power_action_names();
    test_power_sync_all();
    test_power_flush_failure_keeps_the_machine_on();
    test_power_host_not_supported();
    test_power_sleep_fake();
    test_power_sleep_not_supported();
    test_power_sleep_uninitialised_port_refused();
    test_power_failed_s5_leaves_machine_alive();
}
