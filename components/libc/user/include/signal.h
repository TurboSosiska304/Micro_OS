/*
 * Micro OS — the signals of a program.
 *
 * The marks of the ABI (kernel/ksys.h) are the interrupt of the terminal, the
 * broken pipe, the end of the task and the end of a child. SIGSTOP, SIGTSTP
 * and SIGCONT are scheduler operations with the same POSIX numbers; they
 * cannot be caught. `signal` is the POSIX shape over the call of the kernel,
 * and `SIG_ERR` is `(void (*)(int))-1` as the standard says; the kernel answers
 * the old disposition with the same value, so the two are told apart by the
 * caller only when it asked for a handler and got an error.
 *
 * A program that installs a handler of `SIGINT` gets it when the console sends
 * the interrupt; the library of Lua uses the disposition to end a long loop.
 */
#ifndef MICRO_OS_LIBC_USER_SIGNAL_H
#define MICRO_OS_LIBC_USER_SIGNAL_H

#include "ulibc.h"
#include <sys/types.h>

#define SIGINT 2
#define SIGCONT 18
#define SIGSTOP 19
#define SIGTSTP 20
#define SIGPIPE 13
#define SIGTERM 15
#define SIGCHLD 17
/*
 * The resize of a terminal, which this system does not have: the number is
 * here so that a source that asks for it compiles, and `signal()` answers
 * `SIG_ERR` for it (ADR 0051, the last section). An editor that would redraw
 * itself on a resize is told about nothing.
 */
#define SIGWINCH 28

typedef void (*sighandler_t)(int);

/* The type of a flag a signal handler may write: an int is written whole on
 * this machine, and that is the promise the standard makes of it. */
typedef int sig_atomic_t;
#ifndef MICROOS_SIGACTION_DEFINED
typedef unsigned int sigset_t;
#endif

#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)1)
#define SIG_ERR ((sighandler_t) - 1)

#ifndef MICROOS_SIGACTION_DEFINED
#define MICROOS_SIGACTION_DEFINED 1
#define SIG_BLOCK 0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

#define SA_RESTART 0x10000000u
#define SA_NOCLDSTOP 1u

struct sigaction {
    sighandler_t sa_handler;
    sigset_t sa_mask;
    unsigned int sa_flags;
    void (*sa_restorer)(void);
};

int sigemptyset(sigset_t *set);
int sigfillset(sigset_t *set);
int sigaddset(sigset_t *set, int signum);
int sigdelset(sigset_t *set, int signum);
int sigismember(const sigset_t *set, int signum);
int sigprocmask(int how, const sigset_t *set, sigset_t *oldset);
int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact);
#endif

sighandler_t signal(int number, sighandler_t handler);
int raise(int number);
int kill(pid_t pid, int number);

#endif /* MICRO_OS_LIBC_USER_SIGNAL_H */
