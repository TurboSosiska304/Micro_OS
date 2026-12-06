/*
 * Micro OS — /bin/sh, a small shell that is a userland program.
 *
 * It is the 2.7 P3-L2 gate: a shell that lives in /bin as a MOX1 image,
 * runs in ring 3 like any other program, and gives a person a line to type
 * at. The kernel shell stays the shell of the machine; this one is a
 * program the kernel shell can start with `exec /bin/sh`.
 *
 * What it does:
 *   - prints "$ " and reads a line from stdin; EOF exits;
 *   - splits words by whitespace, with minimal single/double quote pairing
 *     (no backslash escaping, no $-expansion, no globbing — a quote ends at
 *     the matching quote or at end of line);
 *   - builtins: cd, exit, export NAME=VALUE, help;
 *   - external commands: search PATH (/bin:/bin/ports:/usr/bin default, or
 *     $PATH from the environment), fork() + execve(), parent waitpid();
 *     the status is printed only when it is not 0;
 *   - redirects: > file and < file via open+dup2;
 *   - ; separates commands on one line.
 *
 * What it does not do in this strip: pipes, &&, job control, command
 * substitution, here-docs, backslash escaping, globbing. A line is one
 * simple command.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define SH_LINE_MAX 512
#define SH_ARGS_MAX 64
#define SH_PATH_MAX 256

static unsigned long sh_cpl(void)
{
    unsigned short cs;

    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    return (unsigned long)(cs & 3u);
}

static void sh_prompt(void)
{
    const char prompt[] = "$ ";
    (void)write(STDOUT_FILENO, prompt, sizeof(prompt) - 1);
}

/* Read one line from fd 0 into buf[0..cap-1], NUL-terminated. Returns the
 * number of bytes before NUL, or -1 on EOF/error with no data read. */
static int sh_readline(char *buf, int cap)
{
    int len = 0;

    if (cap <= 0) {
        return -1;
    }

    while (len < cap - 1) {
        char c;
        ssize_t got = read(STDIN_FILENO, &c, 1);

        if (got <= 0) {
            if (len == 0) {
                return -1;
            }
            break;
        }
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            break;
        }
        buf[len++] = c;
    }

    buf[len] = '\0';
    return len;
}

/* Consume one redirection. op is '>' or '<', p points after the operator.
 * Sets *in_path / *out_path and returns the position after the target. */
static char *sh_consume_redir(char op, char *p, char **in_path, char **out_path)
{
    char *target;
    char quote = 0;

    while (*p == ' ' || *p == '\t') {
        p++;
    }
    target = p;
    if (*p == '"' || *p == '\'') {
        quote = *p++;
        target = p;
        while (*p != '\0' && *p != quote) {
            p++;
        }
        if (*p == quote) {
            *p++ = '\0';
        }
    } else {
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '>' && *p != '<') {
            p++;
        }
        if (*p != '\0' && *p != '>' && *p != '<') {
            *p++ = '\0';
        }
        /* if *p is '>' or '<', leave it for the outer loop */
    }
    if (op == '<') {
        *in_path = target;
    } else {
        *out_path = target;
    }
    return p;
}

/* Parse a line into argv words in-place. Supports single and double quotes
 * with no backslash escaping. Returns argc. Sets *in_path / *out_path to
 * redirection targets (or NULL) and removes them from argv. */
static int sh_parse(char *line, char **argv, int max_args, char **in_path, char **out_path)
{
    int argc = 0;
    char *p = line;

    *in_path = NULL;
    *out_path = NULL;

    while (*p != '\0') {
        char *start;
        char quote = 0;

        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        /* Redirection tokens: >file, > file, <file, < file. */
        if (*p == '>' || *p == '<') {
            char op = *p++;
            p = sh_consume_redir(op, p, in_path, out_path);
            continue;
        }

        if (argc >= max_args - 1) {
            break;
        }

        start = p;
        while (*p != '\0') {
            if (quote != 0) {
                if (*p == quote) {
                    char *src = p + 1;
                    char *dst = p;
                    while (*src != '\0') {
                        *dst++ = *src++;
                    }
                    *dst = '\0';
                    quote = 0;
                    continue;
                }
                p++;
            } else if (*p == '"' || *p == '\'') {
                quote = *p;
                {
                    char *src = p + 1;
                    char *dst = p;
                    while (*src != '\0') {
                        *dst++ = *src++;
                    }
                    *dst = '\0';
                }
                continue;
            } else if (*p == ' ' || *p == '\t' || *p == '>' || *p == '<') {
                break;
            } else {
                p++;
            }
        }

        if (*p == '>' || *p == '<') {
            char op = *p;
            *p = '\0';
            argv[argc++] = start;
            p = sh_consume_redir(op, p + 1, in_path, out_path);
            continue;
        }
        if (*p == ' ' || *p == '\t') {
            *p++ = '\0';
        }
        argv[argc++] = start;
    }

    argv[argc] = NULL;
    return argc;
}

