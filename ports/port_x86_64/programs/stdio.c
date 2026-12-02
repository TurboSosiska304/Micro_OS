/*
 * /bin/stdio - proof that the three standard streams survive exec and that
 * dup2 works from a user program, not only from the shell.
 *
 * Default mode: write a marker to fd 1, a marker to fd 2, then copy fd 0
 * to fd 1 until EOF.  The markers are distinct so a smoke test can tell
 * stdout from stderr after redirection.
 *
 * --to <file>   open file for write/create/trunc and dup2 it onto fd 1
 * --err <file>  open file for write/create/trunc and dup2 it onto fd 2
 * --dup <file>  open file, dup2 it onto fd 1, write the stdout marker
 *               there and exit - proof that dup2 works inside a program.
 *               Default file: /tmp/stdio.dup
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static const char OUT_MSG[] = "OUT:stdio1\n";
static const char ERR_MSG[] = "ERR:stdio2\n";
static const char DUP_MSG[] = "DUP:stdio1\n";

static int write_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        long rc = write(fd, buf, len);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        buf += (size_t)rc;
        len -= (size_t)rc;
    }
    return 0;
}

static void eputs2(const char *a, const char *b)
{
    if (a != NULL) {
        write(STDERR_FILENO, a, strlen(a));
    }
    if (b != NULL) {
        write(STDERR_FILENO, b, strlen(b));
    }
    write(STDERR_FILENO, "\n", 1);
}

static int open_redir(const char *path, int target_fd)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        eputs2("stdio: open: ", path);
        return -1;
    }
    if (dup2(fd, target_fd) < 0) {
        eputs2("stdio: dup2: ", path);
        close(fd);
        return -1;
    }
    if (fd != target_fd) {
        close(fd);
    }
    return 0;
}

static int do_echo(void)
{
    char buf[256];
    for (;;) {
        long got = read(STDIN_FILENO, buf, sizeof(buf));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            eputs2("stdio: read: ", strerror(errno));
            return 1;
        }
        if (got == 0) {
            break;
        }
        if (write_all(STDOUT_FILENO, buf, (size_t)got) != 0) {
            eputs2("stdio: write: ", strerror(errno));
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *to_path = NULL;
    const char *err_path = NULL;
    const char *dup_path = NULL;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--to") == 0 && i + 1 < argc) {
            to_path = argv[++i];
        } else if (strcmp(argv[i], "--err") == 0 && i + 1 < argc) {
            err_path = argv[++i];
        } else if (strcmp(argv[i], "--dup") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                dup_path = argv[++i];
            } else {
                dup_path = "/tmp/stdio.dup";
            }
        } else {
            eputs2("stdio: unknown arg: ", argv[i]);
            return 2;
        }
    }

    if (dup_path != NULL) {
        if (open_redir(dup_path, STDOUT_FILENO) != 0) {
            return 1;
        }
        if (write_all(STDOUT_FILENO, DUP_MSG, sizeof(DUP_MSG) - 1) != 0) {
            return 1;
        }
        return 0;
    }

    if (to_path != NULL && open_redir(to_path, STDOUT_FILENO) != 0) {
        return 1;
    }
    if (err_path != NULL && open_redir(err_path, STDERR_FILENO) != 0) {
        return 1;
    }

    if (write_all(STDOUT_FILENO, OUT_MSG, sizeof(OUT_MSG) - 1) != 0) {
        return 1;
    }
    if (write_all(STDERR_FILENO, ERR_MSG, sizeof(ERR_MSG) - 1) != 0) {
        return 1;
    }

    if (to_path == NULL && err_path == NULL) {
        return do_echo();
    }
    return 0;
}
