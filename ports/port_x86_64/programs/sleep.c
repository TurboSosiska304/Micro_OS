/*
 * Micro OS — sleep, pause for a number of seconds.
 */
#include "ulibc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(void)
{
    printf("usage: sleep SECONDS\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char *end = NULL;
    unsigned long sec;

    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    if (argc != 2) {
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    sec = strtoul(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0') {
        printf("sleep: invalid number: %s\n", argv[1]);
        return ULIBC_EXIT_FAILURE;
    }

    sleep((unsigned)sec);
    return ULIBC_EXIT_SUCCESS;
}
