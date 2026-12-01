/*
 * Micro OS — df (not yet fully available as a user syscall).
 *
 * The kernel has vfs_statfs but no statfs/mount-list syscall in the ABI.
 * /proc/meminfo carries filesystem numbers; this program reports the limit
 * honestly.
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>

static void usage(void)
{
    printf("usage: df\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    printf("df: not supported: no statfs/mount-list syscall in the ABI\n");
    printf("df: need KSYS_STATFS (or /proc/mounts) and a userland ABI\n");
    return ULIBC_EXIT_FAILURE;
}
