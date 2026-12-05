/*
 * Micro OS — Intel GT power wells / forcewake wrappers / RPS-RC6 snapshot.
 *
 * Facts reference: Linux i915 i915_reg.h / intel_uncore.c (GPL-2.0, v6.12).
 * This implementation is written for Micro OS (MIT). Every wait is bounded.
 */
#include "gpu_intel_power.h"

#include "gpu_intel.h"
#include "kernel/errno.h"

#include <stddef.h>

static k_u32_t gpu_intel_power_spins_for_us(k_u32_t timeout_us)
{
    /* Bounded busy-wait budget. 1 spin per loop; caller provides the read_fn.
     * The constant is conservative so a "silent device" test times out fast
     * in host tests while real MMIO polls remain within 1 ms on hardware. */
    k_u32_t spins = timeout_us * 64u;

    if (spins == 0u) {
        spins = 1u;
    }
    return spins;
}

int gpu_intel_power_wait_mask(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t reg, k_u32_t mask,
                              k_u32_t expect, k_u32_t timeout_us, k_u32_t *elapsed_us)
{
    k_u32_t spins;
    k_u32_t i;

    if (elapsed_us != NULL) {
        *elapsed_us = 0u;
    }
    if (read_fn == NULL || mask == 0u) {
        return KERR_INVAL;
    }

    spins = gpu_intel_power_spins_for_us(timeout_us);
    for (i = 0; i < spins; i++) {
        k_u32_t v = read_fn(ctx, reg);

        if ((v & mask) == (expect & mask)) {
            if (elapsed_us != NULL) {
                *elapsed_us = i;
            }
            return 0;
        }
    }
    return KERR_TIMEOUT;
}

int gpu_intel_power_wait_bit_set(gpu_intel_reg_read_fn read_fn, void *ctx, k_u32_t reg, k_u32_t bit,
                                 k_u32_t timeout_us, k_u32_t *elapsed_us)
{
    k_u32_t mask;

    if (bit >= 32u) {
        return KERR_INVAL;
    }
    mask = 1u << bit;
    return gpu_intel_power_wait_mask(read_fn, ctx, reg, mask, mask, timeout_us, elapsed_us);
}

int gpu_intel_power_forcewake_render(k_u32_t *ack_us)
{
    /* Wrap the existing, metal-proven implementation in gpu_intel.c. */
    return gpu_intel_forcewake_render(ack_us);
}

int gpu_intel_power_forcewake_media(k_u32_t *ack_us)
{
    /* Wrap the existing implementation in gpu_intel.c. */
    return gpu_intel_forcewake_media(ack_us);
}

int gpu_intel_power_read_wells(gpu_intel_reg_read_fn read_fn, void *ctx,
                               struct gpu_intel_power_wells *out)
{
    if (read_fn == NULL || out == NULL) {
        return KERR_INVAL;
    }
    out->pwr_well_ctl1 = read_fn(ctx, GPU_INTEL_REG_PWR_WELL_CTL1);
    out->pwr_well_ctl2 = read_fn(ctx, GPU_INTEL_REG_PWR_WELL_CTL2);
    out->gt_domain_status_0 = read_fn(ctx, GPU_INTEL_REG_GT_PWR_A090);
    out->gt_domain_status_1 = read_fn(ctx, GPU_INTEL_REG_GT_PWR_A094);
    out->valid = true;
    return 0;
}

int gpu_intel_power_read_rc6(gpu_intel_reg_read_fn read_fn, void *ctx,
                             struct gpu_intel_rc6_rps *out)
{
    if (read_fn == NULL || out == NULL) {
        return KERR_INVAL;
    }
    /* RPS/RC6 minimal: read-only snapshot. Semantics TODO(PRM). */
    out->rpnswreq = read_fn(ctx, GPU_INTEL_REG_RPNSWREQ);
    out->rpstat1 = read_fn(ctx, GPU_INTEL_REG_RPSTAT1);
    out->rc_state = read_fn(ctx, GPU_INTEL_REG_GT_PWR_A094);
    out->valid = true;
    return 0;
}
