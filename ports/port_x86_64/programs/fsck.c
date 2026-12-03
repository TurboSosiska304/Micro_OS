/*
 * Micro OS — fsck, consistency of a volume.
 *
 * The kernel has the fsck logic inside the filesystem drivers, but the ABI
 * has no userland fsck syscall yet. The command exists in /bin so a person
 * running /bin/sh finds it; the real check/repair stays in kshell until the
 * syscall is added.
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>

static void usage(void)
{
    printf("usage: fsck [-y] [fat <point|device>] [ext2 <point>]\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    printf("fsck: not supported: no fsck syscall in the ABI\n");
    printf("fsck: use kshell `fsck` for kernel-side volume check/repair\n");
    return ULIBC_EXIT_FAILURE;
}
