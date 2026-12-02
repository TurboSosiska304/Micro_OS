/*
 * Micro OS — the fallback of a port that has no S3 sleep.
 *
 * kernel/port/power.h gained the S3 calls in 1.20: a port written before
 * them does not sleep, and the kernel reports the refusal in plain words.
 * A port that implements the real sleep overrides all four.
 */
#include "kernel/port/power.h"

#include "kernel/types.h"

K_WEAK bool k_port_sleep_supported(void)
{
    return false;
}

K_WEAK int k_port_suspend_save(k_u32_t seconds)
{
    K_UNUSED(seconds);
    return -1;
}

K_WEAK int k_port_suspend_enter(k_u32_t seconds)
{
    K_UNUSED(seconds);
    return -1;
}

K_WEAK int k_port_suspend_restore(void)
{
    return -1;
}
