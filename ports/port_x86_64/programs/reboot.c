/*
 * Micro OS — reboot, ask the machine to start again.
 *
 * The console of the kernel has no reboot word of its own any more when the
 * shell is a userland program, so the command is a file of /bin like any other.
 * It calls KSYS_REBOOT through the libc wrapper: the kernel resets the machine
 * through the port. This is a hard reset - the kernel does not flush the caches
 * of the disks before the port pulls the line - so data that is only in a cache
 * can be lost. A clean power off is a different operation and there is no ABI
 * for it in this system yet.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char *const argv[], char *const envp[])
{
    (void)argc;
    (void)argv;
    (void)envp;

    if (reboot() != 0) {
        fprintf(stderr, "reboot: %s\n", strerror(errno));
        return ULIBC_EXIT_FAILURE;
    }

    /* The machine should be gone by now; if it is not, say so. */
    fprintf(stderr, "reboot: the machine is still running\n");
    return ULIBC_EXIT_FAILURE;
}
