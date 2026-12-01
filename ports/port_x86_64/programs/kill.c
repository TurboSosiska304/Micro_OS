/*
 * Micro OS — kill, send a signal to a task.
 *
 * The kernel supports SIGINT, SIGTERM, SIGPIPE, SIGCHLD, SIGCONT, SIGSTOP
 * and SIGTSTP. SIGKILL (-9) is not a signal this kernel implements; the
 * command reports that honestly instead of pretending.
 */
#include "ulibc.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(void)
{
    printf("usage: kill [-SIGNAL] PID\n");
    printf("  signals: TERM(15), INT(2), CONT(18), STOP(19), TSTP(20), PIPE(13), CHLD(17)\n");
}

static int parse_signal(const char *arg, int *out)
{
    const char *p = arg;
    char *end = NULL;
    long value;

    if (p[0] == '-') {
        p++;
    }

    if (strcmp(p, "9") == 0 || strcmp(p, "KILL") == 0 || strcmp(p, "SIGKILL") == 0) {
        *out = 9;
        return 0;
    }
    if (strcmp(p, "15") == 0 || strcmp(p, "TERM") == 0 || strcmp(p, "SIGTERM") == 0) {
        *out = SIGTERM;
        return 0;
    }
    if (strcmp(p, "2") == 0 || strcmp(p, "INT") == 0 || strcmp(p, "SIGINT") == 0) {
        *out = SIGINT;
        return 0;
    }
    if (strcmp(p, "18") == 0 || strcmp(p, "CONT") == 0 || strcmp(p, "SIGCONT") == 0) {
        *out = SIGCONT;
        return 0;
    }
    if (strcmp(p, "19") == 0 || strcmp(p, "STOP") == 0 || strcmp(p, "SIGSTOP") == 0) {
        *out = SIGSTOP;
        return 0;
    }
    if (strcmp(p, "20") == 0 || strcmp(p, "TSTP") == 0 || strcmp(p, "SIGTSTP") == 0) {
        *out = SIGTSTP;
        return 0;
    }
    if (strcmp(p, "13") == 0 || strcmp(p, "PIPE") == 0 || strcmp(p, "SIGPIPE") == 0) {
        *out = SIGPIPE;
        return 0;
    }
    if (strcmp(p, "17") == 0 || strcmp(p, "CHLD") == 0 || strcmp(p, "SIGCHLD") == 0) {
        *out = SIGCHLD;
        return 0;
    }

    value = strtol(p, &end, 10);
    if (end != p && *end == '\0' && value > 0) {
        *out = (int)value;
        return 0;
    }

    return -1;
}

static int parse_pid(const char *arg, pid_t *out)
{
    char *end = NULL;
    long value = strtol(arg, &end, 10);

    if (end == arg || *end != '\0' || value <= 0) {
        return -1;
    }

    *out = (pid_t)value;
    return 0;
}

int main(int argc, char *const argv[], char *const envp[])
{
    int sig = SIGTERM;
    pid_t pid = 0;
    int i;

    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    if (argc < 2) {
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            if (parse_signal(argv[i], &sig) != 0) {
                printf("kill: invalid signal: %s\n", argv[i]);
                return ULIBC_EXIT_FAILURE;
            }
        } else {
            if (pid != 0) {
                printf("kill: too many arguments\n");
                usage();
                return ULIBC_EXIT_FAILURE;
            }
            if (parse_pid(argv[i], &pid) != 0) {
                printf("kill: invalid pid: %s\n", argv[i]);
                return ULIBC_EXIT_FAILURE;
            }
        }
    }

    if (pid == 0) {
        printf("kill: missing pid\n");
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    if (sig == 9) {
        printf("kill: SIGKILL (9) is not supported by this kernel\n");
        return ULIBC_EXIT_FAILURE;
    }

    if (kill(pid, sig) != 0) {
        int err = errno;
        if (err == ESRCH) {
            printf("kill: (%d) - No such process\n", (int)pid);
        } else if (err == EPERM) {
            printf("kill: (%d) - Operation not permitted\n", (int)pid);
        } else if (err == EINVAL) {
            printf("kill: signal %d is not supported\n", sig);
        } else {
            printf("kill: (%d) - %s\n", (int)pid, strerror(err));
        }
        return ULIBC_EXIT_FAILURE;
    }

    return ULIBC_EXIT_SUCCESS;
}
