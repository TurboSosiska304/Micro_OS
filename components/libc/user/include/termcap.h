/*
 * Micro OS — the terminal capabilities of a small termcap.
 *
 * A real termcap reads /etc/termcap; this machine has one terminal and the
 * terminal speaks the escape sequences of an ANSI console, so the database is
 * a table in the code and the name in $TERM selects a row of it. The five
 * calls are the ones a portable pager (less) asks for: tgetent loads the row,
 * tgetstr and tgetnum and tgetflag read a capability out of it, tgoto builds
 * a cursor move and tputs writes a string with the padding a slow terminal
 * would need (this one needs none).
 */
#ifndef MICRO_OS_LIBC_USER_TERMCAP_H
#define MICRO_OS_LIBC_USER_TERMCAP_H

#ifndef TGETENT_OK
#define TGETENT_OK 1
#endif

int tgetent(char *bp, const char *name);
int tgetflag(const char *id);
int tgetnum(const char *id);
char *tgetstr(const char *id, char **area);
char *tgoto(const char *cm, int destcol, int destline);
int tputs(const char *str, int affcnt, int (*putc_fn)(int));

extern char PC;
extern short ospeed;

#endif /* MICRO_OS_LIBC_USER_TERMCAP_H */
