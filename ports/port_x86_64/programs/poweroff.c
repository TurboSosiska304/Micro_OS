/*
 * Micro OS — poweroff, the clean end of the machine from /bin/sh.
 *
 * The clean sequence is the kernel's (sync, SIGTERM, bounded wait, log,
 * umount, disk flush, port ACPI/off). This program only asks for it through
 * KSYS_POWER, the same door the kshell command uses.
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
        printf("usage: poweroff [-f]\n");
        return ULIBC_EXIT_FAILURE;
    }

    if (force) {
        printf("poweroff: -f, the machine is taken down without a sync\n");
    } else {
        printf("poweroff: the clean end of the machine (off)\n");
    }

    rc = poweroff();
    if (rc < 0) {
        printf("poweroff: refused: %s (rc=%d)\n", reason(rc), rc);
        return ULIBC_EXIT_FAILURE;
    }

    return ULIBC_EXIT_SUCCESS;
}
