/*
 * Micro OS — DPLL snapshot/wait/rollback tests (host, no MMIO).
 */
#include "tests/tests.h"
#include "ktest.h"

#include "gpu_intel_dpll.h"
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

void test_gpu_intel_dpll_ddi(void)
{
    test_dpll_snapshot_and_timeout();
}
