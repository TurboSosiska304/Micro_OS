/*
 * Micro OS — Intel DPLL snapshot/apply/rollback.
 * Source: autopilot/laptop/hw-regs/gpu-regs/regs.txt (metal, this machine).
 */
#include "gpu_intel_dpll.h"

#include "gpu_intel_regs.h"
#include "kernel/errno.h"

#include <stddef.h>

int gpu_intel_dpll_snapshot_read(gpu_intel_reg_read_fn read_fn, void *ctx,
                                 struct gpu_intel_dpll_snapshot *out)
{
    if (read_fn == NULL || out == NULL) {
        return KERR_INVAL;
    }
    out->ctrl1 = read_fn(ctx, GPU_INTEL_REG_DPLL_CTRL1);
    out->ctrl2 = read_fn(ctx, GPU_INTEL_REG_DPLL_CTRL2);
    out->status = read_fn(ctx, GPU_INTEL_REG_DPLL_STATUS);
    out->cfgcr1[0] = read_fn(ctx, GPU_INTEL_REG_DPLL0_CFGCR1);
    out->cfgcr2[0] = read_fn(ctx, GPU_INTEL_REG_DPLL0_CFGCR2);
    out->cfgcr1[1] = read_fn(ctx, GPU_INTEL_REG_DPLL1_CFGCR1);
    out->cfgcr2[1] = read_fn(ctx, GPU_INTEL_REG_DPLL1_CFGCR2);
    out->cfgcr1[2] = read_fn(ctx, GPU_INTEL_REG_DPLL2_CFGCR1);
    out->cfgcr2[2] = read_fn(ctx, GPU_INTEL_REG_DPLL2_CFGCR2);
    out->cfgcr1[3] = read_fn(ctx, GPU_INTEL_REG_DPLL3_CFGCR1);
    out->cfgcr2[3] = read_fn(ctx, GPU_INTEL_REG_DPLL3_CFGCR2);
    out->ssc[0] = read_fn(ctx, GPU_INTEL_REG_DPLL0_SSC);
    out->ssc[1] = read_fn(ctx, GPU_INTEL_REG_DPLL1_SSC);
    out->wrap0 = read_fn(ctx, GPU_INTEL_REG_DPLL0_WRAP);
    return 0;
}

int gpu_intel_dpll_wait_lock(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t mask, k_u32_t expect,
                             k_u32_t timeout_us, k_u32_t *elapsed_us)
{
    /* Bounded wait: no mask/0 mask is invalid (would be meaningless). */
    if (mask == 0u) {
        return KERR_INVAL;
    }
    return gpu_intel_power_wait_mask(read_fn, ctx, GPU_INTEL_REG_DPLL_STATUS, mask, expect,
                                     timeout_us, elapsed_us);
}

int gpu_intel_dpll_apply_ctrl(gpu_intel_reg_read_fn read_fn, gpu_intel_reg_write_fn write_fn,
                              void *ctx, k_u32_t ctrl1, k_u32_t ctrl1_mask, k_u32_t ctrl2,
                              k_u32_t ctrl2_mask, k_u32_t timeout_us)
{
    k_u32_t cur1;
    k_u32_t cur2;
    k_u32_t new1;
    k_u32_t new2;
    k_u32_t elapsed = 0u;
    int rc;

    if (read_fn == NULL || write_fn == NULL) {
        return KERR_INVAL;
    }
    if (ctrl1_mask == 0u && ctrl2_mask == 0u) {
        return KERR_INVAL;
    }

    cur1 = read_fn(ctx, GPU_INTEL_REG_DPLL_CTRL1);
    cur2 = read_fn(ctx, GPU_INTEL_REG_DPLL_CTRL2);
    new1 = (cur1 & ~ctrl1_mask) | (ctrl1 & ctrl1_mask);
    new2 = (cur2 & ~ctrl2_mask) | (ctrl2 & ctrl2_mask);

    if (ctrl1_mask != 0u) {
        write_fn(ctx, GPU_INTEL_REG_DPLL_CTRL1, new1);
    }
    if (ctrl2_mask != 0u) {
        write_fn(ctx, GPU_INTEL_REG_DPLL_CTRL2, new2);
    }

    /* Bounded lock wait; on timeout caller can rollback using snapshot. */
    rc = gpu_intel_dpll_wait_lock(read_fn, ctx, GPU_INTEL_DPLL_STATUS_REF,
                                  GPU_INTEL_DPLL_STATUS_REF, timeout_us, &elapsed);
    if (rc != 0) {
        /* Rollback to previous ctrl values (best effort, same mask). */
        if (ctrl1_mask != 0u) {
            write_fn(ctx, GPU_INTEL_REG_DPLL_CTRL1, cur1);
        }
        if (ctrl2_mask != 0u) {
            write_fn(ctx, GPU_INTEL_REG_DPLL_CTRL2, cur2);
        }
        return rc;
    }
    return 0;
}

int gpu_intel_dpll_rollback(gpu_intel_reg_write_fn write_fn, void *ctx,
                            const struct gpu_intel_dpll_snapshot *snap)
{
    if (write_fn == NULL || snap == NULL) {
        return KERR_INVAL;
    }
    /* Restore only control registers; CFGCR/SSC restore is TODO(PRM)/risky. */
    write_fn(ctx, GPU_INTEL_REG_DPLL_CTRL1, snap->ctrl1);
    write_fn(ctx, GPU_INTEL_REG_DPLL_CTRL2, snap->ctrl2);
    return 0;
}
