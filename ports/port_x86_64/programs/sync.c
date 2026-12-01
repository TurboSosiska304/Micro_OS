/*
 * Micro OS — sync, bring every volume to the medium.
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void usage(void)
{
    printf("usage: sync\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    (void)envp;

    if (argc > 1) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        }
        printf("sync: unknown option: %s\n", argv[1]);
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    sync();
    return ULIBC_EXIT_SUCCESS;
}
