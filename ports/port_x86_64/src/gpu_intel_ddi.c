/*
 * Micro OS — Intel DDI/AUX/DP_TP snapshot/apply/rollback.
 * Source: autopilot/laptop/hw-regs/gpu-regs/regs.txt (metal, this machine).
 */
#include "gpu_intel_ddi.h"

#include "gpu_intel_regs.h"
#include "kernel/errno.h"

#include <stddef.h>

int gpu_intel_ddi_snapshot_read(gpu_intel_reg_read_fn read_fn, void *ctx,
                                struct gpu_intel_ddi_snapshot *out)
{
    if (read_fn == NULL || out == NULL) {
        return KERR_INVAL;
    }
    out->buf_ctl = read_fn(ctx, GPU_INTEL_REG_DDI_BUF_CTL_A);
    out->aux_ctl = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_CTL_A);
    out->aux_data[0] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A1);
    out->aux_data[1] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A2);
    out->aux_data[2] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A3);
    out->aux_data[3] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A4);
    out->aux_data[4] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A5);
    out->aux_data[5] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A6);
    out->aux_data[6] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A7);
    out->aux_data[7] = read_fn(ctx, GPU_INTEL_REG_DDI_AUX_DATA_A8);
    out->dp_tp_ctl = read_fn(ctx, GPU_INTEL_REG_DP_TP_CTL_A);
    out->dp_tp_status = read_fn(ctx, GPU_INTEL_REG_DP_TP_STATUS_A);
    return 0;
}

int gpu_intel_ddi_wait(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t reg, k_u32_t mask,
                       k_u32_t expect, k_u32_t timeout_us, k_u32_t *elapsed_us)
{
    if (mask == 0u) {
        return KERR_INVAL;
    }
    return gpu_intel_power_wait_mask(read_fn, ctx, reg, mask, expect, timeout_us, elapsed_us);
}

int gpu_intel_ddi_write_masked(gpu_intel_reg_read_fn read_fn, gpu_intel_reg_write_fn write_fn,
                               void *ctx, k_u32_t reg, k_u32_t value, k_u32_t mask)
{
    k_u32_t cur;
    k_u32_t v;

    if (read_fn == NULL || write_fn == NULL || mask == 0u) {
        return KERR_INVAL;
    }
    cur = read_fn(ctx, reg);
    v = (cur & ~mask) | (value & mask);
    write_fn(ctx, reg, v);
    return 0;
}

int gpu_intel_ddi_apply_buf_ctl(gpu_intel_reg_read_fn read_fn, gpu_intel_reg_write_fn write_fn,
                                void *ctx, k_u32_t value, k_u32_t mask, k_u32_t wait_mask,
                                k_u32_t wait_expect, k_u32_t timeout_us)
{
    k_u32_t prev;
    k_u32_t elapsed = 0u;
    int rc;

    if (read_fn == NULL || write_fn == NULL || mask == 0u) {
        return KERR_INVAL;
    }
    prev = read_fn(ctx, GPU_INTEL_REG_DDI_BUF_CTL_A);
    rc = gpu_intel_ddi_write_masked(read_fn, write_fn, ctx, GPU_INTEL_REG_DDI_BUF_CTL_A, value,
                                    mask);
    if (rc != 0) {
        return rc;
    }
    if (wait_mask == 0u) {
        return 0;
    }
    rc = gpu_intel_ddi_wait(read_fn, ctx, GPU_INTEL_REG_DDI_BUF_CTL_A, wait_mask, wait_expect,
                            timeout_us, &elapsed);
    if (rc != 0) {
        /* Rollback to previous value. */
        write_fn(ctx, GPU_INTEL_REG_DDI_BUF_CTL_A, prev);
        return rc;
    }
    return 0;
}

int gpu_intel_ddi_rollback(gpu_intel_reg_write_fn write_fn, void *ctx,
                           const struct gpu_intel_ddi_snapshot *snap)
{
    if (write_fn == NULL || snap == NULL) {
        return KERR_INVAL;
    }
    write_fn(ctx, GPU_INTEL_REG_DDI_BUF_CTL_A, snap->buf_ctl);
    write_fn(ctx, GPU_INTEL_REG_DDI_AUX_CTL_A, snap->aux_ctl);
    write_fn(ctx, GPU_INTEL_REG_DP_TP_CTL_A, snap->dp_tp_ctl);
    return 0;
}
