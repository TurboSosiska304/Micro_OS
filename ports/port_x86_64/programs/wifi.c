/*
 * Micro OS — wifi, the wireless radio read as a file.
 *
 * The diagnostics of the Intel 8265 live in /proc/wifi: the same text the
 * kernel command printed, produced by the port's formatter. A userland shell
 * reads the file, so the radio can be inspected without a builtin in the
 * kernel.
 */
#include "ulibc.h"

#include "kernel/errno.h"

#define WIFI_CHUNK 512

static int write_all(int fd, const char *data, size_t count)
{
    while (count > 0) {
        long wrote = write(fd, data, count);

        if (wrote < 0) {
            if (wrote == KERR_AGAIN) {
                continue;
            }
            return -1;
        }
        if (wrote == 0) {
            return -1;
        }

        data += wrote;
        count -= (size_t)wrote;
    }

    return 0;
}

int main(int argc, char *const argv[], char *const envp[])
{
    char buffer[WIFI_CHUNK];
    int fd;

    (void)argc;
    (void)argv;
    (void)envp;

    fd = open("/proc/wifi", ULIBC_O_RDONLY);
    if (fd < 0) {
        printf("wifi: /proc/wifi: error %ld\n", fd < 0 ? -fd : fd);
        return ULIBC_EXIT_FAILURE;
    }

    for (;;) {
        long got = read(fd, buffer, sizeof(buffer));

        if (got < 0) {
            if (got == KERR_AGAIN) {
                continue;
            }
            (void)close(fd);
            printf("wifi: /proc/wifi: error %ld\n", -got);
            return ULIBC_EXIT_FAILURE;
        }
        if (got == 0) {
            break;
        }
        if (write_all(ULIBC_STDOUT, buffer, (size_t)got) != 0) {
            (void)close(fd);
            return ULIBC_EXIT_FAILURE;
        }
    }

    (void)close(fd);
    return ULIBC_EXIT_SUCCESS;
}
