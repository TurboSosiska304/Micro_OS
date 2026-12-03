/*
 * Micro OS — suspend, S3 sleep as a userland program.
 *
 * EXPERIMENTAL: the resume path of this port is not finished - the context of
 * the sleep, the application processors and the devices are not restored yet,
 * so the machine may not come back. Use it only on a machine whose data you
 * can lose.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdlib.h>

#define SLEEP_MAX_S3_S 300u

int main(int argc, char *const argv[], char *const envp[])
{
    unsigned long seconds;
    char *end = NULL;

    (void)envp;

    if (argc != 2) {
        printf("usage: suspend <seconds>\n");
        printf("EXPERIMENTAL: resume is not finished; the machine may not come back.\n");
        return ULIBC_EXIT_FAILURE;
    }

    errno = 0;
    seconds = strtoul(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0' || errno != 0) {
        printf("suspend: %s: not a number of seconds\n", argv[1]);
        return ULIBC_EXIT_FAILURE;
    }
    if (seconds < 1u || seconds > SLEEP_MAX_S3_S) {
        printf("suspend: %lu: expected 1..%u seconds\n", seconds, SLEEP_MAX_S3_S);
        return ULIBC_EXIT_FAILURE;
    }

    printf("suspend: %lu seconds, waking at the RTC alarm\n", seconds);
    printf("suspend: EXPERIMENTAL, resume is not finished\n");

    if (microos_suspend((unsigned int)seconds) != 0) {
        if (errno == ENOSYS || errno == ENOTSUP) {
            printf("suspend: S5/S3 is not available here\n");
        } else {
            printf("suspend: the machine did not sleep: %s\n", strerror(errno));
        }
        return ULIBC_EXIT_FAILURE;
    }

    printf("suspend: awake\n");
    return ULIBC_EXIT_SUCCESS;
}
