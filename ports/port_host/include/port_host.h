/*
 * Micro OS — host platform port (Linux simulator / unit test harness).
 */
#ifndef MICRO_OS_PORT_HOST_H
#define MICRO_OS_PORT_HOST_H

#include <stdio.h>

#include "kernel/types.h"

/*
 * Redirect all kernel output to the given stream (NULL restores stdout).
 * Used by the unit tests to capture log output.
 */
/*
 * Where the console of the board goes. The sink that is given belongs to
 * the port: it is closed when another one is put in its place, and NULL
 * sends the output to the console of the process again.
 */
void port_host_set_sink(FILE *sink);
FILE *port_host_get_sink(void);

/*
 * Start the 1 ms time base: a background thread calls k_sched_tick() every
 * interval_ms milliseconds.
 */
void port_host_start_tick(long interval_ms);
void port_host_stop_tick(void);

/*
 * The volume of the simulator: the filesystem of the board needs blocks, and
 * on a laptop a block device is a file.
 *
 * A sector is one block of MicroFS (the filesystem refuses another size), and
 * the volume is 512 KB unless the build says otherwise with
 * -DMICROOS_VOLUME_SECTORS=<n>.
 */
#define PORT_HOST_VOLUME_SECTOR_SIZE 1024u

#ifndef MICROOS_VOLUME_SECTORS
#define MICROOS_VOLUME_SECTORS 512u
#endif

/* The file of the volume: $MICROOS_VOLUME, or /tmp/microos-sim.img. */
const char *port_host_volume_path(void);

/*
 * Register the volume as the block device "file0" of the kernel. It has to be
 * called before a filesystem mounts the device.
 */
void port_host_register_blockdev(void);

/*
 * The stubs of the board: the modules of the hardware doctor, the commands
 * of the drivers (`date`, `battery`, `wifi`, ...), the clock of the process
 * and, when $MICROOS_SCREEN names a file, the renderer that writes the frame
 * there. Call it at the service level, before the init scripts and the shell
 * ask for a command or a module.
 */
void port_host_stubs_init(void);

/* Is the file screen of the simulator requested ($MICROOS_SCREEN)? */
bool port_host_screen_enabled(void);

/* Enable the fake S3 sleep for host-gate tests. */
void port_host_sleep_set_fake(bool on);
void port_host_power_set_fake(bool on, int fail_rc);

/* Did the last fake S3 restore run? */
bool port_host_sleep_restore_called(void);

/* The fake S3 context: saved on suspend_save, verified on restore. */
k_u64_t port_host_sleep_saved_rip(void);
k_u64_t port_host_sleep_saved_rsp(void);
k_u64_t port_host_sleep_saved_rbp(void);
k_u64_t port_host_sleep_saved_cr3(void);
k_u64_t port_host_sleep_saved_cr0(void);
k_u64_t port_host_sleep_saved_cr4(void);
k_u64_t port_host_sleep_saved_rflags(void);
bool port_host_sleep_context_restored(void);

#endif /* MICRO_OS_PORT_HOST_H */
