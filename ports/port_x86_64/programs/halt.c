/*
 * Micro OS — halt, ask the machine to stop cleanly.
 *
 * The command goes through KSYS_POWER: the kernel syncs the volumes, flushes
 * the disks, unmounts every mount and then asks the port to halt. On success
 * the call does not return; on failure it reports the error and the machine
 * stays up.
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

    if (halt() != 0) {
        fprintf(stderr, "halt: %s\n", strerror(errno));
        return ULIBC_EXIT_FAILURE;
    }

    fprintf(stderr, "halt: the machine is still running\n");
    return ULIBC_EXIT_FAILURE;
}
