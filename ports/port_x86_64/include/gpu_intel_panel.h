/*
 * Micro OS — Intel eDP panel power facts (KBL, 8086:5917).
 *
 * Register addresses/metal values from hw/gpu-regs.txt (this machine):
 *   PP_STATUS 0xC7200=0x80000008 :163  (on, cycle complete)
 *   PP_CONTROL 0xC7204=0x00000007 :164 (VDD+backlight+power down on reset)
 *   PP_ON_DELAYS 0xC7208=0x07D00001 :165
 *   PP_OFF_DELAYS 0xC720C=0x01F40001 :166
 *   PP_DIVISOR 0xC7210=0x0004AF06 :167
 *   BLC_PWM_PCH_CTL2 0xC8254=0x04240012 :171
 *
 * Bitfield decode is TODO(PRM) (i915 intel_pps.c is the semantic source;
 * raw values are the ground truth). No MMIO writes here.
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_PANEL_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_PANEL_H

#include "kernel/types.h"

struct gpu_intel_panel_snapshot {
    k_u32_t pp_status;
    k_u32_t pp_control;
    k_u32_t pp_on_delays;
    k_u32_t pp_off_delays;
    k_u32_t pp_divisor;
    k_u32_t blc_pwm_ctl2;
};

/* Fill with the metal reference values captured from this laptop. */
void gpu_intel_panel_reference(struct gpu_intel_panel_snapshot *out);

/* True when PP_STATUS matches "panel on, power cycle complete" reference. */
bool gpu_intel_panel_on_ready(k_u32_t pp_status);

/* Format a one-line summary (no MMIO). */
void gpu_intel_panel_format(const struct gpu_intel_panel_snapshot *s, char *out, k_size_t out_size);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_PANEL_H */
