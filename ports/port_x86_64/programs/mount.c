/*
 * Micro OS — mount (not yet available as a user syscall).
 *
 * The VFS mounts volumes inside the kernel, but there is no mount/umount
 * syscall in the ABI yet. This program reports that honestly instead of
 * pretending.
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>

static void usage(void)
{
    printf("usage: mount [device dir]\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    printf("mount: not supported: no mount syscall in the ABI\n");
    printf("mount: need KSYS_MOUNT/KSYS_UMOUNT and a userland ABI for vfs_mount\n");
    return ULIBC_EXIT_FAILURE;
}
