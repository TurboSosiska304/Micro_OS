/*
 * Micro OS — shutdown, one command for poweroff/reboot/halt.
 *
 * poweroff, reboot and halt already exist as programs; this is the single
 * wrapper a person expects. The clean sequence is the kernel's (sync, stop
 * tasks, log, umount, flush, port action).
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>

#include "kernel/errno.h"

static void usage(void)
{
    printf("usage: shutdown [-r|-h|-P]\n");
    printf("  -r  reboot\n");
    printf("  -h  halt\n");
    printf("  -P  power off (default)\n");
}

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
    enum { ACT_POWEROFF, ACT_HALT, ACT_REBOOT } action = ACT_POWEROFF;
    int i;
    int rc;

    (void)envp;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) {
            action = ACT_REBOOT;
        } else if (strcmp(argv[i], "-h") == 0) {
            action = ACT_HALT;
        } else if (strcmp(argv[i], "-P") == 0) {
            action = ACT_POWEROFF;
        } else if (strcmp(argv[i], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        } else {
            printf("shutdown: unknown option: %s\n", argv[i]);
            usage();
            return ULIBC_EXIT_FAILURE;
        }
    }

    if (action == ACT_REBOOT) {
        printf("shutdown: rebooting\n");
        rc = reboot();
        if (rc < 0) {
            printf("shutdown: reboot refused: %s (rc=%d)\n", reason(rc), rc);
            return ULIBC_EXIT_FAILURE;
        }
    } else if (action == ACT_HALT) {
        printf("shutdown: halting\n");
        rc = halt();
        if (rc < 0) {
            printf("shutdown: halt refused: %s (rc=%d)\n", reason(rc), rc);
            return ULIBC_EXIT_FAILURE;
        }
    } else {
        printf("shutdown: powering off\n");
        rc = poweroff();
        if (rc < 0) {
            printf("shutdown: poweroff refused: %s (rc=%d)\n", reason(rc), rc);
            return ULIBC_EXIT_FAILURE;
        }
    }

    return ULIBC_EXIT_SUCCESS;
}
