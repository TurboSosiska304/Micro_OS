/*
 * Micro OS — df.
 *
 * The ABI has no statfs syscall, but the kernel publishes the numbers of the
 * volumes in /proc/meminfo. Read them and report them: an honest answer from
 * a real source, and a command that works from /bin/sh the same as from the
 * console.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void usage(void)
{
    printf("usage: df [-h] [path]\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char buf[512];
    int fd;
    ssize_t got;
    size_t len = 0;

    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    if (argc > 2) {
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    fd = open("/proc/meminfo", O_RDONLY);
    if (fd < 0) {
        printf("df: not supported: no statfs/mount-list syscall in the ABI\n");
        printf("df: need KSYS_STATFS (or /proc/mounts) and a userland ABI\n");
        return ULIBC_EXIT_FAILURE;
    }

    while (len < sizeof(buf) - 1) {
        got = read(fd, buf + len, sizeof(buf) - 1 - len);
        if (got <= 0) {
            break;
        }
        len += (size_t)got;
    }
    close(fd);
    buf[len] = '\0';

    /*
     * The filesystem line is the one df answers with. Print it as a person
     * would read it; if the line is missing, show the whole record so the
     * answer is still meaningful.
     */
    {
        const char *fs = strstr(buf, "filesystem:");
        if (fs != NULL) {
            const char *end = strchr(fs, '\n');
            size_t n = (end != NULL) ? (size_t)(end - fs) : strlen(fs);
            printf("df: / ");
            for (size_t i = 0; i < n; i++) {
                putchar(fs[i]);
            }
            putchar('\n');
            return ULIBC_EXIT_SUCCESS;
        }
    }

    printf("%s", buf);
    if (len == 0 || buf[len - 1] != '\n') {
        printf("\n");
    }
    return ULIBC_EXIT_SUCCESS;
}
