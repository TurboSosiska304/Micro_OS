/*
 * Micro OS — Intel GT power wells / forcewake / RPS-RC6 minimal contract.
 *
 * Register names/addresses from Linux i915 (GPL-2.0, Linux v6.12,
 * i915_reg.h / intel_uncore.c) as reference; values/semantics marked
 * TODO(PRM) where not confirmed by this machine's metal dump.
 *
 * Metal-confirmed on this Kaby Lake-R (8086:5917):
 *   0xA188 FORCEWAKE_RENDER  = 0x00010001 (ack bit0, req bit16)
 *   0xA278 FORCEWAKE_MEDIA   = 0x00010001
 *   0x45400 HSW_PWR_WELL_CTL1 / 0x45404 HSW_PWR_WELL_CTL2 seen in probe.
 *
 * The 0xA090/0xA180 series is the GT power domain range named by i915 for
 * Gen9 (PWR_WELL_CTL bits live in 0x45400; 0xA090/0xA180 are GT domain
 * status/control registers in the forcewake/RC domain). TODO(PRM): confirm
 * exact bit layout for KBL against PRM Vol2c.
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_POWER_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_POWER_H

#include "kernel/types.h"

/* GT power well / domain registers (Gen9 series). */
#define GPU_INTEL_REG_PWR_WELL_CTL1 0x45400u
#define GPU_INTEL_REG_PWR_WELL_CTL2 0x45404u
/* GT power domain registers (0xA090/0xA180 series, Gen9).
 * Names/bitfields are TODO(PRM) for KBL; addresses are the series requested
 * by the bring-up plan and present in the Gen9 GT MMIO window. */
#define GPU_INTEL_REG_GT_PWR_A090 0xA090u
#define GPU_INTEL_REG_GT_PWR_A094 0xA094u
#define GPU_INTEL_REG_GT_PWR_A180 0xA180u
#define GPU_INTEL_REG_GT_PWR_A184 0xA184u

/* RPS/RC6 minimal registers (Gen9, i915-referenced). TODO(PRM): confirm
 * semantics/bitfields for this SKU against PRM Vol2c. */
#define GPU_INTEL_REG_RPNSWREQ 0xA008u
#define GPU_INTEL_REG_RPSTAT1 0xA01Cu

#define GPU_INTEL_POWER_TIMEOUT_US 1000u

/* Read function used for polling (MMIO or a test stub). */
typedef k_u32_t (*gpu_intel_reg_read_fn)(void *ctx, k_u32_t reg);

/* Poll a register until (read(reg) & mask) == expect or budget expires.
 * Returns 0 on match, KERR_TIMEOUT on budget expiry, KERR_INVAL on bad args.
 * `elapsed_us` receives observed elapsed microseconds (0 if unknown). */
int gpu_intel_power_wait_mask(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t reg, k_u32_t mask,
                              k_u32_t expect, k_u32_t timeout_us, k_u32_t *elapsed_us);

/* Convenience: wait for a bit to become set. */
int gpu_intel_power_wait_bit_set(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t reg, k_u32_t bit,
                                 k_u32_t timeout_us, k_u32_t *elapsed_us);

/* Forcewake wrappers. The render one delegates to the existing gpu_intel
 * implementation (already proven on metal). Media uses the same contract. */
int gpu_intel_power_forcewake_render(k_u32_t *ack_us);
int gpu_intel_power_forcewake_media(k_u32_t *ack_us);

/* Power well status snapshot (read-only). */
struct gpu_intel_power_wells {
    k_u32_t pwr_well_ctl1;
    k_u32_t pwr_well_ctl2;
    k_u32_t gt_domain_status_0;
    k_u32_t gt_domain_status_1;
    bool valid;
};

int gpu_intel_power_read_wells(gpu_intel_reg_read_fn read_fn, void *ctx,
                               struct gpu_intel_power_wells *out);

/* Minimal RPS/RC6 snapshot (read-only; semantics TODO(PRM)). */
struct gpu_intel_rc6_rps {
    k_u32_t rpnswreq;
    k_u32_t rpstat1;
    k_u32_t rc_state;
    bool valid;
};

int gpu_intel_power_read_rc6(gpu_intel_reg_read_fn read_fn, void *ctx,
                             struct gpu_intel_rc6_rps *out);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_POWER_H */
