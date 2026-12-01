/*
 * Micro OS — ps, the tasks the machine is running.
 *
 * Reads /proc/tasks. The kernel reports pid, priority, state and name.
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
    printf("usage: ps\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char buf[4096];

    (void)envp;

    if (argc > 1) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        }
        printf("ps: unknown option: %s\n", argv[1]);
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    if (read_file("/proc/tasks", buf, sizeof(buf)) < 0) {
        printf("ps: cannot read /proc/tasks\n");
        return ULIBC_EXIT_FAILURE;
    }

    printf("%s", buf);
    if (buf[0] != '\0' && buf[strlen(buf) - 1] != '\n') {
        printf("\n");
    }
    return ULIBC_EXIT_SUCCESS;
}
