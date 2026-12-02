/*
 * Micro OS — platform port: power.
 *
 * The ends of the board: it stops, it goes off and it comes back up. What
 * each of the three means for a port is its own business (the idle loop of
 * the chip, the S5 of ACPI, the exit of the host process), as long as the
 * call does not return. The clean end - the tasks, the volumes and the
 * flush of the disks - is the kernel's (kernel/power.h), and the port is
 * asked only for the last step.
 */
#ifndef MICRO_OS_KERNEL_PORT_POWER_H
#define MICRO_OS_KERNEL_PORT_POWER_H

#include <stdbool.h>

#include "kernel/types.h"

/*
 * What the machine is asked to become. The three are not one call with a
 * flag, because a port may have one of them and not another: a board with
 * a power latch goes off, a machine of QEMU is ended by its monitor, and a
 * process of Linux is an exit code.
 */
enum k_power_action {
    /* Stop the processor and stay powered: the halt of panic and of idle. */
    K_POWER_HALT = 0,
    /* Remove the power (S5, the latch of the board, the exit of a process). */
    K_POWER_OFF = 1,
    /* Start again from the reset vector. */
    K_POWER_REBOOT = 2,
};

/* Stop the CPU forever (used by panic and by idle). */
void k_port_halt(void);

/* Reset the board. Does not return. */
void k_port_reset(void);

/*
 * Whether this port can take the machine down in the way the action names.
 * A process of the host is not a board: it answers false, and the kernel
 * refuses the request with a honest error instead of leaving the process on
 * the floor.
 */
bool k_port_power_supported(enum k_power_action action);

/*
 * Quiet the devices and give the display back before the machine leaves.
 * The disks stop taking new commands and finish the one in flight, the
 * network card drops its receive, and the plane the kernel programmed is
 * restored so the firmware finds the screen the way it left it on the next
 * boot. A port that has nothing to quiet does nothing. It is called from
 * the clean shutdown after the last sync and before k_port_power().
 */
void k_port_power_quiesce(void);

/*
 * The last step of the clean end (kernel/power.h): do what the action
 * names. On success it does not return - the machine is gone. On failure
 * it returns a negative errno, the machine stays alive and the caller
 * brings the system back to a living state: a refusal to power off must
 * not leave the machine in a halt with no interrupts (the button would be
 * dead). The platform says in its log which mechanism it used and why.
 */
int k_port_power(enum k_power_action action);

/*
 * Print the ACPI FADT the port has read: the control blocks, the extended
 * GAS fields and the port the shutdown chose. A port with no ACPI returns
 * -1; the caller reports "not available".
 */
int k_port_acpi_dump(void);

/*
 * The S3 sleep of the machine (ADR 0050, the power of the kernel): the
 * processor stops, the RAM keeps its charge and the RTC alarm brings it
 * back. A port that cannot sleep answers false and -1; a port that can
 * saves the state the hardware loses, programs the wake, enters S3 and
 * restores what it saved when the processor runs again.
 *
 * The three calls are the contract the kernel sequences: save before the
 * quiesce is finished, enter to program the alarm and write the sleep
 * request, restore to bring the devices and the clock back. A weak
 * default answers "not supported", so a port written before S3 still
 * links.
 */
bool k_port_sleep_supported(void);
int k_port_suspend_save(k_u32_t seconds);
int k_port_suspend_enter(k_u32_t seconds);
int k_port_suspend_restore(void);

#endif /* MICRO_OS_KERNEL_PORT_POWER_H */
