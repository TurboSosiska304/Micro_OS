/*
 * Micro OS — service, start or stop a service of the machine from ring 3.
 *
 * The kernel owns the services; a program of the userland asks for them
 * through the syscall. This is the small door init scripts and a shell of
 * /bin/sh use now that the commands live in the kernel shell, not in /bin.
 */
#include "ulibc.h"

#include <string.h>

#include "kernel/errno.h"

int main(int argc, char *const argv[], char *const envp[])
{
    char arg[128];
    size_t used = 0;
    int i;
    int rc;

    (void)envp;

    if (argc < 2) {
        printf("usage: service <name> [arg...]\n");
        return ULIBC_EXIT_FAILURE;
    }

    arg[0] = '\0';
    for (i = 2; i < argc; i++) {
        size_t len = strlen(argv[i]);
        size_t need = len + (used > 0 ? 1 : 0);

        if (used + need >= sizeof(arg)) {
            need = sizeof(arg) - 1 - used;
        }
        if (need == 0) {
            break;
        }
        if (used > 0 && used + 1 < sizeof(arg)) {
            arg[used++] = ' ';
        }
        if (len > sizeof(arg) - 1 - used) {
            len = sizeof(arg) - 1 - used;
        }
        memcpy(arg + used, argv[i], len);
        used += len;
        arg[used] = '\0';
    }

    rc = microos_service(argv[1], used > 0 ? arg : (argc > 2 ? "" : NULL));
    if (rc == KERR_NOSYS) {
        return ULIBC_EXIT_SUCCESS;
    }
    if (rc < 0) {
        printf("service: %s: error %d\n", argv[1], -rc);
        return ULIBC_EXIT_FAILURE;
    }

    return ULIBC_EXIT_SUCCESS;
}
