/*
 * Micro OS — the procfs.
 */
#ifndef MICRO_OS_PROCFS_PROCFS_H
#define MICRO_OS_PROCFS_PROCFS_H

#include "kernel/types.h"

/* Mount the procfs at the given point of the tree. */
int procfs_register(const char *point);

/*
 * Register the kernel command runner used by /proc/cmd. The runner takes a
 * command line (as typed in the console), captures its output into out and
 * returns the command status.
 */
void procfs_set_command_runner(int (*fn)(const char *line, char *out, k_size_t out_size));

#endif /* MICRO_OS_PROCFS_PROCFS_H */
