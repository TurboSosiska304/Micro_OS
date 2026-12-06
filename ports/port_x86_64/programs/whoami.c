/*
 * Micro OS — whoami.
 *
 * The name of the account this process runs as. The uid comes from the
 * kernel; the name comes from /etc/passwd when it is there, and the number
 * answers when it is not - the command always gives a meaningful answer.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int read_all(const char *path, char *buf, size_t cap)
{
    int fd = open(path, O_RDONLY);
    size_t len = 0;

    if (fd < 0) {
        return -1;
    }
    while (len + 1 < cap) {
        ssize_t got = read(fd, buf + len, cap - 1 - len);
        if (got <= 0) {
            break;
        }
        len += (size_t)got;
    }
    close(fd);
    buf[len] = '\0';
    return 0;
}

static unsigned parse_uint(const char *s)
{
    unsigned v = 0;

    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (unsigned)(*s - '0');
        s++;
    }
    return v;
}

static void name_by_uid(const char *passwd, unsigned uid, char *out, size_t out_cap)
{
    const char *p = passwd;
    char line[256];

    while (*p != '\0') {
        size_t n = 0;
        char *c1;
        char *c2;

        while (*p != '\0' && *p != '\n' && n + 1 < sizeof(line)) {
            line[n++] = *p++;
        }
        line[n] = '\0';
        if (*p == '\n') {
            p++;
        }

        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }

        c1 = strchr(line, ':');
        if (c1 == NULL)
            continue;
        c2 = strchr(c1 + 1, ':');
        if (c2 == NULL)
            continue;
        if (strchr(c2 + 1, ':') == NULL)
            continue;

        if (parse_uint(c2 + 1) != uid) {
            continue;
        }

        n = (size_t)(c1 - line);
        if (n >= out_cap) {
            n = out_cap - 1;
        }
        memcpy(out, line, n);
        out[n] = '\0';
        return;
    }

    snprintf(out, out_cap, "%u", uid);
}

static void usage(void)
{
    printf("usage: whoami\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char passwd[2048];
    char name[64];
    unsigned uid;

    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }
    if (argc != 1) {
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    uid = (unsigned)getuid();
    name[0] = '\0';
    if (read_all("/etc/passwd", passwd, sizeof(passwd)) == 0) {
        name_by_uid(passwd, uid, name, sizeof(name));
    } else {
        snprintf(name, sizeof(name), "%u", uid);
    }

    printf("%s\n", name);
    return ULIBC_EXIT_SUCCESS;
}
