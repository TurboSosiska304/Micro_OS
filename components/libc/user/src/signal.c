/*
 * Micro OS — the signals a portable program asks for by name.
 *
 * The kernel ABI has `signal` and `kill` and nothing more: there is no mask of
 * signals, no sigaction, no queue. A program of somebody else (less, nano)
 * still asks for the POSIX shape of them, so the library answers with the
 * smallest honest thing: sigaction is mapped to signal() for a simple handler,
 * and the mask calls are no-ops because a handler here is never interrupted by
 * another handler of the same kind.
 */
#include <signal.h>

#include <errno.h>
#include <stddef.h>

#ifndef MICROOS_PORT_SIGACTION

int sigemptyset(sigset_t *set)
{
    if (set == NULL) {
        errno = EINVAL;
        return -1;
    }
    *set = 0;
    return 0;
}

int sigfillset(sigset_t *set)
{
    if (set == NULL) {
        errno = EINVAL;
        return -1;
    }
    *set = ~(sigset_t)0;
    return 0;
}

int sigaddset(sigset_t *set, int signum)
{
    if (set == NULL || signum <= 0 || signum >= 32) {
        errno = EINVAL;
        return -1;
    }
    *set |= (sigset_t)1u << signum;
    return 0;
}

int sigdelset(sigset_t *set, int signum)
{
    if (set == NULL || signum <= 0 || signum >= 32) {
        errno = EINVAL;
        return -1;
    }
    *set &= ~((sigset_t)1u << signum);
    return 0;
}

int sigismember(const sigset_t *set, int signum)
{
    if (set == NULL || signum <= 0 || signum >= 32) {
        errno = EINVAL;
        return -1;
    }
    return (*set & ((sigset_t)1u << signum)) != 0;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *oldset)
{
    (void)how;
    (void)set;
    if (oldset != NULL) {
        *oldset = 0;
    }
    return 0;
}

int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact)
{
    sighandler_t old;

    if (oldact != NULL) {
        oldact->sa_handler = SIG_DFL;
        oldact->sa_flags = 0;
        sigemptyset(&oldact->sa_mask);
    }
    if (act == NULL) {
        return 0;
    }
    old = signal(signum, act->sa_handler);
    if (old == SIG_ERR) {
        return -1;
    }
    if (oldact != NULL) {
        oldact->sa_handler = old;
    }
    return 0;
}

#endif /* MICROOS_PORT_SIGACTION */
