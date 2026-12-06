/*
 * Micro OS — id.
 *
 * The uid and gid of this process, with the names /etc/passwd and /etc/group
 * give them. A name that is not in a file answers with the number alone, so
 * the command is always meaningful.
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

struct pw {
    char name[64];
    char home[128];
    char shell[128];
    int found;
};

static void lookup_passwd(const char *passwd, unsigned uid, struct pw *pw)
{
    const char *p = passwd;
    char line[320];

    memset(pw, 0, sizeof(*pw));
    while (*p != '\0') {
        size_t n = 0;
        char *c1;
        char *c2;
        char *c3;
        char *c4;
        char *c5;
        char *c6;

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
        c3 = strchr(c2 + 1, ':');
        if (c3 == NULL)
            continue;
        c4 = strchr(c3 + 1, ':');
        if (c4 == NULL)
            continue;
        c5 = strchr(c4 + 1, ':');
        if (c5 == NULL)
            continue;
        c6 = strchr(c5 + 1, ':');
        /* c6 may be NULL (no trailing field) */

        if (parse_uint(c2 + 1) != uid) {
            continue;
        }

        n = (size_t)(c1 - line);
        if (n >= sizeof(pw->name))
            n = sizeof(pw->name) - 1;
        memcpy(pw->name, line, n);
        pw->name[n] = '\0';

        n = (size_t)(c5 - (c4 + 1));
        if (n >= sizeof(pw->home))
            n = sizeof(pw->home) - 1;
        memcpy(pw->home, c4 + 1, n);
        pw->home[n] = '\0';

        if (c6 != NULL) {
            n = strlen(c5 + 1);
        } else {
            n = strlen(c5 + 1);
        }
        if (n >= sizeof(pw->shell))
            n = sizeof(pw->shell) - 1;
        memcpy(pw->shell, c5 + 1, n);
        pw->shell[n] = '\0';

        pw->found = 1;
        return;
    }
}

static void lookup_group(const char *group, unsigned gid, char *name, size_t cap)
{
    const char *p = group;
    char line[256];

    name[0] = '\0';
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

        if (parse_uint(c2 + 1) != gid) {
            continue;
        }

        n = (size_t)(c1 - line);
        if (n >= cap)
            n = cap - 1;
        memcpy(name, line, n);
        name[n] = '\0';
        return;
    }
}

static void usage(void)
{
    printf("usage: id\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char passwd_buf[2048];
    char group_buf[1024];
    struct pw pw;
    char gname[64];
    unsigned uid;
    unsigned gid;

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
    gid = (unsigned)getgid();

    if (read_all("/etc/passwd", passwd_buf, sizeof(passwd_buf)) == 0) {
        lookup_passwd(passwd_buf, uid, &pw);
    } else {
        memset(&pw, 0, sizeof(pw));
    }

    gname[0] = '\0';
    if (read_all("/etc/group", group_buf, sizeof(group_buf)) == 0) {
        lookup_group(group_buf, gid, gname, sizeof(gname));
    }

    if (pw.found) {
        const char *home = (pw.home[0] != '\0') ? pw.home : "/";
        const char *shell = (pw.shell[0] != '\0') ? pw.shell : "none";
        if (gname[0] != '\0') {
            printf("uid=%u(%s) gid=%u(%s) home=%s shell=%s\n", uid, pw.name, gid, gname, home,
                   shell);
        } else {
            printf("uid=%u(%s) gid=%u home=%s shell=%s\n", uid, pw.name, gid, home, shell);
        }
    } else if (gname[0] != '\0') {
        printf("uid=%u gid=%u(%s) (no account of this uid)\n", uid, gid, gname);
    } else {
        printf("uid=%u gid=%u (no account of this uid)\n", uid, gid);
    }

    return ULIBC_EXIT_SUCCESS;
}
