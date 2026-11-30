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
 *   - splits words by whitespace, with single/double quotes and backslash
 *     escaping outside quotes;
 *   - expands $NAME, ${NAME}, $? and $$ outside single quotes;
 *   - leading NAME=value words assign to the shell environment and are
 *     exported to children;
 *   - builtins: cd, exit, export NAME=VALUE, help;
 *   - external commands: search PATH (/bin:/bin/ports:/usr/bin default, or
 *     $PATH from the environment), fork() + execve(), parent waitpid();
 *     the status is printed only when it is not 0;
 *   - redirects: < file, > file, >> file, 2> file, 2>> file via open+dup2;
 *   - sequences: ;, &&, || with left-to-right status;
 *   - pipelines: cmd1 | cmd2 | cmd3, status of the last stage;
 *   - background: cmd &, prints [job] <pid>, no wait;
 *   - # comments and empty lines.
 *
 * What it does not do in this strip: job control, globbing, if/for,
 * scripts, here-docs, general fd juggling.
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
#define SH_STAGE_MAX 8

/* Separator that follows a pipeline in a command list. */
enum {
    SH_SEP_END = 0,
    SH_SEP_SEQ, /* ; */
    SH_SEP_AND, /* && */
    SH_SEP_OR,  /* || */
    SH_SEP_BG,  /* & */
};

typedef struct {
    char *argv[SH_ARGS_MAX];
    int argc;
    char *in_path;
    char *out_path;
    int out_append;
    char *err_path;
    int err_append;
    char wordbuf[SH_LINE_MAX];
} sh_stage_t;

static int sh_last_status = 0;

extern char **environ;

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

