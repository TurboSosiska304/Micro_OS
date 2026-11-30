/*
 * Micro OS — dmesg, the kernel log read as a file.
 *
 * The log lives in /proc/kmsg now that the shell is a program of the userland:
 * a builtin of the kernel shell is not a command a ring 3 shell can call. The
 * file is the same ring klog_dump produces, so the answer is the answer the
 * old command gave.
 */
#include "ulibc.h"

#include "kernel/errno.h"

#define DMESG_CHUNK 512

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
    char buffer[DMESG_CHUNK];
    int fd;

    (void)argc;
    (void)argv;
    (void)envp;

    fd = open("/proc/kmsg", ULIBC_O_RDONLY);
    if (fd < 0) {
        printf("dmesg: /proc/kmsg: error %ld\n", fd < 0 ? -fd : fd);
        return ULIBC_EXIT_FAILURE;
    }

    for (;;) {
        long got = read(fd, buffer, sizeof(buffer));

        if (got < 0) {
            if (got == KERR_AGAIN) {
                continue;
            }
            (void)close(fd);
            printf("dmesg: /proc/kmsg: error %ld\n", -got);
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
