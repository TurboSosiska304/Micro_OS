/*
 * Micro OS — gpuring, the GPU ring diagnostic as a userland program.
 *
 * Sends N batches of 100000 elements through the GPU ring simulator. The
 * kernel executes each batch as dst[i] = a*src[i] + b, waits for the fence
 * and verifies the result. The program prints the contract and the timing.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdlib.h>

#define GPURING_ELEMS 100000u

int main(int argc, char *const argv[], char *const envp[])
{
    unsigned long n = 1u;

    (void)envp;

    if (argc > 2) {
        printf("usage: gpuring [N]\n");
        return ULIBC_EXIT_FAILURE;
    }

    if (argc == 2) {
        char *end = NULL;

        errno = 0;
        n = strtoul(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || errno != 0 || n == 0u || n > 100000u) {
            printf("gpuring: N must be 1..100000\n");
            return ULIBC_EXIT_FAILURE;
        }
    }

    {
        long ms = microos_gpuring((unsigned int)n);

        if (ms < 0) {
            printf("gpuring: failed: %s\n", strerror(errno));
            return ULIBC_EXIT_FAILURE;
        }

        /* The line says whose maths it was: the ring is real, the device is
         * the simulator of this build, so the numbers come from the CPU. A
         * number that does not name its source is a lie by omission. */
        printf("gpuring: %u ops x %lu batches in %lu ms, fences ok "
               "(simulated device: the cpu did the maths)\n",
               (unsigned)GPURING_ELEMS, n, (unsigned long)ms);
    }

    return ULIBC_EXIT_SUCCESS;
}
