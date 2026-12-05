/*
 * Micro OS — DPLL/DDI snapshot/wait/rollback tests (host, no MMIO).
 */
#include "tests/tests.h"
#include "ktest.h"

#include "gpu_intel_dpll.h"
#include "gpu_intel_ddi.h"
#include "gpu_intel_regs.h"
#include "kernel/errno.h"

struct fake_regs {
    k_u32_t regs[0x70000 / 4];
    k_u32_t writes;
    k_u32_t last_reg;
    k_u32_t last_val;
};

static k_u32_t fr_read(void *ctx, k_u32_t reg)
{
    struct fake_regs *f = (struct fake_regs *)ctx;

    if (f == NULL || reg >= sizeof(f->regs)) {
        return 0u;
    }
    return f->regs[reg / 4u];
}

static k_u32_t read_zero_fake(void *ctx, k_u32_t reg)
{
    (void)ctx;
    (void)reg;
    return 0u;
}

static void fr_write(void *ctx, k_u32_t reg, k_u32_t value)
{
    struct fake_regs *f = (struct fake_regs *)ctx;

    if (f == NULL || reg >= sizeof(f->regs)) {
        return;
    }
    f->regs[reg / 4u] = value;
    f->writes++;
    f->last_reg = reg;
    f->last_val = value;
}

static void test_dpll_snapshot_and_timeout(void)
{
    static struct fake_regs f;
    struct gpu_intel_dpll_snapshot snap;
    k_u32_t elapsed = 0u;
    int rc;

    ktest_begin("gpu-intel-dpll: snapshot + lock timeout");

    memset(&f, 0, sizeof(f));
    /* Load metal reference values (regs.txt source). */
    f.regs[GPU_INTEL_REG_DPLL_CTRL1 / 4u] = GPU_INTEL_DPLL_CTRL1_REF;
    f.regs[GPU_INTEL_REG_DPLL_CTRL2 / 4u] = GPU_INTEL_DPLL_CTRL2_REF;
    f.regs[GPU_INTEL_REG_DPLL_STATUS / 4u] = GPU_INTEL_DPLL_STATUS_REF;
    f.regs[GPU_INTEL_REG_DPLL0_CFGCR2 / 4u] = GPU_INTEL_DPLL0_CFGCR2_REF;
    f.regs[GPU_INTEL_REG_DP_TP_CTL_A / 4u] = GPU_INTEL_DP_TP_CTL_A_REF;

    rc = gpu_intel_dpll_snapshot_read(fr_read, &f, &snap);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)snap.ctrl1, (int)GPU_INTEL_DPLL_CTRL1_REF);
    KT_CHECK_INT_EQ((int)snap.ctrl2, (int)GPU_INTEL_DPLL_CTRL2_REF);
    KT_CHECK_INT_EQ((int)snap.status, (int)GPU_INTEL_DPLL_STATUS_REF);

    /* Silent/zero status -> timeout (bounded). */
    f.regs[GPU_INTEL_REG_DPLL_STATUS / 4u] = 0u;
    rc = gpu_intel_dpll_wait_lock(fr_read, &f, 0x1u, 0x1u, 1000u, &elapsed);
    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);
}

static void test_ddi_snapshot_and_rollback(void)
{
    static struct fake_regs f;
    struct gpu_intel_ddi_snapshot snap;
    k_u32_t elapsed = 0u;
    int rc;

    ktest_begin("gpu-intel-ddi: snapshot + masked write + rollback");

    memset(&f, 0, sizeof(f));
    f.regs[GPU_INTEL_REG_DDI_BUF_CTL_A / 4u] = GPU_INTEL_DDI_BUF_CTL_A_REF; /* regs.txt:16 */
    f.regs[GPU_INTEL_REG_DDI_AUX_CTL_A / 4u] = GPU_INTEL_DDI_AUX_CTL_A_REF; /* regs.txt:17 */
    f.regs[GPU_INTEL_REG_DP_TP_CTL_A / 4u] = GPU_INTEL_DP_TP_CTL_A_REF;     /* regs.txt:26 */

    rc = gpu_intel_ddi_snapshot_read(fr_read, &f, &snap);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)snap.buf_ctl, (int)GPU_INTEL_DDI_BUF_CTL_A_REF);
    KT_CHECK_INT_EQ((int)snap.aux_ctl, (int)GPU_INTEL_DDI_AUX_CTL_A_REF);
    KT_CHECK_INT_EQ((int)snap.dp_tp_ctl, (int)GPU_INTEL_DP_TP_CTL_A_REF);

    /* Masked write changes only masked bits. */
    rc = gpu_intel_ddi_write_masked(fr_read, fr_write, &f, GPU_INTEL_REG_DP_TP_CTL_A, 0x00000000u,
                                    0x00000001u);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)f.regs[GPU_INTEL_REG_DP_TP_CTL_A / 4u], (int)0x80040300u);

    /* Silent device: apply buf_ctl waits for a bit that never comes -> rollback.
     * Use a read fn that always returns 0 (device never acknowledges). */
    f.regs[GPU_INTEL_REG_DDI_BUF_CTL_A / 4u] = 0u;
    rc = gpu_intel_ddi_apply_buf_ctl(read_zero_fake, fr_write, &f, 0x80000000u, 0x80000000u,
                                     0x80000000u, 0x80000000u, 1000u);
    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);
    /* Rolled back to previous value (0) via write_fn. */
    KT_CHECK_INT_EQ((int)f.regs[GPU_INTEL_REG_DDI_BUF_CTL_A / 4u], 0);

    /* Rollback restores snapshot. */
    f.regs[GPU_INTEL_REG_DDI_BUF_CTL_A / 4u] = 0xDEADu;
    f.regs[GPU_INTEL_REG_DDI_AUX_CTL_A / 4u] = 0xDEADu;
    f.regs[GPU_INTEL_REG_DP_TP_CTL_A / 4u] = 0xDEADu;
    rc = gpu_intel_ddi_rollback(fr_write, &f, &snap);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)f.regs[GPU_INTEL_REG_DDI_BUF_CTL_A / 4u],
                    (int)GPU_INTEL_DDI_BUF_CTL_A_REF);
    KT_CHECK_INT_EQ((int)f.regs[GPU_INTEL_REG_DDI_AUX_CTL_A / 4u],
                    (int)GPU_INTEL_DDI_AUX_CTL_A_REF);

    /* Bad args / no-op mask. */
    KT_CHECK_INT_EQ(gpu_intel_ddi_wait(fr_read, &f, 0u, 0u, 0u, 10u, &elapsed), KERR_INVAL);
}

void test_gpu_intel_dpll_ddi(void)
{
    test_dpll_snapshot_and_timeout();
    test_ddi_snapshot_and_rollback();
}
