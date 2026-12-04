/*
 * Micro OS — the configuration of Info-ZIP UnZip 6.0 for this system.
 *
 * Force-included into every source of the release (`-include`). It answers
 * the questions the unix port asks of a system that is not a Unix: no lchown/
 * fchown/fchmod/lchmod, no symbolic-link attributes, and the timestamps of a
 * file are not set by a call (utime returns ENOSYS; the extractor warns and
 * keeps the content, which is the honest answer and the debt is in
 * docs/debts.md). Nothing of the upstream source is edited; this is the port
 * layer.
 *
 * The release is built as the generic unix port with UNIX defined. Micro OS
 * has one user and a small VFS: the owner/group restore is best-effort and
 * the path-based chmod is the one the library has.
 */
#ifndef MICRO_OS_THIRD_PARTY_UNZIP_PORT_UNZIP_PORT_H
#define MICRO_OS_THIRD_PARTY_UNZIP_PORT_UNZIP_PORT_H

#ifndef UNIX
#define UNIX 1
#endif

#include <unistd.h>
#include <utime.h>
#include <time.h>

#ifndef HAVE_TERMIOS_H
#define HAVE_TERMIOS_H 1
#endif
#ifndef USE_POSIX_TERMIOS
#define USE_POSIX_TERMIOS 1
#endif

/* Use the system's struct utimbuf from <utime.h>. */
#ifndef GOT_UTIMBUF
#define GOT_UTIMBUF 1
#endif

/* The C library of this system has no timezone variable and no tzset(). The
 * machine keeps UTC; unzip's DOS-time conversion adds `timezone` seconds and
 * calls tzset() before reading it. */
extern long timezone;
#ifndef daylight
extern int daylight;
#endif
void tzset(void);

/* The library of this machine has no fchown/fchmod/lchown/lchmod: use the
 * path-based calls, which exist. */
#ifndef NO_FCHOWN
#define NO_FCHOWN 1
#endif
#ifndef NO_FCHMOD
#define NO_FCHMOD 1
#endif
#ifndef NO_LCHOWN
#define NO_LCHOWN 1
#endif
#ifndef NO_LCHMOD
#define NO_LCHMOD 1
#endif

/* No termios-based screen size query in this environment. */
#ifndef NO_TERMIOS_H
/* termios.h exists, but let unzip use its defaults; keep it simple. */
#endif

/* A small system: no large-file 64-bit dance beyond what the headers give. */
#ifndef NO_LARGE_FILE_SUPPORT
#define NO_LARGE_FILE_SUPPORT 1
#endif

/* SET_DIR_ATTRIB: let unix/unxcfg.h decide (it defines it when lchown/lchmod
 * are absent, which matches this system). */

/* Avoid the Unix uid/gid restore prompt path complexity; -X is rare here. */
#ifndef RESTORE_UIDGID
/* leave as upstream decides */
#endif

/* No NLS. */
#ifndef NLS
#define NLS 0
#endif

#endif /* MICRO_OS_THIRD_PARTY_UNZIP_PORT_UNZIP_PORT_H */
