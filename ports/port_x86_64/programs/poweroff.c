/*
 * Micro OS — poweroff, ask the machine to turn off cleanly.
 *
 * The command goes through KSYS_POWER: the kernel syncs the volumes, flushes
 * the disks, unmounts every mount and then asks the port to remove power. On
 * success the call does not return; on failure it reports the error and the
 * machine stays up.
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

    if (poweroff() != 0) {
        fprintf(stderr, "poweroff: %s\n", strerror(errno));
        return ULIBC_EXIT_FAILURE;
    }

    fprintf(stderr, "poweroff: the machine is still running\n");
    return ULIBC_EXIT_FAILURE;
}