static int sh_is_name_start(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static int sh_is_name_char(char c)
{
    return sh_is_name_start(c) || (c >= '0' && c <= '9');
}

/* Append src[0..n-1] to dst at *off, NUL-terminating. Returns 0 on success. */
static int sh_buf_put(char *dst, int cap, int *off, const char *src, int n)
{
    if (*off + n >= cap) {
        fprintf(stderr, "sh: word too long\n");
        return -1;
    }
    memcpy(dst + *off, src, (size_t)n);
    *off += n;
    dst[*off] = '\0';
    return 0;
}

static int sh_buf_putc(char *dst, int cap, int *off, char c)
{
    return sh_buf_put(dst, cap, off, &c, 1);
}

/* Expand one $-form at *pp into dst. *pp points at '$'. */
static int sh_expand_dollar(const char **pp, char *dst, int cap, int *off)
{
    const char *p = *pp + 1;
    char tmp[32];

    if (*p == '?') {
        int n = snprintf(tmp, sizeof(tmp), "%d", sh_last_status);
        *pp = p + 1;
        return (n < 0) ? -1 : sh_buf_put(dst, cap, off, tmp, n);
    }
    if (*p == '$') {
        int n = snprintf(tmp, sizeof(tmp), "%d", (int)getpid());
        *pp = p + 1;
        return (n < 0) ? -1 : sh_buf_put(dst, cap, off, tmp, n);
    }
    if (*p == '{') {
        const char *name = p + 1;
        const char *end = name;
        const char *val;

        while (sh_is_name_char(*end)) {
            end++;
        }
        if (*end != '}' || end == name) {
            /* Leave unexpanded on malformed ${...}. */
            *pp = p;
            return sh_buf_putc(dst, cap, off, '$');
        }
        {
            char namebuf[SH_ARGS_MAX];
            int nlen = (int)(end - name);
            if (nlen >= (int)sizeof(namebuf)) {
                nlen = (int)sizeof(namebuf) - 1;
            }
            memcpy(namebuf, name, (size_t)nlen);
            namebuf[nlen] = '\0';
            val = getenv(namebuf);
        }
        *pp = end + 1;
        if (val == NULL) {
            return 0;
        }
        return sh_buf_put(dst, cap, off, val, (int)strlen(val));
    }
    if (sh_is_name_start(*p)) {
        const char *name = p;
        char namebuf[SH_ARGS_MAX];
        int nlen = 0;
        const char *val;

        while (sh_is_name_char(*p) && nlen < (int)sizeof(namebuf) - 1) {
            namebuf[nlen++] = *p++;
        }
        while (sh_is_name_char(*p)) {
            p++;
        }
        namebuf[nlen] = '\0';
        (void)name;
        val = getenv(namebuf);
        *pp = p;
        if (val == NULL) {
            return 0;
        }
        return sh_buf_put(dst, cap, off, val, (int)strlen(val));
    }

    /* Bare '$' before unknown char: keep it literal. */
    *pp = p;
    return sh_buf_putc(dst, cap, off, '$');
}

/* Strip a # comment outside quotes. A # starts a comment at beginning of
 * line or after whitespace/control operators. Backslash outside quotes
 * escapes the next character. */
static void sh_strip_comment(char *line)
{
    char quote = 0;

    for (char *p = line; *p != '\0'; p++) {
        if (quote == '\'') {
            if (*p == '\'') {
                quote = 0;
            }
            continue;
        }
        if (quote == '"') {
            if (*p == '\\' && p[1] != '\0') {
                p++;
                continue;
            }
            if (*p == '"') {
                quote = 0;
            }
            continue;
        }
        if (*p == '\\' && p[1] != '\0') {
            p++;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            quote = *p;
            continue;
        }
        if (*p == '#') {
            if (p == line || p[-1] == ' ' || p[-1] == '\t' || p[-1] == ';' || p[-1] == '&' ||
                p[-1] == '|') {
                *p = '\0';
                return;
            }
        }
    }
}

/* Parse one shell word with quotes, backslash and $-expansion into dst.
 * Returns pointer past the consumed input, or NULL on syntax error. Sets
 * *had_word to 1 when a word (possibly empty, if quoted) was produced. */
static const char *sh_parse_word(const char *p, char *dst, int cap, int *had_word)
{
    int off = 0;
    char quote = 0;
    int any = 0;

    dst[0] = '\0';
    while (*p != '\0') {
        if (quote == '\'') {
            any = 1;
            if (*p == '\'') {
                quote = 0;
                p++;
            } else {
                if (sh_buf_putc(dst, cap, &off, *p++) != 0) {
                    return NULL;
                }
            }
            continue;
        }
        if (quote == '"') {
            any = 1;
            if (*p == '"') {
                quote = 0;
                p++;
                continue;
            }
            if (*p == '\\' && p[1] != '\0' &&
                (p[1] == '"' || p[1] == '\\' || p[1] == '$' || p[1] == '`')) {
                if (sh_buf_putc(dst, cap, &off, p[1]) != 0) {
                    return NULL;
                }
                p += 2;
                continue;
            }
            if (*p == '$') {
                if (sh_expand_dollar(&p, dst, cap, &off) != 0) {
                    return NULL;
                }
                continue;
            }
            if (sh_buf_putc(dst, cap, &off, *p++) != 0) {
                return NULL;
            }
            continue;
        }

        if (*p == ' ' || *p == '\t') {
            break;
        }
        if (*p == '>' || *p == '<') {
            break;
        }
        if (*p == '\'' || *p == '"') {
            quote = *p++;
            any = 1;
            continue;
        }
        if (*p == '\\' && p[1] != '\0') {
            any = 1;
            if (sh_buf_putc(dst, cap, &off, p[1]) != 0) {
                return NULL;
            }
            p += 2;
            continue;
        }
        if (*p == '$') {
            any = 1;
            if (sh_expand_dollar(&p, dst, cap, &off) != 0) {
                return NULL;
            }
            continue;
        }
        any = 1;
        if (sh_buf_putc(dst, cap, &off, *p++) != 0) {
            return NULL;
        }
    }

    if (quote != 0) {
        fprintf(stderr, "sh: unterminated quote\n");
        return NULL;
    }
    *had_word = any;
    return p;
}

/* Parse one simple command (a pipeline stage). Fills stage with argv/argc
 * and redirection paths. Expanded words are stored in st->wordbuf. */
static int sh_parse_stage(char *s, sh_stage_t *st)
{
    int argc = 0;
    int woff = 0;
    const char *p = s;

    st->in_path = NULL;
    st->out_path = NULL;
    st->out_append = 0;
    st->err_path = NULL;
    st->err_append = 0;
    st->wordbuf[0] = '\0';

    while (*p != '\0') {
        int had_word = 0;
        char *word;
        int op_fd = -1;
        int op_append = 0;
        char op = 0;

        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        /* Redirection: <, >, >>, 2>, 2>> */
        if (*p == '<') {
            op = '<';
            p++;
        } else if (*p == '>') {
            op = '>';
            p++;
            if (*p == '>') {
                op_append = 1;
                p++;
            }
        } else if (*p == '2' && p[1] == '>') {
            op_fd = 2;
            op = '>';
            p += 2;
            if (*p == '>') {
                op_append = 1;
                p++;
            }
        }

        if (op != 0) {
            char *target;

            while (*p == ' ' || *p == '\t') {
                p++;
            }
            target = st->wordbuf + woff;
            p = sh_parse_word(p, target, (int)sizeof(st->wordbuf) - woff, &had_word);
            if (p == NULL) {
                return -1;
            }
            if (!had_word) {
                fprintf(stderr, "sh: missing redirection target\n");
                return -1;
            }
            woff += (int)strlen(target) + 1;
            if (op == '<') {
                st->in_path = target;
            } else if (op_fd == 2) {
                st->err_path = target;
                st->err_append = op_append;
            } else {
                st->out_path = target;
                st->out_append = op_append;
            }
            continue;
        }

        if (argc >= SH_ARGS_MAX - 1) {
            fprintf(stderr, "sh: too many arguments\n");
            return -1;
        }

        word = st->wordbuf + woff;
        p = sh_parse_word(p, word, (int)sizeof(st->wordbuf) - woff, &had_word);
        if (p == NULL) {
            return -1;
        }
        if (had_word) {
            st->argv[argc++] = word;
            woff += (int)strlen(word) + 1;
        }
    }

    st->argv[argc] = NULL;
    st->argc = argc;
    return 0;
}

/* Split a pipeline segment by top-level '|' into stages. Modifies seg in
 * place. Returns number of stages, or -1 on error. */
static int sh_parse_pipeline(char *seg, sh_stage_t *stages, int max_stages)
{
    int n = 0;
    char *p = seg;
    char *stage_start = seg;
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
            /* Treat || as sequence operator, not pipe - caller should not pass it. */
            if (p[1] == '|') {
                p += 2;
                continue;
            }
            if (n >= max_stages) {
                fprintf(stderr, "sh: too many pipeline stages\n");
                return -1;
            }
            *p = '\0';
            if (sh_parse_stage(stage_start, &stages[n]) != 0) {
                return -1;
            }
            if (stages[n].argc == 0) {
                fprintf(stderr, "sh: empty pipeline stage\n");
                return -1;
            }
            n++;
            p++;
            stage_start = p;
            continue;
        }
        p++;
    }

    if (n >= max_stages) {
        fprintf(stderr, "sh: too many pipeline stages\n");
        return -1;
    }
    if (sh_parse_stage(stage_start, &stages[n]) != 0) {
        return -1;
    }
    if (stages[n].argc == 0) {
        if (n > 0) {
            fprintf(stderr, "sh: empty pipeline stage\n");
            return -1;
        }
        return 0;
    }
    n++;
    return n;
}

