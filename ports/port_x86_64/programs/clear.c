/*
 * Micro OS — clear, erase the terminal screen.
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>

static void usage(void)
{
    printf("usage: clear\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    (void)envp;

    if (argc > 1) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        }
        printf("clear: unknown option: %s\n", argv[1]);
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    /* Clear screen and move cursor home. */
    printf("\033[2J\033[H");
    return ULIBC_EXIT_SUCCESS;
}
