/*
 * Micro OS — the streams and the formatter of a program.
 *
 * A stream is a descriptor and a little state; between the caller and the
 * descriptor there is a block of the arena of the program, and `setvbuf`
 * decides its size and its mode. The block is what makes a line reader one
 * call of the kernel per block and not one per byte. `printf` and `puts` are
 * the console (descriptor 1); `fopen` and the `f*` functions are the files
 * of the VFS.
 *
 * The formatter is the one of `printf`: a conversion this header does not
 * name is not in it, and the sentence a program prints is the sentence of the
 * system. `fprintf` and `vfprintf` format into a block of the stream and give
 * it to the stream, so a line of any length leaves in one piece.
 */
#ifndef MICRO_OS_LIBC_USER_STDIO_H
#define MICRO_OS_LIBC_USER_STDIO_H

#include "ulibc.h"

#ifndef MICRO_OS_LIBC_USER_TYPES_DEFINED
#define MICRO_OS_LIBC_USER_TYPES_DEFINED
typedef long ssize_t;
typedef long off_t;
typedef long long off64_t;
#endif

#ifndef EOF
#define EOF (-1)
#endif

/*
 * The size of the buffer a source of the C library asks for on its stack.
 * The block of a stream is a setting of its own (`setvbuf`, 4 KiB by
 * default); this number is the one a portable source writes into `char
 * buff[BUFSIZ]`, and a stack of a program is 64 KiB, so it stays small.
 */
#ifndef BUFSIZ
#define BUFSIZ 512
#endif

/*
 * The modes of `setvbuf`: the block is given to the kernel when it is full
 * (`_IOFBF`), when a newline is in it (`_IOLBF`), or never - every call of
 * the library reaches the descriptor (`_IONBF`).
 */
#ifndef _IOFBF
#define _IOFBF 0
#endif
#ifndef _IOLBF
#define _IOLBF 1
#endif
#ifndef _IONBF
#define _IONBF 2
#endif

/* The longest name of a file, as the C library names it: the shell of SQLite
 * builds a name on the stack with this bound, and a path of this system is
 * 128 bytes, the number the VFS takes. */
#ifndef FILENAME_MAX
#define FILENAME_MAX 128
#endif

/* The buffering of a stream. The streams of this library have no buffer, so
 * `setvbuf` accepts the request and does nothing; the names are here because
 * a portable source writes them. */
#ifndef _IOFBF
#define _IOFBF 0
#endif
#ifndef _IOLBF
#define _IOLBF 1
#endif
#ifndef _IONBF
#define _IONBF 2
#endif

/*
 * zlib's zconf.h defines the three numbers when the platform does not, and
 * it may have been read before this header: a second definition of the same
 * number is a warning that this build treats as an error.
 */
#ifndef SEEK_SET
#define SEEK_SET ULIBC_SEEK_SET
#endif
#ifndef SEEK_CUR
#define SEEK_CUR ULIBC_SEEK_CUR
#endif
#ifndef SEEK_END
#define SEEK_END ULIBC_SEEK_END
#endif

int sprintf(char *buffer, const char *format, ...);
int sscanf(const char *text, const char *format, ...);
int vsscanf(const char *text, const char *format, va_list args);
/*
 * The reader of a format over a stream: the same conversions as `sscanf`,
 * the end of the file answered as `EOF` when it comes before any conversion,
 * and the answer of the number of the conversions that stored a value. The
 * streams of a program carry the block of `src/file.c`, so a caller of these
 * names links that file.
 */
int scanf(const char *format, ...);
int vscanf(const char *format, va_list args);
int fscanf(FILE *stream, const char *format, ...);
int vfscanf(FILE *stream, const char *format, va_list args);
int setvbuf(FILE *stream, char *buffer, int mode, size_t size);

/*
 * The stream of a command. A program of this system can make a pipe, fork a
 * child and put the child's image over the program of `/bin` it names, so
 * `popen` is the five calls of `src/command.c` and the stream is the end of
 * the pipe. There is no `/bin/sh` behind it: the command is split into its
 * words by `src/words.c` (the quoting of the shell, no `|`, `>` or `;`) and
 * the first word is the program - at most eight words of 512 bytes, which is
 * what one `execve` of the ABI carries. `pclose` closes the stream, waits for
 * the child and answers the status of the command.
 */
FILE *popen(const char *command, const char *mode);
int pclose(FILE *stream);
/*
 * The name of an object of the volume moved: the two paths are resolved
 * against the directory of the program, and a rename replaces the file at
 * the destination (ADR 0024). POSIX declares it here, beside the streams.
 */
int rename(const char *from, const char *to);
int fprintf(FILE *stream, const char *format, ...);
int vfprintf(FILE *stream, const char *format, va_list args);
int vprintf(const char *format, va_list args);
int fputs(const char *s, FILE *stream);
int puts(const char *s);
int putchar(int byte);
int getchar(void);
void perror(const char *text);

int fileno(FILE *stream);
FILE *fdopen(int fd, const char *mode);
FILE *fmemopen(void *buffer, size_t size, const char *mode);

/*
 * A string of the format in a block of the arena: `asprintf` is the formatter
 * and the allocator of `src/asprintf.c`, the answer is the length of the text
 * or -1 with `ENOMEM`, and the caller frees the block. `file` names it for the
 * sentence of a type it builds on the way.
 */
int asprintf(char **out, const char *format, ...);
int vasprintf(char **out, const char *format, va_list args);

int getc(FILE *stream);
int ungetc(int byte, FILE *stream);
ssize_t getline(char **line, size_t *capacity, FILE *stream);
ssize_t getdelim(char **line, size_t *capacity, int delimiter, FILE *stream);

#define putc(byte, stream) fputc((byte), (stream))

#endif /* MICRO_OS_LIBC_USER_STDIO_H */
