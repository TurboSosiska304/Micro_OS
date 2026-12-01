/*
 * Micro OS — uptime, how long the machine has been running.
 *
 * Reads /proc/uptime; the format is "up N s, M ticks".
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>

static int read_file(const char *path, char *buf, size_t size)
{
    int fd = open(path, O_RDONLY);
    long got;
    size_t used = 0;

    if (fd < 0 || size == 0) {
        if (fd >= 0) {
            close(fd);
        }
        return -1;
    }

    while (used + 1 < size) {
        got = read(fd, buf + used, size - 1 - used);
        if (got < 0) {
            close(fd);
            return -1;
        }
        if (got == 0) {
            break;
        }
        used += (size_t)got;
    }

    buf[used] = '\0';
    close(fd);
    return (int)used;
}

static void usage(void)
{
    printf("usage: uptime\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char buf[128];
    size_t len;

    (void)envp;

    if (argc > 1) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        }
        printf("uptime: unknown option: %s\n", argv[1]);
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    if (read_file("/proc/uptime", buf, sizeof(buf)) < 0) {
        printf("uptime: cannot read /proc/uptime\n");
        return ULIBC_EXIT_FAILURE;
    }

    len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
        buf[--len] = '\0';
    }

    printf("%s\n", buf);
    return ULIBC_EXIT_SUCCESS;
}
