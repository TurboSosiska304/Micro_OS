/*
 * Micro OS — reboot, the clean restart of the machine from /bin/sh.
 *
 * Same clean path as poweroff, then the port resets the machine.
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
        printf("usage: reboot [-f]\n");
        return ULIBC_EXIT_FAILURE;
    }

    if (force) {
        printf("reboot: -f, the machine is taken down without a sync\n");
    } else {
        printf("reboot: the clean end of the machine (reboot)\n");
    }

    rc = reboot();
    if (rc < 0) {
        printf("reboot: refused: %s (rc=%d)\n", reason(rc), rc);
        return ULIBC_EXIT_FAILURE;
    }

    return ULIBC_EXIT_SUCCESS;
}