static int sh_builtin_cd(int argc, char **argv)
{
    const char *dir = "/";

    if (argc > 1 && argv[1] != NULL && argv[1][0] != '\0') {
        dir = argv[1];
    } else {
        const char *home = getenv("HOME");
        if (home != NULL && home[0] != '\0') {
            dir = home;
        }
    }

    if (chdir(dir) != 0) {
        fprintf(stderr, "cd: %s: %s\n", dir, strerror(errno));
        return 1;
    }

    return 0;
}

static int sh_builtin_export(int argc, char **argv)
{
    int i;

    if (argc < 2) {
        extern char **environ;
        char **e = environ;

        while (e != NULL && *e != NULL) {
            puts(*e);
            e++;
        }
        return 0;
    }

    for (i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');

        if (eq == NULL) {
            fprintf(stderr, "export: %s: not NAME=VALUE\n", argv[i]);
            return 1;
        }
        *eq = '\0';
        if (setenv(argv[i], eq + 1, 1) != 0) {
            *eq = '=';
            fprintf(stderr, "export: %s: %s\n", argv[i], strerror(errno));
            return 1;
        }
        *eq = '=';
    }

    return 0;
}

static void sh_builtin_help(void)
{
    puts("builtins: cd [dir], exit [n], export NAME=VALUE, help");
    puts("redirects: < file, > file (space optional)");
    puts("no pipes, no && in this strip");
}

static int sh_resolve(const char *cmd, char *out, size_t cap)
{
    const char *path;
    const char *p;
    bool seen_denied = false;

    if (cmd == NULL || cmd[0] == '\0') {
        return -1;
    }
    if (strchr(cmd, '/') != NULL) {
        if (strlen(cmd) >= cap) {
            return -1;
        }
        strcpy(out, cmd);
        return 0;
    }

    path = getenv("PATH");
    if (path == NULL || path[0] == '\0') {
        path = "/bin:/bin/ports:/usr/bin";
    }

    p = path;
    while (*p != '\0') {
        char dir[SH_PATH_MAX];
        size_t dlen = 0;

        while (*p != '\0' && *p != ':') {
            if (dlen + 1 < sizeof(dir)) {
                dir[dlen++] = *p;
            }
            p++;
        }
        dir[dlen] = '\0';
        if (*p == ':') {
            p++;
        }
        if (dlen == 0) {
            strcpy(dir, ".");
            dlen = 1;
        }

        if (dlen + 1 + strlen(cmd) + 1 <= cap) {
            size_t n = 0;

            memcpy(out, dir, dlen);
            n = dlen;
            if (n == 0 || out[n - 1] != '/') {
                out[n++] = '/';
            }
            strcpy(out + n, cmd);
            if (access(out, X_OK) == 0) {
                return 0;
            }
            if (errno == EACCES) {
                seen_denied = true;
            }
        }
    }

    return seen_denied ? -2 : -1;
}

static int sh_apply_redir(const char *in_path, const char *out_path)
{
    if (in_path != NULL) {
        int fd = open(in_path, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "sh: %s: %s\n", in_path, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDIN_FILENO) < 0) {
            fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
            close(fd);
            return -1;
        }
        if (fd != STDIN_FILENO) {
            close(fd);
        }
    }

    if (out_path != NULL) {
        int fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            fprintf(stderr, "sh: %s: %s\n", out_path, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDOUT_FILENO) < 0) {
            fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
            close(fd);
            return -1;
        }
        if (fd != STDOUT_FILENO) {
            close(fd);
        }
    }

    return 0;
}

