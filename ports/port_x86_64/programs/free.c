/*
 * Micro OS — free, the memory the machine has.
 *
 * Reads /proc/meminfo and prints it as-is: the kernel already reports heap,
 * PSRAM and filesystem in a readable form.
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
    printf("usage: free\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char buf[1024];

    (void)envp;

    if (argc > 1) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        }
        printf("free: unknown option: %s\n", argv[1]);
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    if (read_file("/proc/meminfo", buf, sizeof(buf)) < 0) {
        printf("free: cannot read /proc/meminfo\n");
        return ULIBC_EXIT_FAILURE;
    }

    /* Match the kernel shell: show heap line(s) in the same short form. */
    {
        const char *p = buf;
        int printed = 0;
        while (*p != '\0') {
            const char *line = p;
            const char *end = strchr(p, '\n');
            size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
            if (len >= 12 && strncmp(line, "kernel heap:", 12) == 0) {
                printf("heap:%.*s\n", (int)(len - 12), line + 12);
                printed = 1;
            } else if (len >= 6 && strncmp(line, "psram:", 6) == 0) {
                printf("%.*s\n", (int)len, line);
                printed = 1;
            }
            p = (end != NULL) ? end + 1 : p + len;
        }
        if (!printed) {
            printf("%s", buf);
            if (buf[0] != '\0' && buf[strlen(buf) - 1] != '\n') {
                printf("\n");
            }
        }
    }
    return ULIBC_EXIT_SUCCESS;
}
