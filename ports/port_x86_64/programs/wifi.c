/*
 * Micro OS — wifi, the wireless radio read and controlled as a file.
 *
 * /proc/wifi holds the status text (read-only). /proc/wifi_ctl accepts a
 * command on write (start --yes, scan, trace, info) and returns the result
 * on read. The program is the userland front for the same kernel path the
 * console command uses.
 */
#include "ulibc.h"

#include "kernel/errno.h"

#define WIFI_CHUNK 512
#define WIFI_CMD_MAX 128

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

static int print_file(const char *path)
{
    char buffer[WIFI_CHUNK];
    int fd = open(path, ULIBC_O_RDONLY);

    if (fd < 0) {
        printf("wifi: %s: error %ld\n", path, -fd);
        return ULIBC_EXIT_FAILURE;
    }

    for (;;) {
        long got = read(fd, buffer, sizeof(buffer));

        if (got < 0) {
            if (got == KERR_AGAIN) {
                continue;
            }
            (void)close(fd);
            printf("wifi: %s: error %ld\n", path, -got);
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

static size_t append_str(char *dst, size_t pos, size_t cap, const char *src)
{
    while (src != NULL && *src != '\0' && pos + 1u < cap) {
        dst[pos++] = *src++;
    }
    dst[pos < cap ? pos : cap - 1u] = '\0';
    return pos;
}

int main(int argc, char *const argv[], char *const envp[])
{
    char cmd[WIFI_CMD_MAX];
    size_t pos = 0u;
    int i;
    int fd;

    (void)envp;

    if (argc <= 1) {
        return print_file("/proc/wifi");
    }

    cmd[0] = '\0';
    for (i = 1; i < argc; i++) {
        if (i > 1) {
            pos = append_str(cmd, pos, sizeof(cmd), " ");
        }
        pos = append_str(cmd, pos, sizeof(cmd), argv[i]);
    }

    fd = open("/proc/wifi_ctl", ULIBC_O_WRONLY);
    if (fd < 0) {
        printf("wifi: /proc/wifi_ctl: error %ld\n", -fd);
        return ULIBC_EXIT_FAILURE;
    }
    if (write_all(fd, cmd, pos) != 0) {
        (void)close(fd);
        printf("wifi: /proc/wifi_ctl: write error\n");
        return ULIBC_EXIT_FAILURE;
    }
    (void)close(fd);

    return print_file("/proc/wifi_ctl");
}
