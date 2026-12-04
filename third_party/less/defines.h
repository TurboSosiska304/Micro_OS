/* Micro OS port defines for less. */
#ifndef LESS_PORT_DEFINES_H
#define LESS_PORT_DEFINES_H

#define STDC_HEADERS 1
#define HAVE_UNISTD_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGS_H 1
#define HAVE_FCNTL_H 1
#define HAVE_ERRNO_H 1
#define HAVE_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_WAIT_H 1
#define HAVE_SYS_IOCTL_H 1
#define HAVE_LIMITS_H 1
#define HAVE_CTYPE_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDDEF_H 1
#define HAVE_SIGNAL_H 1
#define HAVE_TERMIOS_H 1
#define HAVE_TERMIOS_FUNCS 1
#define HAVE_POLL 1
#define HAVE_POLL_H 1
#define HAVE_SYS_POLL_H 1
#define HAVE_MEMCPY 1
#define HAVE_STRCHR 1
#define HAVE_STRERROR 1
#define HAVE_GETENV 1
#define HAVE_POPEN 1
#define HAVE_FILENO 1
#define HAVE_ISATTY 1
#define HAVE_TTYNAME 1
#define HAVE_SYSTEM 1
#define HAVE_USLEEP 1
#define HAVE_FCHMOD 0
#define HAVE_TIME_T 1
#define HAVE_OFF_T 1
#define HAVE_SIZE_T 1
#define HAVE_SSIZE_T 1
#define HAVE_PID_T 1
#define HAVE_UID_T 1
#define HAVE_GID_T 1
#define HAVE_SIGSET_T 1
#define HAVE_SIGEMPTYSET 1
#define HAVE_SIGPROCMASK 1
#define HAVE_POSIX_REGCOMP 1
#define RETSIGTYPE void
#define TIME_WITH_SYS_TIME 1
#define HAVE_LSTAT 1
#define HAVE_FSTAT 1
#define HAVE_STRDUP 1
#define HAVE_STRCASECMP 1
#define HAVE_SNPRINTF 1
#define HAVE_VSNPRINTF 1
#define HAVE_LOCALE 0
#define HAVE_STRSTR 1
#define PATHNAME_SEP "/"
#define LONGLOOP 2000000
#define DEF_LESSKEYINFILE ".lesskey"
#define LESSHISTFILE ".lesshst"
#define DEF_METACHARS "; *?\t\n'\"()<>[]|&^`#\\$%=~{},"
#define DEF_METAESCAPE "\\"
#define HAVE_LESSKEYSRC 1
#define CMD_HISTORY 1
#define HILITE_SEARCH 1
#define EDITOR 1
#define GLOB 1
#define PIPEC 1
#define SHELL_ESCAPE 1
#define TAB_COMPLETE_FILENAME 1
#define HAVE_TERMCAP_H 1

#define CMDBUF_SIZE	2048
#define UNGOT_SIZE	200
#define LINEBUF_SIZE	1024
#define OUTBUF_SIZE	1024
#define PROMPT_SIZE	2048
#define TERMBUF_SIZE	2048
#define TERMSBUF_SIZE	1024
#define TAGLINE_SIZE	1024
#define TABSTOP_MAX	128

/* The editor. */
#define EDIT_PGM "edit"

#endif
