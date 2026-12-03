/*
 * Micro OS — ulimit, the limits of the task as a program.
 *
 * The kernel keeps three limits per task: memory, CPU time and open
 * descriptors. A person lowers them before running a program; a raise is
 * refused by the kernel. This is the /bin form of the kshell builtin.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

static void usage(void)
{
    printf("usage: ulimit [-m bytes | -c ms | -n fds]\n");
}

static int show_limits(void)
{
    struct rlimit mem;
    struct rlimit cpu;
    struct rlimit fds;

    if (getrlimit(RLIMIT_AS, &mem) != 0 || getrlimit(RLIMIT_CPU, &cpu) != 0 ||
        getrlimit(RLIMIT_NOFILE, &fds) != 0) {
        printf("ulimit: %s\n", strerror(errno));
        return ULIBC_EXIT_FAILURE;
    }

    printf("memory  %llu bytes\n", (unsigned long long)mem.rlim_cur);
    printf("cpu     %llu ms\n", (unsigned long long)cpu.rlim_cur);
    printf("fds     %llu\n", (unsigned long long)fds.rlim_cur);
    return ULIBC_EXIT_SUCCESS;
}

int main(int argc, char *const argv[], char *const envp[])
{
    struct rlimit limit;
    unsigned long long value;
    char *end = NULL;
    int resource;

    (void)envp;

    if (argc == 1) {
        return show_limits();
    }

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    if (argc != 3 || argv[1][0] != '-' || argv[1][1] == '\0' || argv[1][2] != '\0') {
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    switch (argv[1][1]) {
    case 'm':
        resource = RLIMIT_AS;
        break;
    case 'c':
        resource = RLIMIT_CPU;
        break;
    case 'n':
        resource = RLIMIT_NOFILE;
        break;
    default:
        printf("ulimit: -%c: there is no such resource\n", argv[1][1]);
        return ULIBC_EXIT_FAILURE;
    }

    errno = 0;
    value = strtoull(argv[2], &end, 10);
    if (end == argv[2] || (end != NULL && *end != '\0') || errno == ERANGE) {
        printf("ulimit: %s: not a number\n", argv[2]);
        return ULIBC_EXIT_FAILURE;
    }

    limit.rlim_cur = (rlim_t)value;
    limit.rlim_max = (rlim_t)value;
    if (setrlimit(resource, &limit) != 0) {
        printf("ulimit: %llu: %s\n", value, strerror(errno));
        return ULIBC_EXIT_FAILURE;
    }

    printf("ulimit: %s is now %llu\n", argv[1], value);
    return ULIBC_EXIT_SUCCESS;
}
