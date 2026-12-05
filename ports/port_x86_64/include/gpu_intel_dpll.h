/*
 * Micro OS — Intel DPLL snapshot/apply/rollback (Gen9/KBL).
 *
 * Register addresses and metal reference values come from
 * autopilot/laptop/hw-regs/gpu-regs/regs.txt (this machine, 8086:5917).
 * Each value is annotated with its regs.txt line in gpu_intel_regs.h.
 * Semantics beyond the captured values are TODO(PRM) unless confirmed.
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_DPLL_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_DPLL_H

#include "kernel/types.h"
#include "gpu_intel_power.h" /* gpu_intel_reg_read_fn */

typedef void (*gpu_intel_reg_write_fn)(void *ctx, k_u32_t reg, k_u32_t value);

struct gpu_intel_dpll_snapshot {
    k_u32_t ctrl1;     /* 0x6C058 regs.txt:64 */
    k_u32_t ctrl2;     /* 0x6C05C regs.txt:65 */
    k_u32_t status;    /* 0x6C060 regs.txt:66 */
    k_u32_t cfgcr1[4]; /* DPLL0-3 CFGCR1 0x6C000/40/48/50 */
    k_u32_t cfgcr2[4]; /* DPLL0-3 CFGCR2 0x6C004/44/4C/54 */
    k_u32_t ssc[2];    /* DPLL0/1 SSC 0x6C008/0x6C01C (others TODO(PRM)) */
    k_u32_t wrap0;     /* 0x6C00C regs.txt:53 */
};

int gpu_intel_dpll_snapshot_read(gpu_intel_reg_read_fn read_fn, void *ctx,
                                 struct gpu_intel_dpll_snapshot *out);

/* Wait until (status & mask) == expect. Bounded by timeout_us. */
int gpu_intel_dpll_wait_lock(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t mask, k_u32_t expect,
                             k_u32_t timeout_us, k_u32_t *elapsed_us);

/* Apply ctrl1/ctrl2 with an explicit write mask (only masked bits change).
 * Returns KERR_INVAL when no MMIO write fn is provided. Caller must be sure
 * of the mask; this function does not guess bits. */
int gpu_intel_dpll_apply_ctrl(gpu_intel_reg_read_fn read_fn, gpu_intel_reg_write_fn write_fn,
                              void *ctx, k_u32_t ctrl1, k_u32_t ctrl1_mask, k_u32_t ctrl2,
                              k_u32_t ctrl2_mask, k_u32_t timeout_us);

/* Restore a snapshot (ctrl1/ctrl2 only; CFGCR writes are TODO(PRM)/risky). */
int gpu_intel_dpll_rollback(gpu_intel_reg_write_fn write_fn, void *ctx,
                            const struct gpu_intel_dpll_snapshot *snap);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_DPLL_H */