static int sh_builtin_exec(int argc, char **argv, const char *in_path, const char *out_path)
{
    char path[SH_PATH_MAX];
    int saved_in = -1;
    int saved_out = -1;
    int rc;

    if (argc < 2) {
        return 0;
    }

    if (in_path != NULL) {
        saved_in = 9;
        if (dup2(STDIN_FILENO, saved_in) < 0) {
            saved_in = -1;
        }
    }
    if (out_path != NULL) {
        saved_out = 10;
        if (dup2(STDOUT_FILENO, saved_out) < 0) {
            saved_out = -1;
        }
    }

    if (sh_apply_redir(in_path, out_path) != 0) {
        if (saved_in >= 0) {
            (void)dup2(saved_in, STDIN_FILENO);
            close(saved_in);
        }
        if (saved_out >= 0) {
            (void)dup2(saved_out, STDOUT_FILENO);
            close(saved_out);
        }
        return 1;
    }

    {
        int resolve_rc = sh_resolve(argv[1], path, sizeof(path));

        if (resolve_rc != 0) {
            if (saved_in >= 0) {
                (void)dup2(saved_in, STDIN_FILENO);
                close(saved_in);
            }
            if (saved_out >= 0) {
                (void)dup2(saved_out, STDOUT_FILENO);
                close(saved_out);
            }
            if (resolve_rc == -2) {
                fprintf(stderr, "sh: exec: %s: Permission denied\n", argv[1]);
                fprintf(stderr, "sh: exit 126\n");
                return 126;
            }
            fprintf(stderr, "sh: exec: %s: not found\n", argv[1]);
            fprintf(stderr, "sh: exit 127\n");
            return 127;
        }
    }

    execve(path, &argv[1], environ);

    if (errno == ENOENT) {
        fprintf(stderr, "sh: exec: %s: not found\n", argv[1]);
        fprintf(stderr, "sh: exit 127\n");
        rc = 127;
    } else {
        rc = 126;
        fprintf(stderr, "sh: exec: %s: %s\n", argv[1], strerror(errno));
    }

    if (saved_in >= 0) {
        (void)dup2(saved_in, STDIN_FILENO);
        close(saved_in);
    }
    if (saved_out >= 0) {
        (void)dup2(saved_out, STDOUT_FILENO);
        close(saved_out);
    }

    return rc;
}

/* Close every inherited descriptor above stderr so a child does not keep a
 * pipe end or a file the shell (or another stage) still needs. This is the
 * userland version of the "close 3..N" the kernel shell does in a stage. */
static void sh_close_from(int first)
{
    int fd;

    for (fd = first; fd < 64; fd++) {
        close(fd);
    }
}

static int sh_run_builtin(char **av, int ac, const char *in_path, const char *out_path)
{
    if (strcmp(av[0], "cd") == 0) {
        return sh_builtin_cd(ac, av);
    }
    if (strcmp(av[0], "export") == 0) {
        return sh_builtin_export(ac, av);
    }
    if (strcmp(av[0], "help") == 0) {
        sh_builtin_help();
        return 0;
    }
    if (strcmp(av[0], "exec") == 0) {
        return sh_builtin_exec(ac, av, in_path, out_path);
    }
    return -1;
}

static int sh_is_builtin(const char *name)
{
    return strcmp(name, "cd") == 0 || strcmp(name, "exit") == 0 || strcmp(name, "export") == 0 ||
           strcmp(name, "help") == 0 || strcmp(name, "exec") == 0;
}

/* Run one simple command (no '|'). Builtins run in the parent unless
 * in_child is set (a pipeline stage). Returns the exit status. */
