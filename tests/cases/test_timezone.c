#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/clock.h"
#include "kshell/kshell.h"

static k_u64_t g_tz_clock;

static int tz_clock_set(k_u64_t unix_seconds)
{
    g_tz_clock = unix_seconds;
    return 0;
}

static void test_tz_parse(void)
{
    int offset = 99;

    ktest_begin("timezone: parser accepts UTC offsets and refuses garbage");

    KT_CHECK_INT_EQ(k_clock_tz_parse("UTC+3", &offset), 0);
    KT_CHECK_INT_EQ(offset, 180);

    KT_CHECK_INT_EQ(k_clock_tz_parse("UTC-5", &offset), 0);
    KT_CHECK_INT_EQ(offset, -300);

    KT_CHECK_INT_EQ(k_clock_tz_parse("UTC", &offset), 0);
    KT_CHECK_INT_EQ(offset, 0);

    KT_CHECK_INT_EQ(k_clock_tz_parse("UTC+03:00", &offset), 0);
    KT_CHECK_INT_EQ(offset, 180);

    KT_CHECK_INT_EQ(k_clock_tz_parse("UTC+05:30", &offset), 0);
    KT_CHECK_INT_EQ(offset, 330);

    offset = 77;
    KT_CHECK(k_clock_tz_parse("garbage", &offset) != 0);
    KT_CHECK_INT_EQ(offset, 0);

    offset = 77;
    KT_CHECK(k_clock_tz_parse("Europe/Moscow", &offset) != 0);
    KT_CHECK_INT_EQ(offset, 0);

    offset = 77;
    KT_CHECK(k_clock_tz_parse("", &offset) != 0);
    KT_CHECK_INT_EQ(offset, 0);
}

static void test_tz_local_date(void)
{
    char line[32];

    ktest_begin("timezone: k_clock_set_unix + zone gives local date");

    k_clock_register(tz_clock_set);
    g_tz_clock = 0;

    KT_CHECK_INT_EQ(k_clock_set_unix(0), 0);

    k_clock_tz_set(180); /* UTC+3 */
    KT_CHECK_INT_EQ(k_clock_tz_get(), 180);
    KT_CHECK(kshell_time_line_at(k_clock_now_unix(), k_clock_tz_get(), line, sizeof(line)));
    KT_CHECK_STR_EQ(line, "1970-01-01 03:00:00");

    KT_CHECK(kshell_time_line_at(k_clock_now_unix(), 0, line, sizeof(line)));
    KT_CHECK_STR_EQ(line, "1970-01-01 00:00:00");

    k_clock_tz_set(-300); /* UTC-5 */
    KT_CHECK(kshell_time_line_at(36000u, k_clock_tz_get(), line, sizeof(line)));
    KT_CHECK_STR_EQ(line, "1970-01-01 05:00:00");

    k_clock_tz_set(0);
    k_clock_register(NULL);
}

void test_timezone(void)
{
    int old_tz = k_clock_tz_get();

    k_clock_tz_set(0);
    test_tz_parse();
    test_tz_local_date();
    k_clock_tz_set(old_tz);
}
