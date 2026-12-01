#include "ktest.h"
#include "tests/tests.h"

#include "kernel/cpu.h"
#include "kernel/port.h"
#include "kernel/sched.h"
#include "kernel/sysinfo.h"

static k_u64_t total_idle_ms(void)
{
    k_u32_t cpus = k_cpu_count();
    k_u32_t i;
    k_u64_t total = 0u;

    for (i = 0u; i < cpus; i++) {
        total += k_sysinfo_idle_ms(i);
    }

    return total;
}

static void test_idle_grows(void)
{
    k_u64_t before;
    k_u64_t after;
    k_u64_t delta;

    ktest_begin("idle: idle time grows on an idle machine");

    before = total_idle_ms();
    k_sched_sleep_ms(200u);
    after = total_idle_ms();
    delta = after - before;

    K_UNUSED(before);
    K_UNUSED(after);
    KT_CHECK(delta >= 50u);
}

static void test_idle_stops_under_load(void)
{
    k_u32_t cpu = k_port_cpu_id();
    k_u64_t before;
    k_u64_t after;
    k_u64_t delta;
    k_u64_t start;

    ktest_begin("idle: idle time does not grow while a task spins");

    /* Let the system settle so we measure the spin, not a wake-up. */
    k_sched_sleep_ms(20u);

    before = k_sysinfo_idle_ms(cpu);
    start = k_port_uptime_us();

    while (k_port_uptime_us() - start < 200000u) {
        /* Busy work: no sleep, so this CPU should not account idle time. */
    }

    after = k_sysinfo_idle_ms(cpu);
    delta = after - before;

    K_UNUSED(before);
    K_UNUSED(after);
    K_UNUSED(cpu);
    KT_CHECK(delta <= 40u);
}

void test_idle(void)
{
    k_u32_t i;
    k_u32_t cpus = k_cpu_count();

    ktest_begin("idle: sysinfo reports per-cpu idle time");

    KT_CHECK(cpus >= 1u);
    for (i = 0u; i < cpus; i++) {
        /* The call must be safe and monotonic in the weak sense: it returns a value. */
        (void)k_sysinfo_idle_ms(i);
    }
    KT_CHECK_INT_EQ(k_sysinfo_idle_ms(cpus + 100u), 0u);

    test_idle_grows();
    test_idle_stops_under_load();
}
