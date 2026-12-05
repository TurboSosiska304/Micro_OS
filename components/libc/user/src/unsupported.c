/*
 * Micro OS — the calls of a Unix-like system that this one does not have.
 *
 * The names are here because a portable source compiles against them (the
 * shell of SQLite is one) and a link of the image has to resolve every one.
 * Each answers `ENOSYS` and changes nothing: a symbolic link is not an object
 * of MicroFS, the timestamps of a record are written by the filesystem and
 * not set by a call, and the stream of a command has no pipe to build. The
 * caller's own fallback is the honest one - SQLite's archive code refuses the
 * clone - and the debt is a row in docs/debts.md, not a fake success.
 */
#include "ulibc.h"
#include "ulibc_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/time.h>
#include <unistd.h>
#include <utime.h>
#include <sys/stat.h>
#include <time.h>

int symlink(const char *target, const char *path)
{
    (void)target;
    (void)path;

    errno = ENOSYS;
    return -1;
}

int utimes(const char *path, const struct timeval times[2])
{
    (void)path;
    (void)times;

    errno = ENOSYS;
    return -1;
}

int utime(const char *path, const struct utimbuf *times)
{
    const char *resolved = __ulibc_path(path);
    struct ksys_times tv;

    if (resolved == NULL) {
        return -1;
    }

    if (times == NULL) {
        return (int)__ulibc_result(
            __ulibc_syscall6(KSYS_UTIME, (long)(unsigned long)resolved, 0, 0, 0, 0, 0));
    }

    tv.atime = (k_u64_t)(long)times->actime;
    tv.mtime = (k_u64_t)(long)times->modtime;
    return (int)__ulibc_result(__ulibc_syscall6(KSYS_UTIME, (long)(unsigned long)resolved,
                                                (long)(unsigned long)&tv, 0, 0, 0, 0));
}

int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags)
{
    (void)dirfd;
    (void)flags;

    if (path == NULL) {
        errno = EINVAL;
        return -1;
    }

    if (times == NULL) {
        return utime(path, NULL);
    }

    {
        struct utimbuf ut;
        ut.actime = (time_t)times[0].tv_sec;
        ut.modtime = (time_t)times[1].tv_sec;
        if (times[0].tv_nsec == UTIME_NOW) {
            ut.actime = time(NULL);
        }
        if (times[1].tv_nsec == UTIME_NOW) {
            ut.modtime = time(NULL);
        }
        if (times[0].tv_nsec == UTIME_OMIT || times[1].tv_nsec == UTIME_OMIT) {
            struct stat st;
            if (stat(path, &st) == 0) {
                if (times[0].tv_nsec == UTIME_OMIT) {
                    ut.actime = st.st_atime;
                }
                if (times[1].tv_nsec == UTIME_OMIT) {
                    ut.modtime = st.st_mtime;
                }
            }
        }
        return utime(path, &ut);
    }
}

int futimens(int fd, const struct timespec times[2])
{
    struct ksys_times tv;

    if (times == NULL) {
        return (int)__ulibc_result(__ulibc_syscall6(KSYS_FUTIMENS, fd, 0, 0, 0, 0, 0));
    }

    tv.atime = (k_u64_t)(long)times[0].tv_sec;
    tv.mtime = (k_u64_t)(long)times[1].tv_sec;
    if (times[0].tv_nsec == UTIME_NOW || times[1].tv_nsec == UTIME_NOW) {
        k_u64_t now = (k_u64_t)time(NULL);
        if (times[0].tv_nsec == UTIME_NOW) {
            tv.atime = now;
        }
        if (times[1].tv_nsec == UTIME_NOW) {
            tv.mtime = now;
        }
    }
    if (times[0].tv_nsec == UTIME_OMIT || times[1].tv_nsec == UTIME_OMIT) {
        struct stat st;
        if (fstat(fd, &st) == 0) {
            if (times[0].tv_nsec == UTIME_OMIT) {
                tv.atime = (k_u64_t)st.st_atime;
            }
            if (times[1].tv_nsec == UTIME_OMIT) {
                tv.mtime = (k_u64_t)st.st_mtime;
            }
        }
    }

    return (int)__ulibc_result(
        __ulibc_syscall6(KSYS_FUTIMENS, fd, (long)(unsigned long)&tv, 0, 0, 0, 0));
}

/*
 * There is no name of a machine in the ABI: the host name of `/etc` belongs
 * to the settings of the platform (`components/config`), not to a call of a
 * program. The shell of SQLite falls back to its own word for the prompt.
 */
int gethostname(char *name, size_t size)
{
    (void)name;
    (void)size;

    errno = ENOSYS;
    return -1;
}
