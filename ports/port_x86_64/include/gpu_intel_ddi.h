/*
 * Micro OS — Intel DDI/AUX/DP_TP snapshot/apply/rollback (Gen9/KBL).
 *
 * Register addresses and metal reference values come from
 * autopilot/laptop/hw-regs/gpu-regs/regs.txt (this machine, 8086:5917).
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_DDI_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_DDI_H

#include "kernel/types.h"
#include "gpu_intel_power.h"

typedef void (*gpu_intel_reg_write_fn)(void *ctx, k_u32_t reg, k_u32_t value);

struct gpu_intel_ddi_snapshot {
    k_u32_t buf_ctl;      /* 0x64000 regs.txt:16 */
    k_u32_t aux_ctl;      /* 0x64010 regs.txt:17 */
    k_u32_t aux_data[8];  /* 0x64014..0x64030 regs.txt:18-25 */
    k_u32_t dp_tp_ctl;    /* 0x64040 regs.txt:26 */
    k_u32_t dp_tp_status; /* 0x64044 regs.txt:27 */
};

int gpu_intel_ddi_snapshot_read(gpu_intel_reg_read_fn read_fn, void *ctx,
                                struct gpu_intel_ddi_snapshot *out);

/* Wait until (reg & mask) == expect. Bounded. */
int gpu_intel_ddi_wait(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t reg, k_u32_t mask,
                       k_u32_t expect, k_u32_t timeout_us, k_u32_t *elapsed_us);

/* Masked write: new = (cur & ~mask) | (value & mask). mask==0 -> KERR_INVAL. */
int gpu_intel_ddi_write_masked(gpu_intel_reg_read_fn read_fn, gpu_intel_reg_write_fn write_fn,
                               void *ctx, k_u32_t reg, k_u32_t value, k_u32_t mask);

/* Apply buf_ctl with mask, wait for enabled bit (caller supplies mask/expect)
 * then rollback on timeout. */
int gpu_intel_ddi_apply_buf_ctl(gpu_intel_reg_read_fn read_fn, gpu_intel_reg_write_fn write_fn,
                                void *ctx, k_u32_t value, k_u32_t mask, k_u32_t wait_mask,
                                k_u32_t wait_expect, k_u32_t timeout_us);

/* Restore snapshot (buf_ctl, aux_ctl, dp_tp_ctl). AUX data not restored. */
int gpu_intel_ddi_rollback(gpu_intel_reg_write_fn write_fn, void *ctx,
                           const struct gpu_intel_ddi_snapshot *snap);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_DDI_H */
