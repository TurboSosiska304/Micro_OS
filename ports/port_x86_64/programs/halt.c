/*
 * Micro OS — halt, the clean stop of the machine from /bin/sh.
 *
 * Same clean path as poweroff, but the port halts instead of powering off.
 */
#include "ulibc.h"

#include <string.h>

#include "kernel/errno.h"

static const char *reason(int rc)
{
    switch (rc) {
    case KERR_PERM:
        return "only the root takes the machine down";
    case KERR_IO:
        return "a disk did not answer the flush, the data is worth more than the speed";
    case KERR_BUSY:
        return "the machine is already going down, or a mount is busy";
    default:
        return "the volume or the disk refused to leave";
    }
}

int main(int argc, char *const argv[], char *const envp[])
{
    bool force = argc == 2 && strcmp(argv[1], "-f") == 0;
    int rc;

    (void)envp;

    if (argc > 1 && !force) {
        printf("usage: halt [-f]\n");
        return ULIBC_EXIT_FAILURE;
    }

    if (force) {
        printf("halt: -f, the machine is taken down without a sync\n");
    } else {
        printf("halt: the clean end of the machine (halt)\n");
    }

    rc = halt();
    if (rc < 0) {
        printf("halt: refused: %s (rc=%d)\n", reason(rc), rc);
        return ULIBC_EXIT_FAILURE;
    }

    return ULIBC_EXIT_SUCCESS;
}
