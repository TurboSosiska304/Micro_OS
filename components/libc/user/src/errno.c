/*
 * Micro OS — the error number of a program and its sentence.
 *
 * The calls answer a negative number and the wrappers of `src/syscall.c` keep
 * its magnitude here, which is the shape a portable library expects: it calls
 * `read` and then reads `errno` without a second call. A program is one
 * thread, so the number is a plain global and not a block per thread.
 */
#include "ulibc.h"

#include <errno.h>

static int g_errno_s;

int *__ulibc_errno(void)
{
    return &g_errno_s;
}

/*
 * The sentences of the codes the system has. A code this list does not know
 * is still named: the number is the fact the caller got, so the sentence
 * carries it instead of hiding it behind a word that could mean anything.
 *
 * `ESRCH` and `EEXIST` are one number in the ABI of this system (3, the way
 * kernel/errno.h names it), so there is one sentence for the two: a name that
 * exists is the answer a program meets (`mkdir`, `rename`, `file`) and a
 * signal sent to no task is the rare one, and it says its own sentence in the
 * shell.
 */
static char g_unknown_error_s[32];

static char *strerror_unknown(int code)
{
    char digits[12];
    char *out = g_unknown_error_s;
    const char *prefix = "unknown error ";
    unsigned int value;
    int at = 0;
    int i;

    while (*prefix != '\0') {
        *out++ = *prefix++;
    }

    if (code < 0) {
        *out++ = '-';
        value = (unsigned int)(-(long)code);
    } else {
        value = (unsigned int)code;
    }

    do {
        digits[at++] = (char)('0' + (int)(value % 10u));
        value /= 10u;
    } while (value != 0u && at < (int)sizeof(digits));

    for (i = at - 1; i >= 0; i--) {
        *out++ = digits[i];
    }

    *out = '\0';
    return g_unknown_error_s;
}

char *strerror(int code)
{
    switch (code) {
    case 0:
        return "no error";
    case EPERM:
        return "operation not permitted";
    case ENOENT:
        return "no such file or directory";
    case ESRCH:
        return "file exists";
    case EINTR:
        return "interrupted";
    case EIO:
        return "input/output error";
    case ENOEXEC:
        return "exec format error";
    case E2BIG:
        return "argument list too long";
    case EACCES:
        return "permission denied";
    case EBADF:
        return "bad file descriptor";
    case ECHILD:
        return "no child processes";
    case EAGAIN:
        return "try again";
    case ENOMEM:
        return "out of memory";
    case EFAULT:
        return "bad address";
    case EBUSY:
        return "resource busy";
    case ENOTDIR:
        return "not a directory";
    case EISDIR:
        return "is a directory";
    case EXDEV:
        return "cross-device link";
    case ENOTTY:
        return "not a terminal";
    case ERANGE:
        return "result too large";
    case EDOM:
        return "argument out of domain";
    case EINVAL:
        return "invalid argument";
    case EMFILE:
        return "too many open files";
    case ENOSPC:
        return "no space left";
    case ESPIPE:
        return "illegal seek";
    case EROFS:
        return "read-only file system";
    case EPIPE:
        return "broken pipe";
    case ENAMETOOLONG:
        return "name too long";
    case ENOSYS:
        return "not implemented";
    case ENOTEMPTY:
        return "directory not empty";
    case ENOTSUP:
        return "not supported";
    case ETIMEDOUT:
        return "timed out";
    default:
        return strerror_unknown(code);
    }
}
