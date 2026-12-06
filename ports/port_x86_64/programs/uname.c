/*
 * Micro OS — uname, the name of the machine as a program.
 *
 * A shell of ring 3 reads the same facts the kernel shell had: /proc/version
 * and /proc/cpuinfo. The default is the name of the system; -a prints the
 * system, the release, the machine and the platform.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>

static int read_file(const char *path, char *buf, size_t size)
{
    int fd = open(path, O_RDONLY);
    long got;
    size_t used = 0;

    if (fd < 0 || size == 0) {
        if (fd >= 0) {
            close(fd);
        }
        return -1;
    }

    while (used + 1 < size) {
        got = read(fd, buf + used, size - 1 - used);
        if (got < 0) {
            close(fd);
            return -1;
        }
        if (got == 0) {
            break;
        }
        used += (size_t)got;
    }

    buf[used] = '\0';
    close(fd);
    return (int)used;
}

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static bool parse_kv(const char *buf, const char *key, char *out, size_t out_size)
{
    size_t klen = strlen(key);
    const char *p = buf;

    while (*p != '\0') {
        const char *line = p;
        const char *end = strchr(p, '\n');
        size_t len = end != NULL ? (size_t)(end - p) : strlen(p);

        if (len > klen && strncmp(line, key, klen) == 0 && line[klen] == ':') {
            const char *val = skip_ws(line + klen + 1);
            size_t vlen = (size_t)((line + len) - val);

            if (vlen >= out_size) {
                vlen = out_size - 1;
            }
            memcpy(out, val, vlen);
            out[vlen] = '\0';
            return true;
        }

        p = (end != NULL) ? end + 1 : p + len;
    }

    out[0] = '\0';
    return false;
}

static void rstrip(char *text)
{
    size_t len = strlen(text);

    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r' || text[len - 1] == ' ' ||
                       text[len - 1] == '\t')) {
        text[--len] = '\0';
    }
}

static void usage(void)
{
    printf("usage: uname [-a]\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    char version[256];
    char cpuinfo[512];
    char machine[96];
    char platform[64];
    char arch[64];
    char name[64];
    char release[64];
    bool all = false;
    int i;

    (void)envp;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "--all") == 0) {
            all = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        } else {
            printf("uname: unknown option: %s\n", argv[i]);
            usage();
            return ULIBC_EXIT_FAILURE;
        }
    }

    if (read_file("/proc/version", version, sizeof(version)) < 0) {
        snprintf(version, sizeof(version), "MicroOS unknown\n");
    }
    rstrip(version);

    /* /proc/version is "name version (build)". */
    {
        const char *sp = strchr(version, ' ');
        size_t nlen = sp != NULL ? (size_t)(sp - version) : strlen(version);

        if (nlen >= sizeof(name)) {
            nlen = sizeof(name) - 1;
        }
        memcpy(name, version, nlen);
        name[nlen] = '\0';

        if (sp != NULL) {
            const char *rp = sp + 1;
            const char *rend = strchr(rp, ' ');
            size_t rlen = rend != NULL ? (size_t)(rend - rp) : strlen(rp);

            if (rlen >= sizeof(release)) {
                rlen = sizeof(release) - 1;
            }
            memcpy(release, rp, rlen);
            release[rlen] = '\0';
        } else {
            snprintf(release, sizeof(release), "unknown");
        }
    }

    if (read_file("/proc/cpuinfo", cpuinfo, sizeof(cpuinfo)) < 0) {
        cpuinfo[0] = '\0';
    }

    if (!parse_kv(cpuinfo, "machine", machine, sizeof(machine))) {
        machine[0] = '\0';
    }
    if (!parse_kv(cpuinfo, "platform", platform, sizeof(platform))) {
        platform[0] = '\0';
    }
    if (!parse_kv(cpuinfo, "arch", arch, sizeof(arch))) {
        arch[0] = '\0';
    }

    if (machine[0] == '\0') {
        if (arch[0] != '\0') {
            snprintf(machine, sizeof(machine), "%s", arch);
        } else {
            snprintf(machine, sizeof(machine), "unknown");
        }
    }

    if (all) {
        /* system name, release, arch, machine, platform */
        if (platform[0] != '\0') {
            printf("%s %s %s %s %s\n", name[0] != '\0' ? name : "MicroOS",
                   release[0] != '\0' ? release : "unknown", arch[0] != '\0' ? arch : "unknown",
                   machine, platform);
        } else {
            printf("%s %s %s %s\n", name[0] != '\0' ? name : "MicroOS",
                   release[0] != '\0' ? release : "unknown", arch[0] != '\0' ? arch : "unknown",
                   machine);
        }
    } else {
        /* Match the kernel shell: name version arch. */
        printf("%s %s %s\n", name[0] != '\0' ? name : "MicroOS",
               release[0] != '\0' ? release : "unknown", arch[0] != '\0' ? arch : "unknown");
    }

    return ULIBC_EXIT_SUCCESS;
}
