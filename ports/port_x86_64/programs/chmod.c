/*
 * Micro OS — chmod, the mode of a file changed by a program of the image.
 *
 * The shell of the kernel has a chmod, but a program of /bin is the form a
 * command takes when the console runs a userland shell: `chmod 0644 /bin/hello`
 * is a file the image carries, not a word the kernel parses. The mode is an
 * octal number, as in POSIX; every path after it gets the same mode. A path
 * that cannot be changed is reported on stderr and the status becomes 1, but
 * the rest of the paths are still tried.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static int parse_mode(const char *text, mode_t *mode)
{
    unsigned long value = 0;
    const char *p = text;

    if (p == NULL || *p == '\0') {
        return -1;
    }

    while (*p != '\0') {
        if (*p < '0' || *p > '7') {
            return -1;
        }
        value = (value * 8u) + (unsigned long)(*p - '0');
        if (value > 07777ul) {
            return -1;
        }
        p++;
    }

    *mode = (mode_t)value;
    return 0;
}

int main(int argc, char *const argv[], char *const envp[])
{
    mode_t mode;
    int status = 0;
    int i;

    (void)envp;

    if (argc < 3) {
        static const char usage[] = "usage: chmod MODE PATH...\n";

        (void)write(ULIBC_STDERR, usage, sizeof(usage) - 1);
        return ULIBC_EXIT_FAILURE;
    }

    if (parse_mode(argv[1], &mode) != 0) {
        fprintf(stderr, "chmod: invalid mode: %s\n", argv[1]);
        return ULIBC_EXIT_FAILURE;
    }

    for (i = 2; i < argc; i++) {
        if (chmod(argv[i], mode) != 0) {
            fprintf(stderr, "chmod: %s: %s\n", argv[i], strerror(errno));
            status = ULIBC_EXIT_FAILURE;
        }
    }

    return status;
}