/* Find the next top-level sequence separator. Sets *sep and *next (pointer to
 * char after separator). Returns pointer to separator, or end of string. */
static char *sh_find_sep(char *p, int *sep, char **next)
{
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
        if (*p == '&') {
            if (p[1] == '&') {
                *sep = SH_SEP_AND;
                *next = p + 2;
                return p;
            }
            *sep = SH_SEP_BG;
            *next = p + 1;
            return p;
        }
        if (*p == '|') {
            if (p[1] == '|') {
                *sep = SH_SEP_OR;
                *next = p + 2;
                return p;
            }
            /* single | is inside pipeline, keep scanning */
            p++;
            continue;
        }
        if (*p == ';') {
            *sep = SH_SEP_SEQ;
            *next = p + 1;
            return p;
        }
        p++;
    }

    *sep = SH_SEP_END;
    *next = p;
    return p;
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
    puts("features: < > >> 2> | ; && || & # $VAR $? $$ \\ \" ' NAME=value");
    puts("no globbing, no if/for, no scripts, no job control");
}

static int sh_resolve(const char *cmd, char *out, size_t cap)
{
    const char *path;
    const char *p;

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
        }
    }

    return -1;
}

static int sh_apply_redir(const sh_stage_t *st)
{
    if (st->in_path != NULL) {
        int fd = open(st->in_path, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "sh: %s: %s\n", st->in_path, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDIN_FILENO) < 0) {
            fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
            close(fd);
            return -1;
        }
        close(fd);
    }

    if (st->out_path != NULL) {
        int flags = O_WRONLY | O_CREAT | (st->out_append ? O_APPEND : O_TRUNC);
        int fd = open(st->out_path, flags, 0644);
        if (fd < 0) {
            fprintf(stderr, "sh: %s: %s\n", st->out_path, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDOUT_FILENO) < 0) {
            fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
            close(fd);
            return -1;
        }
        close(fd);
    }

    if (st->err_path != NULL) {
        int flags = O_WRONLY | O_CREAT | (st->err_append ? O_APPEND : O_TRUNC);
        int fd = open(st->err_path, flags, 0644);
        if (fd < 0) {
            fprintf(stderr, "sh: %s: %s\n", st->err_path, strerror(errno));
            return -1;
        }
        if (dup2(fd, STDERR_FILENO) < 0) {
            fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
            close(fd);
            return -1;
        }
        close(fd);
    }

    return 0;
}