static int sh_run_one(char *seg, int in_child)
{
    char *av[SH_ARGS_MAX];
    char *in_path = NULL;
    char *out_path = NULL;
    int ac;
    int status;

    ac = sh_parse(seg, av, SH_ARGS_MAX, &in_path, &out_path);
    if (ac == 0) {
        return 0;
    }

    if (strcmp(av[0], "exit") == 0) {
        int code = 0;
        if (ac > 1) {
            code = atoi(av[1]);
        }
        if (in_child) {
            _exit(code);
        }
        exit(code);
    }

    if (!in_child && sh_is_builtin(av[0])) {
        if (strcmp(av[0], "exec") == 0) {
            return sh_builtin_exec(ac, av, in_path, out_path);
        }
        /* cd/export/help: apply no redirections in parent; keep it simple and
         * compatible with the previous behaviour. */
        return sh_run_builtin(av, ac, in_path, out_path);
    }

    if (in_child) {
        /* In a pipeline child the pipe ends are already on 0/1 and all other
         * inherited fds are closed; apply only explicit redirections. */
        if (sh_apply_redir(in_path, out_path) != 0) {
            _exit(1);
        }
        if (sh_is_builtin(av[0])) {
            _exit(sh_run_builtin(av, ac, in_path, out_path));
        }
        /* External command. */
        {
            static char path[SH_PATH_MAX];
            static char *kav[SH_ARGS_MAX + 2];
            static char **run_argv;
            int rc = sh_resolve(av[0], path, sizeof(path));

            run_argv = av;
            if (rc == -2) {
                fprintf(stderr, "sh: %s: Permission denied\n", av[0]);
                _exit(126);
            }
            if (rc != 0) {
                int i;
                int n = 0;
                while (av[n] != NULL && n < SH_ARGS_MAX) {
                    n++;
                }
                kav[0] = (char *)"kcmd";
                for (i = 0; i < n; i++) {
                    kav[i + 1] = av[i];
                }
                kav[n + 1] = NULL;
                if (sh_resolve("kcmd", path, sizeof(path)) == 0) {
                    run_argv = kav;
                } else {
                    fprintf(stderr, "sh: %s: not found\n", av[0]);
                    _exit(127);
                }
            }
            execve(path, run_argv, environ);
            if (errno == ENOENT) {
                fprintf(stderr, "sh: %s: not found\n", run_argv[0]);
                _exit(127);
            }
            fprintf(stderr, "sh: %s: %s\n", path, strerror(errno));
            _exit(126);
        }
    }

    /* Single external command in the parent: fork, apply redirs, exec. */
    {
        static char path[SH_PATH_MAX];
        static char *kav[SH_ARGS_MAX + 2];
        static char **run_argv;
        pid_t pid;
        int rc;

        run_argv = av;
        rc = sh_resolve(av[0], path, sizeof(path));

        if (rc == -2) {
            fprintf(stderr, "sh: %s: Permission denied\n", av[0]);
            fprintf(stderr, "sh: exit 126\n");
            return 126;
        }
        if (rc != 0) {
            int i;
            int n = 0;
            while (av[n] != NULL && n < SH_ARGS_MAX) {
                n++;
            }
            kav[0] = (char *)"kcmd";
            for (i = 0; i < n; i++) {
                kav[i + 1] = av[i];
            }
            kav[n + 1] = NULL;
            if (sh_resolve("kcmd", path, sizeof(path)) == 0) {
                run_argv = kav;
            } else {
                fprintf(stderr, "sh: %s: not found\n", av[0]);
                fprintf(stderr, "sh: exit 127\n");
                return 127;
            }
        }

        pid = fork();
        if (pid < 0) {
            fprintf(stderr, "sh: fork: %s\n", strerror(errno));
            return 1;
        }

        if (pid == 0) {
            if (sh_apply_redir(in_path, out_path) != 0) {
                _exit(1);
            }
            execve(path, run_argv, environ);
            if (errno == ENOENT) {
                fprintf(stderr, "sh: %s: not found\n", run_argv[0]);
                _exit(127);
            }
            fprintf(stderr, "sh: %s: %s\n", path, strerror(errno));
            _exit(126);
        }

        status = 0;
        if (waitpid(pid, &status, 0) < 0) {
            if (errno == ECHILD) {
                return 0;
            }
            fprintf(stderr, "sh: waitpid: %s\n", strerror(errno));
            return 1;
        }

        if (WIFEXITED(status)) {
            int code = WEXITSTATUS(status);
            if (code != 0) {
                fprintf(stderr, "sh: exit %d\n", code);
            }
            return code;
        }
        if (WIFSIGNALED(status)) {
            fprintf(stderr, "sh: signal %d\n", WTERMSIG(status));
            return 128 + WTERMSIG(status);
        }

        return status;
    }
}

static int sh_split_pipes(char *seg, char **stages, int max_stages)
{
    int count = 0;
    char *p = seg;
    char *start = seg;
    char quote = 0;

    while (*p != '\0') {
        if (quote != 0) {
            if (*p == quote) {
                quote = 0;
            }
            p++;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            quote = *p++;
            continue;
        }
        if (*p == '|') {
            if (p[1] == '|') {
                p += 2;
                continue;
            }
            if (count >= max_stages - 1) {
                return -1;
            }
            *p = '\0';
            stages[count++] = start;
            start = p + 1;
            p++;
            continue;
        }
        p++;
    }

    if (count >= max_stages) {
        return -1;
    }

    stages[count++] = start;
    return count;
}

