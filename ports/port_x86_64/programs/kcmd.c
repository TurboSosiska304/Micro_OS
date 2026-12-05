/*
 * Micro OS — kcmd, the generic bridge from /bin/sh to kernel commands.
 *
 * Any kernel console command can be run from term by writing its line to
 * /proc/cmd. The kernel executes it through the same dispatcher as the
 * console (kshell_execute), so no command logic is duplicated. Output goes
 * to this process's stdout/stderr because the command runs in this syscall.
 *
 * Usage:
 *   kcmd <command> [args...]
 *   <name> [args...]          (argv[0] is used as the command name)
 */
#include "ulibc.h"

#include "kernel/errno.h"

#define KCMD_MAX 240

static int write_all(int fd, const char *data, unsigned long count)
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
        count -= (unsigned long)wrote;
    }

    return 0;
}

static unsigned long append(char *dst, unsigned long pos, unsigned long cap, const char *src)
{
    while (src != NULL && *src != '\0' && pos + 1u < cap) {
        dst[pos++] = *src++;
    }
    if (cap > 0) {
        dst[pos < cap ? pos : cap - 1u] = '\0';
    }
    return pos;
}

static const char *base_name(const char *path)
{
    const char *base = path;
    const char *p;

    if (path == NULL) {
        return "kcmd";
    }
    for (p = path; *p != '\0'; p++) {
        if (*p == '/') {
            base = p + 1;
        }
    }
    return base[0] != '\0' ? base : path;
}

int main(int argc, char *const argv[], char *const envp[])
{
    char line[KCMD_MAX];
    char status[64];
    unsigned long pos = 0;
    int fd;
    int i;
    int start = 1;
    const char *name;

    (void)envp;

    name = base_name((argc > 0) ? argv[0] : "kcmd");

    /* If invoked as "kcmd" / "microos", the command name is argv[1]. */
    if (strcmp(name, "kcmd") == 0 || strcmp(name, "microos") == 0) {
        if (argc < 2) {
            printf("usage: kcmd <kernel-command> [args...]\n");
            printf("       (or invoke as the command name)\n");
            return ULIBC_EXIT_FAILURE;
        }
        start = 1;
    } else {
        /* Invoked as the command name itself (symlink/copy). */
        pos = append(line, pos, sizeof(line), name);
        start = 1;
    }

    for (i = start; i < argc; i++) {
        if (pos > 0) {
            pos = append(line, pos, sizeof(line), " ");
        }
        pos = append(line, pos, sizeof(line), argv[i]);
    }

    if (pos == 0) {
        return ULIBC_EXIT_SUCCESS;
    }

    fd = open("/proc/cmd", ULIBC_O_WRONLY);
    if (fd < 0) {
        printf("%s: /proc/cmd: error %d\n", name, (int)fd);
        return ULIBC_EXIT_FAILURE;
    }
    if (write_all(fd, line, pos) != 0) {
        (void)close(fd);
        printf("%s: /proc/cmd: write error\n", name);
        return ULIBC_EXIT_FAILURE;
    }
    (void)close(fd);

    /* Read back status. */
    fd = open("/proc/cmd", ULIBC_O_RDONLY);
    if (fd >= 0) {
        long got = read(fd, status, sizeof(status) - 1);
        if (got > 0) {
            status[got] = '\0';
            /* "rc=0\n" */
            if (status[0] == 'r' && status[1] == 'c' && status[2] == '=') {
                int rc = (int)(status[3] - '0');
                if (status[3] == '-' && status[4] == '1') {
                    rc = -1;
                } else {
                    /* parse small int */
                    const char *p = status + 3;
                    int sign = 1;
                    int v = 0;
                    if (*p == '-') {
                        sign = -1;
                        p++;
                    }
                    while (*p >= '0' && *p <= '9') {
                        v = v * 10 + (*p - '0');
                        p++;
                    }
                    rc = sign * v;
                }
                (void)close(fd);
                return rc == 0 ? ULIBC_EXIT_SUCCESS : ULIBC_EXIT_FAILURE;
            }
        }
        (void)close(fd);
    }

    return ULIBC_EXIT_SUCCESS;
}