static int sh_is_assignment(const char *word)
{
    const char *eq;
    const char *p;

    if (word == NULL || !sh_is_name_start(word[0])) {
        return 0;
    }
    for (p = word + 1; *p != '\0' && *p != '='; p++) {
        if (!sh_is_name_char(*p)) {
            return 0;
        }
    }
    eq = p;
    return *eq == '=' && eq != word;
}

/* Apply leading NAME=value words. Shifts argv left past them. Returns the
 * number of assignments applied, or -1 on error. */
static int sh_apply_assignments(sh_stage_t *st)
{
    int n = 0;

    while (n < st->argc && sh_is_assignment(st->argv[n])) {
        char *eq = strchr(st->argv[n], '=');

        if (eq == NULL) {
            return -1;
        }
        *eq = '\0';
        if (setenv(st->argv[n], eq + 1, 1) != 0) {
            *eq = '=';
            fprintf(stderr, "sh: %s: %s\n", st->argv[n], strerror(errno));
            return -1;
        }
        *eq = '=';
        n++;
    }

    if (n > 0) {
        int i;
        for (i = n; i <= st->argc; i++) {
            st->argv[i - n] = st->argv[i];
        }
        st->argc -= n;
    }

    return n;
}

static int sh_is_builtin(const char *cmd)
{
    return strcmp(cmd, "cd") == 0 || strcmp(cmd, "exit") == 0 || strcmp(cmd, "export") == 0 ||
           strcmp(cmd, "help") == 0;
}

/* Run a builtin in the current process. Returns status. exit() may not
 * return. */
static int sh_run_builtin(sh_stage_t *st)
{
    if (strcmp(st->argv[0], "exit") == 0) {
        int code = 0;
        if (st->argc > 1) {
            code = atoi(st->argv[1]);
        }
        exit(code);
    }
    if (strcmp(st->argv[0], "cd") == 0) {
        return sh_builtin_cd(st->argc, st->argv);
    }
    if (strcmp(st->argv[0], "export") == 0) {
        return sh_builtin_export(st->argc, st->argv);
    }
    if (strcmp(st->argv[0], "help") == 0) {
        sh_builtin_help();
        return 0;
    }
    return 1;
}