static int sh_run_pipeline(char *seg)
{
    char *stages[SH_ARGS_MAX];
    pid_t pids[SH_ARGS_MAX];
    volatile int n;
    int i;
    volatile int in_fd = -1;
    volatile int started = 0;
    int last_status = 0;

    n = sh_split_pipes(seg, stages, SH_ARGS_MAX);
    if (n < 0) {
        fprintf(stderr, "sh: too many pipeline stages\n");
        return 1;
    }
    if (n == 1) {
        return sh_run_one(stages[0], 0);
    }

    for (i = 0; i < n; i++) {
        int pipefd[2] = {-1, -1};
        pid_t pid;

        if (i + 1 < n) {
            if (pipe(pipefd) != 0) {
                fprintf(stderr, "sh: pipe: %s\n", strerror(errno));
                if (in_fd >= 0) {
                    close(in_fd);
                    in_fd = -1;
                }
                break;
            }
        }

        pid = fork();
        if (pid < 0) {
            fprintf(stderr, "sh: fork: %s\n", strerror(errno));
            if (in_fd >= 0) {
                close(in_fd);
                in_fd = -1;
            }
            if (pipefd[0] >= 0) {
                close(pipefd[0]);
            }
            if (pipefd[1] >= 0) {
                close(pipefd[1]);
            }
            break;
        }

        if (pid == 0) {
            if (in_fd >= 0 && in_fd != STDIN_FILENO) {
                if (dup2(in_fd, STDIN_FILENO) < 0) {
                    _exit(1);
                }
                close(in_fd);
                in_fd = -1;
            }
            if (pipefd[1] >= 0 && pipefd[1] != STDOUT_FILENO) {
                if (dup2(pipefd[1], STDOUT_FILENO) < 0) {
                    _exit(1);
                }
                close(pipefd[1]);
                pipefd[1] = -1;
            }

            /* Close every other inherited fd (including the other pipe ends)
             * so no write end stays open in a reader and hangs it. */
            if (pipefd[0] > STDERR_FILENO) {
                close(pipefd[0]);
            }
            sh_close_from(3);

            _exit(sh_run_one(stages[i], 1));
        }

        pids[started++] = pid;

        /* The parent keeps no copy of the pipe ends it handed to the child. */
        if (in_fd >= 0) {
            close(in_fd);
            in_fd = -1;
        }
        if (pipefd[1] >= 0) {
            close(pipefd[1]);
        }
        in_fd = pipefd[0]; /* read end for the next stage, or -1 */
    }

    if (in_fd >= 0) {
        close(in_fd);
    }

    for (i = 0; i < started; i++) {
        int st = 0;
        if (waitpid(pids[i], &st, 0) < 0) {
            if (errno == ECHILD) {
                st = 0;
            } else {
                st = 1;
            }
        }
        if (i == started - 1) {
            if (WIFEXITED(st)) {
                last_status = WEXITSTATUS(st);
            } else if (WIFSIGNALED(st)) {
                last_status = 128 + WTERMSIG(st);
            } else {
                last_status = st;
            }
        }
    }

    return last_status;
}

static void sh_run_segment(char *seg)
{
    (void)sh_run_pipeline(seg);
}

static void sh_run_line(char *line)
{
    char *p = line;
    char *seg = line;
    char quote = 0;

    while (*p != '\0') {
        if (quote != 0) {
            if (*p == quote) {
                quote = 0;
            }
            p++;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            quote = *p++;
            continue;
        }
        if (*p == ';') {
            *p = '\0';
            sh_run_segment(seg);
            seg = p + 1;
            p++;
            continue;
        }
        p++;
    }

    sh_run_segment(seg);
}

int main(int argc, char **argv, char **envp)
{
    char line[SH_LINE_MAX];

    if (envp != NULL) {
        environ = envp;
    }

    if (argc >= 3 && argv != NULL && argv[1] != NULL && strcmp(argv[1], "-c") == 0 &&
        argv[2] != NULL) {
        strncpy(line, argv[2], sizeof(line) - 1);
        line[sizeof(line) - 1] = '\0';
        sh_run_line(line);
        return 0;
    }

    (void)argc;
    (void)argv;

    printf("SH: cpl %lu\n", sh_cpl());
    fflush(stdout);

    for (;;) {
        sh_prompt();
        if (sh_readline(line, (int)sizeof(line)) < 0) {
            write(STDOUT_FILENO, "\n", 1);
            break;
        }
        sh_run_line(line);
    }

    return 0;
}
