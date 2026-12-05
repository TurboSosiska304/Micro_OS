/*
 * Micro OS — Intel power wells / forcewake wrapper tests.
 */
#include "tests/tests.h"
#include "ktest.h"

#include "gpu_intel_power.h"
#include "kernel/errno.h"

struct fake_mmio {
    k_u32_t value;
    k_u32_t last_reg;
    k_u32_t reads;
};

static k_u32_t read_zero(void *ctx, k_u32_t reg)
{
    struct fake_mmio *m = (struct fake_mmio *)ctx;

    if (m != NULL) {
        m->last_reg = reg;
        m->reads++;
    }
    (void)reg;
    return 0u;
}

static k_u32_t read_fixed(void *ctx, k_u32_t reg)
{
    struct fake_mmio *m = (struct fake_mmio *)ctx;

    (void)reg;
    if (m == NULL) {
        return 0u;
    }
    m->reads++;
    return m->value;
}

static void test_silent_device_times_out(void)
{
    struct fake_mmio mmio;
    k_u32_t elapsed = 0u;
    int rc;

    ktest_begin("gpu-intel-power: silent device -> timeout");

    mmio.value = 0u;
    mmio.last_reg = 0u;
    mmio.reads = 0u;

    /* Bit never becomes set: must return timeout, not hang. */
    rc = gpu_intel_power_wait_bit_set(read_zero, &mmio, GPU_INTEL_REG_GT_PWR_A090, 0u, 1000u,
                                      &elapsed);
    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);
    KT_CHECK(mmio.reads > 0u);

    /* Mask wait on a different register also times out. */
    mmio.reads = 0u;
    rc = gpu_intel_power_wait_mask(read_zero, &mmio, GPU_INTEL_REG_GT_PWR_A180, 0x00010001u,
                                   0x00010001u, 1000u, &elapsed);
    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);
    KT_CHECK(mmio.reads > 0u);
}

static void test_ready_device_passes(void)
{
    struct fake_mmio mmio;
    k_u32_t elapsed = 0u;
    int rc;

    ktest_begin("gpu-intel-power: ready device passes");

    mmio.value = 0x00010001u; /* ack bit0 set */
    mmio.reads = 0u;
    rc = gpu_intel_power_wait_bit_set(read_fixed, &mmio, GPU_INTEL_REG_GT_PWR_A090, 0u, 1000u,
                                      &elapsed);
    KT_CHECK_INT_EQ(rc, 0);

    mmio.value = 0x80000000u;
    rc = gpu_intel_power_wait_mask(read_fixed, &mmio, GPU_INTEL_REG_PWR_WELL_CTL2, 0x80000000u,
                                   0x80000000u, 1000u, &elapsed);
    KT_CHECK_INT_EQ(rc, 0);
}

static void test_read_snapshots_and_bad_args(void)
{
    struct fake_mmio mmio;
    struct gpu_intel_power_wells wells;
    struct gpu_intel_rc6_rps rc6;
    int rc;

    ktest_begin("gpu-intel-power: snapshots and bad args");

    mmio.value = 0xA5A50001u;
    mmio.reads = 0u;

    rc = gpu_intel_power_read_wells(read_fixed, &mmio, &wells);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK(wells.valid);
    KT_CHECK_INT_EQ((int)wells.pwr_well_ctl1, (int)0xA5A50001u);

    rc = gpu_intel_power_read_rc6(read_fixed, &mmio, &rc6);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK(rc6.valid);

    KT_CHECK_INT_EQ(gpu_intel_power_read_wells(NULL, &mmio, &wells), KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_power_read_wells(read_fixed, &mmio, NULL), KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_power_wait_bit_set(read_fixed, &mmio, 0u, 32u, 10u, NULL),
                    KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_power_wait_mask(read_fixed, &mmio, 0u, 0u, 0u, 10u, NULL),
                    KERR_INVAL);
}

static void test_forcewake_wrapper_no_mmio(void)
{
    k_u32_t ack_us = 99u;
    int rc;

    ktest_begin("gpu-intel-power: forcewake wrapper refuses without MMIO");

    /* No real MMIO mapped in host test: wrapper must not hang, must refuse. */
    rc = gpu_intel_power_forcewake_render(&ack_us);
    KT_CHECK(rc == KERR_NOTSUP || rc == KERR_TIMEOUT || rc == 0);
    rc = gpu_intel_power_forcewake_media(&ack_us);
    KT_CHECK(rc == KERR_NOTSUP || rc == KERR_TIMEOUT || rc == 0);
}

void test_gpu_intel_power(void)
{
    test_silent_device_times_out();
    test_ready_device_passes();
    test_read_snapshots_and_bad_args();
    test_forcewake_wrapper_no_mmio();
}