/* Execute a stage in the current process (used in forked children). Never
 * returns on success path of exec; exits on error. */
static void sh_exec_stage(sh_stage_t *st)
{
    char path[SH_PATH_MAX];

    if (sh_apply_assignments(st) < 0) {
        _exit(1);
    }
    if (st->argc == 0) {
        _exit(0);
    }

    if (sh_apply_redir(st) != 0) {
        _exit(1);
    }

    if (sh_is_builtin(st->argv[0])) {
        int code = sh_run_builtin(st);
        _exit(code);
    }

    if (sh_resolve(st->argv[0], path, sizeof(path)) != 0) {
        fprintf(stderr, "sh: %s: not found\n", st->argv[0]);
        _exit(127);
    }

    execve(path, st->argv, environ);
    fprintf(stderr, "sh: %s: %s\n", path, strerror(errno));
    _exit(126);
}

static int sh_status_code(int status)
{
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return status;
}

/* Run a single simple command in foreground (no pipe). Builtins run in the
 * shell process; external commands fork/exec/wait. */
static int sh_run_simple(sh_stage_t *st)
{
    pid_t pid;
    int status = 0;

    if (st->argc == 0) {
        return 0;
    }

    if (sh_apply_assignments(st) < 0) {
        return 1;
    }
    if (st->argc == 0) {
        return 0;
    }

    /* Builtins without pipeline run in parent to affect shell state. */
    if (sh_is_builtin(st->argv[0])) {
        int saved_in = -1;
        int saved_out = -1;
        int saved_err = -1;
        int code;

        /* Apply redirections temporarily for builtins. dup() is not in the
         * small userland libc, so save to fixed high descriptors. */
        if (st->in_path != NULL) {
            saved_in = 10;
            if (dup2(STDIN_FILENO, saved_in) < 0) {
                fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
                return 1;
            }
        }
        if (st->out_path != NULL) {
            saved_out = 11;
            if (dup2(STDOUT_FILENO, saved_out) < 0) {
                fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
                if (saved_in >= 0) {
                    close(saved_in);
                }
                return 1;
            }
        }
        if (st->err_path != NULL) {
            saved_err = 12;
            if (dup2(STDERR_FILENO, saved_err) < 0) {
                fprintf(stderr, "sh: dup2: %s\n", strerror(errno));
                if (saved_out >= 0) {
                    close(saved_out);
                }
                if (saved_in >= 0) {
                    close(saved_in);
                }
                return 1;
            }
        }
        if (sh_apply_redir(st) != 0) {
            if (saved_err >= 0) {
                dup2(saved_err, STDERR_FILENO);
                close(saved_err);
            }
            if (saved_out >= 0) {
                dup2(saved_out, STDOUT_FILENO);
                close(saved_out);
            }
            if (saved_in >= 0) {
                dup2(saved_in, STDIN_FILENO);
                close(saved_in);
            }
            return 1;
        }

        code = sh_run_builtin(st);

        if (saved_err >= 0) {
            dup2(saved_err, STDERR_FILENO);
            close(saved_err);
        }
        if (saved_out >= 0) {
            dup2(saved_out, STDOUT_FILENO);
            close(saved_out);
        }
        if (saved_in >= 0) {
            dup2(saved_in, STDIN_FILENO);
            close(saved_in);
        }
        return code;
    }

    pid = fork();
    if (pid < 0) {
        fprintf(stderr, "sh: fork: %s\n", strerror(errno));
        return 1;
    }
    if (pid == 0) {
        sh_exec_stage(st);
    }

    if (waitpid(pid, &status, 0) < 0) {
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

/* Run a pipeline of nstages. If background is set, do not wait and print
 * [job] <pid> of the last stage. Returns pipeline status. */
static int sh_run_pipeline(sh_stage_t *stages, int nstages, int background)
{
    int pipes[SH_STAGE_MAX - 1][2];
    pid_t pids[SH_STAGE_MAX];
    int i;
    int status = 0;
    int last_status = 0;

    if (nstages <= 0) {
        return 0;
    }
    if (nstages == 1) {
        if (!background) {
            return sh_run_simple(&stages[0]);
        }
        /* Background single command: fork and don't wait. */
        {
            pid_t pid = fork();
            if (pid < 0) {
                fprintf(stderr, "sh: fork: %s\n", strerror(errno));
                return 1;
            }
            if (pid == 0) {
                sh_exec_stage(&stages[0]);
            }
            printf("[job] %d\n", (int)pid);
            fflush(stdout);
            return 0;
        }
    }

    for (i = 0; i < nstages - 1; i++) {
        if (pipe(pipes[i]) < 0) {
            fprintf(stderr, "sh: pipe: %s\n", strerror(errno));
            while (--i >= 0) {
                close(pipes[i][0]);
                close(pipes[i][1]);
            }
            return 1;
        }
    }

    for (i = 0; i < nstages; i++) {
        pids[i] = fork();
        if (pids[i] < 0) {
            fprintf(stderr, "sh: fork: %s\n", strerror(errno));
            pids[i] = -1;
            continue;
        }
        if (pids[i] == 0) {
            if (i > 0) {
                dup2(pipes[i - 1][0], STDIN_FILENO);
            }
            if (i < nstages - 1) {
                dup2(pipes[i][1], STDOUT_FILENO);
            }
            for (int j = 0; j < nstages - 1; j++) {
                close(pipes[j][0]);
                close(pipes[j][1]);
            }
            sh_exec_stage(&stages[i]);
        }
    }

    for (i = 0; i < nstages - 1; i++) {
        close(pipes[i][0]);
        close(pipes[i][1]);
    }

    if (background) {
        printf("[job] %d\n", (int)pids[nstages - 1]);
        fflush(stdout);
        return 0;
    }

    for (i = 0; i < nstages; i++) {
        if (pids[i] < 0) {
            last_status = 1;
            continue;
        }
        if (waitpid(pids[i], &status, 0) < 0) {
            fprintf(stderr, "sh: waitpid: %s\n", strerror(errno));
            last_status = 1;
            continue;
        }
        if (i == nstages - 1) {
            last_status = sh_status_code(status);
        }
    }

    return last_status;
}

/* Execute one parsed line: sequences, pipelines, background. Returns last
 * foreground status. */
static int sh_execute_line(char *line)
{
    char *p = line;
    int last_status = 0;
    int carry = SH_SEP_SEQ; /* first command always runs */

    sh_strip_comment(line);

    while (*p != '\0') {
        sh_stage_t stages[SH_STAGE_MAX];
        int nstages;
        int sep = SH_SEP_END;
        char *next = p;
        char *sep_pos;
        char saved;
        int run_it;

        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        sep_pos = sh_find_sep(p, &sep, &next);
        saved = *sep_pos;
        *sep_pos = '\0';

        nstages = sh_parse_pipeline(p, stages, SH_STAGE_MAX);
        *sep_pos = saved;

        if (nstages < 0) {
            return 1;
        }
        if (nstages == 0) {
            p = next;
            if (sep == SH_SEP_END) {
                break;
            }
            continue;
        }

        run_it = 1;
        if (carry == SH_SEP_AND && last_status != 0) {
            run_it = 0;
        } else if (carry == SH_SEP_OR && last_status == 0) {
            run_it = 0;
        }

        if (run_it) {
            last_status = sh_run_pipeline(stages, nstages, sep == SH_SEP_BG);
        }

        carry = sep;
        p = next;
        if (sep == SH_SEP_END) {
            break;
        }
    }

    return last_status;
}

int main(int argc, char **argv, char **envp)
{
    char line[SH_LINE_MAX];

    (void)argc;
    (void)argv;
    if (envp != NULL) {
        environ = envp;
    }

    printf("SH: cpl %lu\n", sh_cpl());
    fflush(stdout);

    for (;;) {
        sh_prompt();
        if (sh_readline(line, (int)sizeof(line)) < 0) {
            write(STDOUT_FILENO, "\n", 1);
            break;
        }

        sh_last_status = sh_execute_line(line);
    }

    return 0;
}
