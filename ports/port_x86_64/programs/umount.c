/*
 * Micro OS — umount (not yet available as a user syscall).
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>

static void usage(void)
{
    printf("usage: umount DIR\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    printf("umount: not supported: no umount syscall in the ABI\n");
    printf("umount: need KSYS_MOUNT/KSYS_UMOUNT and a userland ABI for vfs_umount\n");
    return ULIBC_EXIT_FAILURE;
}
