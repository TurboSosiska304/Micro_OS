/*
 * Micro OS — the moment of a file.
 *
 * The timestamps of a record are written by the filesystem and not set by a
 * call: this system has no syscall for utime/utimes, so the wrapper returns
 * ENOSYS. The port of a program that tries to restore a time reads the error
 * and carries on with the content of the file, which is the honest answer.
 */
#ifndef MICRO_OS_LIBC_USER_UTIME_H
#define MICRO_OS_LIBC_USER_UTIME_H

#include "ulibc.h"

#ifndef MICRO_OS_LIBC_USER_TIME_T_DEFINED
#define MICRO_OS_LIBC_USER_TIME_T_DEFINED
typedef long time_t;
#endif

struct utimbuf {
    time_t actime;
    time_t modtime;
};

int utime(const char *path, const struct utimbuf *times);

#endif /* MICRO_OS_LIBC_USER_UTIME_H */
