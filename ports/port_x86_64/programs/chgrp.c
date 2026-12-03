/*
 * Micro OS — chgrp, the group of a file changed by a program of the image.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void usage(void)
{
    printf("usage: chgrp <gid> <path>...\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    unsigned long group;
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
    group = strtoul(argv[1], &end, 10);
    if (end == argv[1] || (end != NULL && *end != '\0') || errno == ERANGE || group > 32767u) {
        printf("chgrp: %s: a gid is 0..32767\n", argv[1]);
        return ULIBC_EXIT_FAILURE;
    }

    for (i = 2; i < argc; i++) {
        if (chgrp(argv[i], (gid_t)group) != 0) {
            printf("chgrp: %s: %s\n", argv[i], strerror(errno));
            status = ULIBC_EXIT_FAILURE;
        }
    }

    return status;
}
