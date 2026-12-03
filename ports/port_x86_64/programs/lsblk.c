/*
 * Micro OS — lsblk, the block devices of the machine.
 *
 * Reads /proc/blockdev, where the kernel reports the devices and the cache
 * above them. The kshell had a builtin; a person works through /bin/sh.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void usage(void)
{
    printf("usage: lsblk\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char buf[1024];
    int fd;
    ssize_t got;
    size_t used = 0;

    (void)envp;

    if (argc > 1) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        }
        printf("lsblk: unknown option: %s\n", argv[1]);
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    fd = open("/proc/blockdev", O_RDONLY);
    if (fd < 0) {
        printf("lsblk: cannot read /proc/blockdev\n");
        return ULIBC_EXIT_FAILURE;
    }

    while (used + 1 < sizeof(buf)) {
        got = read(fd, buf + used, sizeof(buf) - 1 - used);
        if (got < 0) {
            close(fd);
            printf("lsblk: cannot read /proc/blockdev\n");
            return ULIBC_EXIT_FAILURE;
        }
        if (got == 0) {
            break;
        }
        used += (size_t)got;
    }
    buf[used] = '\0';
    close(fd);

    if (used == 0) {
        printf("lsblk: there is no block device\n");
        return ULIBC_EXIT_SUCCESS;
    }

    printf("%s", buf);
    if (buf[used - 1] != '\n') {
        printf("\n");
    }
    return ULIBC_EXIT_SUCCESS;
}
