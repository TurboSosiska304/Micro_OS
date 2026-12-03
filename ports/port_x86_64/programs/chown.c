/*
 * Micro OS — chown, the owner of a file changed by a program of the image.
 *
 * The shell of the kernel has chown, but a person works through /bin/sh:
 * the command is a file in /bin, not a word the kernel parses.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void usage(void)
{
    printf("usage: chown <uid> <path>...\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    unsigned long owner;
    char *end = NULL;
    int status = 0;
    int i;

    (void)envp;

    if (argc >= 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    if (argc < 3) {
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    errno = 0;
    owner = strtoul(argv[1], &end, 10);
    if (end == argv[1] || (end != NULL && *end != '\0') || errno == ERANGE || owner > 32767u) {
        printf("chown: %s: a uid is 0..32767\n", argv[1]);
        return ULIBC_EXIT_FAILURE;
    }

    for (i = 2; i < argc; i++) {
        if (chown(argv[i], (uid_t)owner, (gid_t)-1) != 0) {
            printf("chown: %s: %s\n", argv[i], strerror(errno));
            status = ULIBC_EXIT_FAILURE;
        }
    }

    return status;
}
