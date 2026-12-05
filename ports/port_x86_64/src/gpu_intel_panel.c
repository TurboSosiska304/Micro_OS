#include "gpu_intel_panel.h"

#include "gpu_intel_regs.h"

#include <stdio.h>

void gpu_intel_panel_reference(struct gpu_intel_panel_snapshot *out)
{
    if (out == NULL) {
        return;
    }
    out->pp_status = GPU_INTEL_PP_STATUS_ON_READY;
    out->pp_control = GPU_INTEL_PP_CONTROL_REF;
    out->pp_on_delays = GPU_INTEL_PP_ON_DELAYS_REF;
    out->pp_off_delays = GPU_INTEL_PP_OFF_DELAYS_REF;
    out->pp_divisor = GPU_INTEL_PP_DIVISOR_REF;
    out->blc_pwm_ctl2 = GPU_INTEL_BLC_PWM_PCH_CTL2_REF;
}

bool gpu_intel_panel_on_ready(k_u32_t pp_status)
{
    /* Metal reference: 0x80000008 = on + cycle complete (hw/gpu-regs.txt :163). */
    return pp_status == GPU_INTEL_PP_STATUS_ON_READY;
}

void gpu_intel_panel_format(const struct gpu_intel_panel_snapshot *s, char *out, k_size_t out_size)
{
    if (s == NULL || out == NULL || out_size == 0u) {
        return;
    }
    (void)snprintf(out, out_size,
                   "PP_STATUS=0x%08x PP_CONTROL=0x%08x ON=0x%08x OFF=0x%08x DIV=0x%08x BLC2=0x%08x",
                   (unsigned)s->pp_status, (unsigned)s->pp_control, (unsigned)s->pp_on_delays,
                   (unsigned)s->pp_off_delays, (unsigned)s->pp_divisor, (unsigned)s->blc_pwm_ctl2);
}
