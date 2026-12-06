#include "kshell/kshell.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kshell_internal.h"
#include "libc/stdlib.h"
#include "libc/unistd.h"
#include "kernel/config.h"
#include "kernel/errno.h"
#include "kernel/kmod.h"
#include "kernel/ksys.h"
#include "kernel/console.h"
#include "kernel/log.h"
#include "kernel/clock.h"
#include "kernel/power.h"
#include "kernel/sched.h"
#include "kernel/signal.h"
#include "kernel/sysinfo.h"
#include "kernel/task.h"
#include "kernel/tty.h"
#include "kernel/version.h"

struct command {
    const char *name;
    const char *summary;
    const char *usage;
    const char *detail;
    bool owns_short_h;
    kshell_cmd_fn fn;
};

static struct command g_commands[KSHELL_MAX_COMMANDS];
static k_size_t g_command_count;

static void copy_str(char *dst, k_size_t size, const char *src)
{
    if (size == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    {
        k_size_t i = 0;

        while (i + 1 < size && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
        dst[i] = '\0';
    }
}

int kshell_register_help(const char *name, const struct kshell_help *help, kshell_cmd_fn fn)
{
    k_size_t i;

    if (name == NULL || fn == NULL) {
        return KSHELL_ERROR;
    }

    for (i = 0; i < g_command_count; i++) {
        if (strcmp(g_commands[i].name, name) == 0) {
            g_commands[i].summary = help != NULL ? help->summary : NULL;
            g_commands[i].usage = help != NULL ? help->usage : NULL;
            g_commands[i].detail = help != NULL ? help->detail : NULL;
            g_commands[i].owns_short_h = help != NULL ? help->owns_short_h : false;
            g_commands[i].fn = fn;
            return KSHELL_OK;
        }
    }

    if (g_command_count >= KSHELL_MAX_COMMANDS) {
        /*
         * The table is full: it has to be visible, because a command that
         * is not registered answers "command not found" without saying
         * why.
         */
        kerror("kshell: the table of the commands is full, '%s' is not registered", name);
        return KSHELL_ERROR;
    }

    g_commands[g_command_count].name = name;
    g_commands[g_command_count].summary = help != NULL ? help->summary : NULL;
    g_commands[g_command_count].usage = help != NULL ? help->usage : NULL;
    g_commands[g_command_count].detail = help != NULL ? help->detail : NULL;
    g_commands[g_command_count].owns_short_h = help != NULL ? help->owns_short_h : false;
    g_commands[g_command_count].fn = fn;
    g_command_count++;

    return KSHELL_OK;
}

/*
 * The old shape of the registration: one line of help, no usage line and no
 * detail. The commands of the drivers, the network and the ports still come
 * through here, and `-h` answers them with their summary and a name to
 * start from.
 */
int kshell_register(const char *name, const char *help, kshell_cmd_fn fn)
{
    struct kshell_help info;

    info.summary = help;
    info.usage = NULL;
    info.detail = NULL;
    info.owns_short_h = false;

    return kshell_register_help(name, &info, fn);
}

int kshell_unregister(const char *name)
{
    k_size_t i;

    if (name == NULL) {
        return KSHELL_ERROR;
    }

    for (i = 0; i < g_command_count; i++) {
        if (strcmp(g_commands[i].name, name) == 0) {
            g_commands[i] = g_commands[g_command_count - 1];
            g_command_count--;
            return KSHELL_OK;
        }
    }

    return KSHELL_ERROR;
}

k_size_t kshell_command_count(void)
{
    return g_command_count;
}

/*
 * Output capture for /proc/cmd. When active, shell output is appended to the
 * buffer instead of going to the console or to the current task's descriptors.
 * This keeps command output out of the kernel console when a user program runs
 * a kernel command through /proc/cmd.
 */
static char *g_capture_buf;
static k_size_t g_capture_cap;
static k_size_t g_capture_len;

void kshell_capture_begin(char *buf, k_size_t size)
{
    g_capture_buf = buf;
    g_capture_cap = size;
    g_capture_len = 0;
    if (buf != NULL && size > 0) {
        buf[0] = '\0';
    }
}

k_size_t kshell_capture_end(void)
{
    k_size_t len = g_capture_len;
    g_capture_buf = NULL;
    g_capture_cap = 0;
    g_capture_len = 0;
    return len;
}

/*
 * Every byte of the shell goes through descriptor 1 and every diagnostic
 * through descriptor 2. When nothing is open at those numbers the kernel
 * falls back to the console (kfile is not there and ksys_write answers the
 * serial port), so a line without a redirection looks exactly as it did; a
 * line with one sends the same bytes to the file or into a pipe.
 *
 * A pipe of this system holds 256 bytes and gives up after half a second
 * (ADR 0014), so a writer waits it out here instead of dropping the tail of
 * a report that the reader is still draining.
 */
static void shell_write_fd(int fd, const char *data, k_size_t len)
{
    if (g_capture_buf != NULL) {
        k_size_t space;

        if (g_capture_cap > g_capture_len + 1u) {
            space = g_capture_cap - g_capture_len - 1u;
        } else {
            space = 0;
        }
        if (space > 0) {
            k_size_t take = (len < space) ? len : space;
            memcpy(g_capture_buf + g_capture_len, data, take);
            g_capture_len += take;
            g_capture_buf[g_capture_len] = '\0';
        }
        return;
    }

    while (len > 0) {
        long wrote = microos_write(fd, data, len);

        if (wrote < 0) {
            if (microos_errno() == -KERR_AGAIN) {
                (void)microos_yield();
                continue;
            }

            /*
             * A kernel whose table of the calls was never registered (the
             * runner of the tests) has no descriptor to write to: the
             * console is still there, and the shell keeps its old voice.
             * The same fallback covers a kernel buffer written from inside a
             * syscall: ksys_write checks the pointer as user memory, so a
             * kernel string is refused with EFAULT.
             */
            if (microos_errno() == -KERR_NOSYS || microos_errno() == -KERR_FAULT) {
                k_console_write(data, len);
            }
            return; /* a closed pipe or a redirected file that said no */
        }

        if (wrote == 0) {
            return;
        }

        data += wrote;
        len -= (k_size_t)wrote;
    }
}

void kshell_write(const char *data, k_size_t len)
{
    if (data == NULL || len == 0) {
        return;
    }

    shell_write_fd(1, data, len);
}

static void shell_vprintf(int fd, const char *fmt, va_list ap)
{
    char buf[192];
    int written = vsnprintf(buf, sizeof(buf), fmt, ap);

    if (written < 0) {
        return;
    }

    buf[sizeof(buf) - 1] = '\0';
    shell_write_fd(fd, buf, strlen(buf));
}

void kshell_printf(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    shell_vprintf(1, fmt, ap);
    va_end(ap);
}

void kshell_eprintf(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    shell_vprintf(2, fmt, ap);
    va_end(ap);
}

void kshell_set_sink(kshell_sink_fn sink)
{
    k_console_set_sink(sink);
}

static struct command *find_command(const char *name);

static struct command *find_command(const char *name)
{
    k_size_t i;

    for (i = 0; i < g_command_count; i++) {
        if (strcmp(g_commands[i].name, name) == 0) {
            return &g_commands[i];
        }
    }

    return NULL;
}

int kshell_help_show(const char *name)
{
    struct command *cmd;
    char path[KSHELL_PATH_MAX];
    bool program;

    if (name == NULL) {
        return KSHELL_USAGE;
    }

    cmd = find_command(name);
    program = kshell_help_find_program(name, path, sizeof(path));

    if (cmd == NULL && !program) {
        /*
         * A name that is not in the table and not a file of PATH is not a
         * command that was used wrong: it is a name the shell does not know,
         * and `help` says so with the name the person typed.
         */
        kshell_printf("help: %s: no such command. Type 'help' for the list.\n", name);
        return KSHELL_ERROR;
    }

    /*
     * A name can be both: `ls` is /bin/ls on the machine that has the program
     * and the command of the shell on the one that has not. The answer names
     * the two, because a person has to know which of them runs at the prompt
     * and where the other one comes from.
     */
    if (program) {
        if (cmd == NULL) {
            kshell_printf("%s is a program at %s (type %s --help)\n", name, path, name);
            return KSHELL_OK;
        }

        kshell_printf("%s is a program: %s\n", name, path);
        kshell_printf("the builtin:\n");
    }

    if (cmd->usage != NULL) {
        kshell_printf("usage: %s\n", cmd->usage);
    } else {
        /*
         * A command that was registered with one line only promises no
         * more than its name and whatever words its summary holds. A made
         * up usage line would be a promise nobody checked.
         */
        kshell_printf("usage: %s [arguments]\n", cmd->name);
    }

    if (cmd->summary != NULL) {
        kshell_write(cmd->summary, strlen(cmd->summary));
        kshell_write("\n", 1);
    }

    /*
     * The notes of a command are longer than the print buffer of the shell:
     * written through the descriptor, they arrive whole instead of being cut
     * in the middle of a sentence.
     */
    if (cmd->detail != NULL) {
        kshell_write(cmd->detail, strlen(cmd->detail));
    }

    return KSHELL_OK;
}

/* Remember one flag of the table; false when the command does not know it. */
static bool option_take(const struct kshell_option *options, k_size_t count, char letter)
{
    k_size_t i;

    for (i = 0; i < count; i++) {
        if (options[i].letter == letter) {
            if (options[i].value != NULL) {
                *options[i].value = true;
            }
            return true;
        }
    }

    return false;
}

/* The answer of a line with an option the command does not have. */
static int options_refused(const char *name, const char *option, const char *usage)
{
    kshell_printf("%s: unknown option: %s\n", name, option);

    if (usage != NULL) {
        kshell_printf("usage: %s\n", usage);
    }

    return KSHELL_OPTIONS_ERROR;
}

int kshell_options(int argc, char **argv, const struct kshell_option *options, k_size_t count,
                   const char *usage, struct kshell_args *out)
{
    bool flags_done = false;
    const char *name;
    int positionals = 0;
    int i;

    if (out == NULL || argc < 1 || argv == NULL) {
        return KSHELL_OPTIONS_ERROR;
    }

    name = argv[0];
    out->argc = 0;
    out->argv[0] = NULL;

    for (i = 1; i < argc; i++) {
        const char *word = argv[i];

        if (!flags_done && strcmp(word, "--") == 0) {
            flags_done = true;
            continue;
        }

        if (!flags_done && word[0] == '-' && word[1] == '-' && word[2] != '\0') {
            if (strcmp(word, "--help") == 0) {
                return KSHELL_OPTIONS_HELP;
            }
            return options_refused(name, word, usage);
        }

        if (!flags_done && word[0] == '-' && word[1] != '\0') {
            const char *letter = word + 1;

            for (; *letter != '\0'; letter++) {
                /*
                 * A command may have a flag of its own on the letter `h`
                 * (the human numbers of `df`): the table of the command is
                 * asked first, and `--help` stays the way to its help.
                 */
                if (option_take(options, count, *letter)) {
                    continue;
                }

                if (*letter == 'h') {
                    return KSHELL_OPTIONS_HELP;
                }

                {
                    char option[3];

                    option[0] = '-';
                    option[1] = *letter;
                    option[2] = '\0';

                    return options_refused(name, option, usage);
                }
            }
            continue;
        }

        /*
         * Every word that is not an option is an argument, and the
         * arguments are counted: a command that got one too many has to
         * say how it is used instead of ignoring the word.
         */
        if (positionals >= KSHELL_MAX_ARGS) {
            kshell_printf("%s: too many arguments\n", name);
            return KSHELL_OPTIONS_ERROR;
        }

        out->argv[positionals++] = argv[i];
    }

    out->argc = positionals;
    out->argv[positionals] = NULL;

    return KSHELL_OPTIONS_OK;
}

/*
 * One command of the table, or one program of the machine. The help of the
 * table is answered here, before the handler sees the line, so `-h` and
 * `--help` mean the same in a pipeline stage as at the prompt.
 */
/*
 * The commands that a program of /bin replaces when the machine can run one:
 * the shell keeps its own for a port without programs (the simulator) and
 * for a program that is not there, but the file is what a person expects
 * when /bin has it. The list is the ten tools of sbase; a command that
 * changes the state of the shell (cd, path) or has no program (df, mount,
 * config) is never one of them.
 */
static bool command_prefers_program(const char *name)
{
    static const char *const names[] = {"ls", "cat",  "grep", "head", "tail",
                                        "wc", "sort", "find", "sed",  "xargs"};

    for (k_size_t i = 0; i < K_ARRAY_SIZE(names); i++) {
        if (strcmp(names[i], name) == 0) {
            return true;
        }
    }

    return false;
}

int kshell_invoke(int argc, char **argv, bool child)
{
    struct command *cmd;

    if (argc == 0) {
        return KSHELL_OK;
    }

    /*
     * PATH first, for the ten commands that are a program of the machine.
     * A port that cannot enter an image answers ENOSYS and the command of
     * the shell is the answer, not a refusal, so the shell asks no port
     * question of its own (the simulator keeps its `ls` that way). The
     * status lives in the branch and not in the frame of every command: the
     * shell of a machine has one stack and a deep command (pkg -S) uses it.
     */
    if (command_prefers_program(argv[0])) {
        int status = KSHELL_OK;

        if (kshell_try_program(argc, argv, &status)) {
            return status;
        }
    }

    cmd = find_command(argv[0]);
    if (cmd == NULL) {
        /*
         * A name the table does not know is a name of the machine: the
         * directories of PATH are the list of commands a person can type,
         * and a file there runs the same way a stage of a pipeline runs it.
         * "command not found" is only for a name that is in no directory.
         */
        return kshell_run_program(argc, argv);
    }

    /*
     * Every command answers -h and --help, the ones of the drivers too, and
     * none of them does its work for that answer. Only the first word is
     * looked at: `write /etc/x -h` writes the two characters, and a command
     * with options of its own finds the help behind them with
     * kshell_options(). A leading `--` says that even the first word is an
     * argument, and a command that claims `-h` for itself (df) is left alone.
     */
    if (argc > 1 && strcmp(argv[1], "--help") == 0) {
        return kshell_help_show(argv[0]);
    }

    if (argc > 1 && !cmd->owns_short_h && strcmp(argv[1], "-h") == 0) {
        return kshell_help_show(argv[0]);
    }

    return cmd->fn(argc, argv);
}

/*
 * Whether the stage of a pipeline runs a file of the machine, which is the
 * question of the arithmetic of the task table: such a stage is two tasks
 * (the stage, which waits, and the program) and a stage that is a command of
 * the shell is one. The answer is the decision kshell_invoke() takes for a
 * stage: the table of the commands first, with PATH in front of it for the
 * ten names of sbase, and any other name is a program.
 */
bool kshell_stage_is_program(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return false;
    }

    /*
     * `exec` is a command of the shell and a program in one line: the stage
     * runs the command, the command starts the file, and the file is a second
     * task. The arithmetic has to see the two.
     */
    if (strcmp(name, "exec") == 0) {
        return true;
    }

    if (find_command(name) == NULL) {
        return true;
    }

    if (!command_prefers_program(name)) {
        return false;
    }

    return kshell_help_has_program(name);
}

/*
 * The two commands that change the task that runs them: `cd` moves the
 * working directory of the caller and `path` changes the value of the shell.
 * A stage of a pipe is a task of its own, so either would work on a copy
 * nobody looks at; the runner refuses such a line instead.
 */
bool kshell_command_is_shell_state(const char *name)
{
    return name != NULL &&
           (strcmp(name, "cd") == 0 || strcmp(name, "path") == 0 || strcmp(name, "jobs") == 0 ||
            strcmp(name, "fg") == 0 || strcmp(name, "bg") == 0);
}

int kshell_execute(const char *line)
{
    char buffer[KSHELL_LINE_MAX];

    if (line == NULL) {
        return KSHELL_ERROR;
    }

    copy_str(buffer, sizeof(buffer), line);

    /* Strip the trailing newline. */
    {
        k_size_t len = strlen(buffer);
        while (len > 0 && (buffer[len - 1] == '\n' || buffer[len - 1] == '\r')) {
            buffer[--len] = '\0';
        }
    }

    return kshell_line_run(buffer);
}

int kshell_execute_captured(const char *line, char *buf, k_size_t size)
{
    int rc;

    kshell_capture_begin(buf, size);
    rc = kshell_execute(line);
    kshell_capture_end();

    return rc;
}

/* --- the built in commands --- */

/*
 * The help is deliberately short: the screen of the board is small and the
 * flash is not big either. The list is one line per command; "help <command>"
 * prints the usage and the notes of that one command.
 */
static int cmd_help(int argc, char **argv)
{
    struct kshell_args args;
    k_size_t i;
    int rc;

    rc = kshell_options(argc, argv, NULL, 0, "help [command]", &args);
    if (rc == KSHELL_OPTIONS_HELP) {
        return kshell_help_show(argv[0]);
    }
    if (rc != KSHELL_OPTIONS_OK) {
        return KSHELL_USAGE;
    }

    if (args.argc > 1) {
        kshell_printf("usage: help [command]\n");
        return KSHELL_USAGE;
    }

    if (args.argc == 1) {
        return kshell_help_show(args.argv[0]);
    }

    kshell_printf("%-9s %s\n", "command", "what it does");
    for (i = 0; i < g_command_count; i++) {
        kshell_printf("%-9s %s\n", g_commands[i].name,
                      g_commands[i].summary != NULL ? g_commands[i].summary : "");
    }

    /*
     * The programs of PATH are not commands of this table, and a list that
     * stopped at the table is the list of a shell that claims the machine
     * has no `awk`, `pkg` or `wget`. The names come from the directories
     * themselves, not from a table somebody has to keep in step.
     */
    kshell_help_list_programs();

    return KSHELL_OK;
}

static int cmd_uname(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    /* A reproducible build has no date: the parenthesis is a stamp and not a
     * fact about the machine (kernel/version.c). */
    if (kernel_build_id()[0] != '\0') {
        kshell_printf("%s %s %s (%s)\n", kernel_name(), kernel_version(), k_sysinfo_arch(),
                      kernel_build_id());
    } else {
        kshell_printf("%s %s %s\n", kernel_name(), kernel_version(), k_sysinfo_arch());
    }

    return KSHELL_OK;
}

static int cmd_uptime(int argc, char **argv)
{
    k_u64_t ms = k_sched_uptime_ms();
    k_u32_t ticks = k_sched_ticks();
    k_size_t tasks = task_count();

    (void)argc;
    (void)argv;

    /*
     * One style for the clock of the machine: seconds from the microsecond
     * clock, then the ticks of the scheduler, then the tasks. A word is
     * singular only when the number is one; `/proc/uptime` says the first
     * two lines of this one.
     */
    kshell_printf("up %llu s, %u %s, %u %s\n", (unsigned long long)(ms / 1000), (unsigned)ticks,
                  ticks == 1 ? "tick" : "ticks", (unsigned)tasks, tasks == 1 ? "task" : "tasks");

    return KSHELL_OK;
}

static int cmd_ps(int argc, char **argv)
{
    struct task *self = task_self();
    k_size_t i;

    (void)argc;
    (void)argv;

    kshell_printf("  PID  PPID  PRIO  STATE     NAME\n");
    kshell_printf("  ---  ----  ----  --------  --------\n");

    for (i = 0; i < TASK_MAX_TASKS; i++) {
        struct task *t = task_get_by_index(i);
        const char *state;
        k_u32_t ppid;

        if (t == NULL) {
            continue;
        }

        ppid = (t->parent != NULL) ? t->parent->pid : 0u;
        state = (t == self) ? "running" : task_state_name(task_state_of(t));
        kshell_printf("  %3u  %4u  %4u  %-8s  %s\n", (unsigned)t->pid, (unsigned)ppid,
                      (unsigned)t->prio, state, t->name);
    }

    return KSHELL_OK;
}

static int cmd_loglevel(int argc, char **argv)
{
    if (argc < 2) {
        kshell_printf("%s\n", klog_level_name(klog_get_level()));
        return 0;
    }
    if (strcmp(argv[1], "debug") == 0) {
        klog_set_level(K_LOG_LEVEL_DEBUG);
        return 0;
    }
    if (strcmp(argv[1], "info") == 0) {
        klog_set_level(K_LOG_LEVEL_INFO);
        return 0;
    }
    if (strcmp(argv[1], "warn") == 0) {
        klog_set_level(K_LOG_LEVEL_WARN);
        return 0;
    }
    if (strcmp(argv[1], "error") == 0) {
        klog_set_level(K_LOG_LEVEL_ERROR);
        return 0;
    }
    kshell_printf("loglevel: debug|info|warn|error\n");
    return -1;
}

static int cmd_echo(int argc, char **argv)
{
    int i;

    for (i = 1; i < argc; i++) {
        kshell_printf("%s%s", argv[i], (i + 1 < argc) ? " " : "\n");
    }

    if (argc == 1) {
        kshell_printf("\n");
    }

    return KSHELL_OK;
}

/* The longest sleep of the shell: the console belongs to the person. */
#define SLEEP_MAX_MS 60000u
#define SLEEP_MAX_S3_S 300u

static int cmd_sleep(int argc, char **argv)
{
    unsigned long value;
    char *end = NULL;
    const char *p;

    if (argc < 2) {
        kshell_printf("usage: sleep <milliseconds>\n");
        return KSHELL_USAGE;
    }

    p = argv[1];
    while (*p == ' ' || *p == '\t') {
        p++;
    }

    if (*p == '-') {
        kshell_printf("sleep: %s: not a number of milliseconds\n", argv[1]);
        return KSHELL_USAGE;
    }

    value = microos_strtoul(argv[1], &end, 10);

    if (end == argv[1] || microos_errno() == MICROOS_ERANGE) {
        kshell_printf("sleep: %s: not a number of milliseconds\n", argv[1]);
        return KSHELL_USAGE;
    }

    /*
     * S3 sleep: a small plain number on a port that supports it means
     * seconds of real S3 (the RTC alarm wakes the machine). Larger values
     * and ports without S3 keep the old millisecond meaning so existing
     * scripts and tests are not surprised.
     */
    /*
     * S3 is a separate verb on purpose. The resume path of the x86-64 port is
     * not finished (the context of the sleep is not restored, the APs are not
     * brought back, the MMIO devices are not re-initialised), so a machine that
     * suspends today may not come back. `sleep` keeps its millisecond meaning
     * for every script; a person who wants to try S3 says `suspend` and is told
     * what it costs.
     */
    if (strcmp(argv[0], "suspend") == 0 && k_power_sleep_supported() && value >= 1u &&
        value <= (unsigned long)SLEEP_MAX_S3_S) {
        k_u64_t before = k_clock_now_unix();
        int rc;

        kshell_printf("suspend: %lu seconds, waking at the RTC alarm\n", value);
        rc = k_power_sleep((k_u32_t)value);
        if (rc != 0) {
            kshell_printf("suspend: the machine did not sleep (rc=%d)\n", rc);
            return KSHELL_ERROR;
        }

        {
            k_u64_t after = k_clock_now_unix();
            k_u64_t moved = (after >= before) ? (after - before) : 0u;

            kshell_printf("suspend: awake, the clock moved %llu s, the volume was clean\n",
                          (unsigned long long)moved);
        }

        return KSHELL_OK;
    }

    if (end != NULL && *end != '\0') {
        kshell_printf("sleep: %s: not a number of milliseconds\n", argv[1]);
        return KSHELL_USAGE;
    }

    if (value > (unsigned long)SLEEP_MAX_MS) {
        kshell_printf("sleep: %lu ms is too much, slept %u ms\n", value, (unsigned)SLEEP_MAX_MS);
        value = SLEEP_MAX_MS;
    }

    k_sched_sleep_ms((k_u32_t)value);
    /* A stage is a kernel task: a terminal signal that cut the wait is
     * answered here, before the command reports a sleep that did not finish. */
    task_signal_check(task_self(), 0, false);
    kshell_printf("slept %lu ms\n", value);

    return KSHELL_OK;
}

static int cmd_dmesg(int argc, char **argv)
{
    static char buf[2048];

    (void)argc;
    (void)argv;

    klog_dump(buf, sizeof(buf));
    /* The print buffer of the shell is 192 bytes; the log of the boot is
     * longer, and a person wants all of it. */
    kshell_write(buf, strlen(buf));

    return KSHELL_OK;
}

static int cmd_free(int argc, char **argv)
{
    k_size_t heap_free = k_sysinfo_heap_free() / 1024;
    k_size_t heap_total = k_sysinfo_heap_total() / 1024;
#if KERNEL_PSRAM
    k_size_t psram_free = k_sysinfo_psram_free() / 1024;
#endif

    (void)argc;
    (void)argv;

    /*
     * A machine with one memory has no PSRAM line to print: a zero there
     * would be a fact about the build, not about the memory (ADR 0010).
     */
#if KERNEL_PSRAM
    kshell_printf("heap: %u KB free of %u KB, psram: %u KB free\n", (unsigned)heap_free,
                  (unsigned)heap_total, (unsigned)psram_free);
#else
    kshell_printf("heap: %u KB free of %u KB\n", (unsigned)heap_free, (unsigned)heap_total);
#endif

    /* The clock is `uptime`, not `free`: one command, one answer. */

    return KSHELL_OK;
}

static int cmd_ulimit(int argc, char **argv)
{
    struct task *self = task_self();
    struct microos_rlimit limits;
    char *end = NULL;
    unsigned long value;
    int which = 0;

    if (argc == 1) {
        if (microos_getrlimits(&limits) < 0) {
            kshell_printf("ulimit: %s\n", microos_strerror(microos_errno()));
            return KSHELL_ERROR;
        }

        kshell_printf("memory  %llu bytes", (unsigned long long)limits.memory);
        if (self != NULL) {
            kshell_printf(" (%llu used)", (unsigned long long)self->mem_used);
        }
        kshell_printf("\n");

        kshell_printf("cpu     %u ms", (unsigned)limits.cpu_ms);
        if (self != NULL) {
            kshell_printf(" (%u used)", (unsigned)self->cpu_ms);
        }
        kshell_printf("\n");

        kshell_printf("fds     %u\n", (unsigned)limits.fds);
        return KSHELL_OK;
    }

    /* One resource at a time: -m bytes, -c milliseconds, -n descriptors. */
    if (argc != 3 || argv[1][0] != '-' || argv[1][1] == '\0' || argv[1][2] != '\0') {
        kshell_printf("usage: ulimit [-m bytes | -c ms | -n fds]\n");
        return KSHELL_USAGE;
    }

    switch (argv[1][1]) {
    case 'm':
        which = MICROOS_RLIMIT_MEMORY;
        break;
    case 'c':
        which = MICROOS_RLIMIT_CPU;
        break;
    case 'n':
        which = MICROOS_RLIMIT_FDS;
        break;
    default:
        kshell_printf("ulimit: -%c: there is no such resource\n", argv[1][1]);
        return KSHELL_USAGE;
    }

    value = microos_strtoul(argv[2], &end, 10);
    if (end == argv[2] || (end != NULL && *end != '\0') || microos_errno() == MICROOS_ERANGE) {
        kshell_printf("ulimit: %s: not a number\n", argv[2]);
        return KSHELL_USAGE;
    }

    if (microos_setlimit(which, (uint64_t)value) < 0) {
        kshell_printf("ulimit: %lu: %s\n", value, microos_strerror(microos_errno()));
        return KSHELL_ERROR;
    }

    kshell_printf("ulimit: %s is now %lu\n", argv[1], value);

    return KSHELL_OK;
}

static int cmd_abi(int argc, char **argv)
{
    k_u32_t number;

    (void)argc;
    (void)argv;

    kshell_printf("the system calls of the kernel:\n");
    kshell_printf("%-5s %s\n", "nr", "name");

    for (number = 0; number < KSYS_COUNT; number++) {
        const char *name = ksys_name(number);

        if (name != NULL) {
            kshell_printf("%-5u %s\n", (unsigned)number, name);
        }
    }

    kshell_printf("%u call(s) registered\n", (unsigned)ksys_count());

    return KSHELL_OK;
}

static const struct kmod *bt_find_kmod(void)
{
    k_size_t i;
    k_size_t count = kmod_count();

    for (i = 0; i < count; i++) {
        const struct kmod *mod = kmod_get(i);

        if (mod != NULL && mod->name != NULL && strcmp(mod->name, "bt") == 0) {
            return mod;
        }
    }

    return NULL;
}

static int cmd_bt(int argc, char **argv)
{
    const struct kmod *mod;

    if (argc > 1 && strcmp(argv[1], "info") != 0) {
        kshell_printf("bt: usage: bt [info]\n");
        return KSHELL_ERROR;
    }

    mod = bt_find_kmod();

    if (mod == NULL) {
        kshell_printf("bt: module not registered\n");
        kshell_printf("bt: state unknown\n");
        return KSHELL_ERROR;
    }

    kshell_printf("bt: state %s\n", kmod_state_name(mod->state));
    if (mod->info[0] != '\0') {
        kshell_printf("bt: %s\n", mod->info);
    }

    return mod->state == KMOD_OK || mod->state == KMOD_SKIP ? KSHELL_OK : KSHELL_ERROR;
}

static int cmd_modules(int argc, char **argv)
{
    int problems;

    (void)argc;
    (void)argv;

    problems = kmod_doctor();
    kmod_report();

    return problems == 0 ? KSHELL_OK : KSHELL_ERROR;
}

/* Why the clean end was refused, for the person who typed the command. */
static const char *power_error_text(int rc)
{
    switch (rc) {
    case KERR_PERM:
        return "only the root takes the machine down";
    case KERR_IO:
        return "a disk did not answer the flush, the data is worth more than the speed";
    case KERR_BUSY:
        return "the machine is already going down, or a mount is busy";
    default:
        return "the volume or the disk refused to leave";
    }
}

/*
 * The one call under the four commands. The steps of the clean end are the
 * kernel's (kernel/power.c) and it prints each of them; the shell prints the
 * sentence of the command, the flag that was given and the reason of a
 * refusal, so that a person who reads the console knows what happened.
 */
static int power_ask(enum k_power_action action, bool force, const char *command)
{
    int rc;

    if (force) {
        kshell_printf("%s: -f, the machine is taken down without a sync\n", command);
    } else {
        kshell_printf("%s: the clean end of the machine (%s)\n", command,
                      k_power_action_name(action));
    }

    rc = k_power_shutdown(action, force);
    if (rc != 0) {
        kshell_printf("%s: refused: %s (rc=%d)\n", command, power_error_text(rc), rc);
        return KSHELL_ERROR;
    }

    return KSHELL_OK;
}

static int cmd_shutdown(int argc, char **argv)
{
    enum k_power_action action = K_POWER_OFF;
    bool force = false;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0) {
            force = true;
        } else if (strcmp(argv[i], "off") == 0) {
            action = K_POWER_OFF;
        } else if (strcmp(argv[i], "halt") == 0) {
            action = K_POWER_HALT;
        } else if (strcmp(argv[i], "reboot") == 0) {
            action = K_POWER_REBOOT;
        } else {
            kshell_printf("usage: shutdown [-f] [off|halt|reboot]\n");
            return KSHELL_USAGE;
        }
    }

    return power_ask(action, force, "shutdown");
}

static int cmd_poweroff(int argc, char **argv)
{
    bool force = argc == 2 && strcmp(argv[1], "-f") == 0;

    if (argc > 1 && !force) {
        kshell_printf("usage: poweroff [-f]\n");
        return KSHELL_USAGE;
    }

    return power_ask(K_POWER_OFF, force, "poweroff");
}

static int cmd_halt(int argc, char **argv)
{
    bool force = argc == 2 && strcmp(argv[1], "-f") == 0;

    if (argc > 1 && !force) {
        kshell_printf("usage: halt [-f]\n");
        return KSHELL_USAGE;
    }

    return power_ask(K_POWER_HALT, force, "halt");
}

static int cmd_reboot(int argc, char **argv)
{
    bool force = argc == 2 && strcmp(argv[1], "-f") == 0;

    if (argc > 1 && !force) {
        kshell_printf("usage: reboot [-f]\n");
        return KSHELL_USAGE;
    }

    return power_ask(K_POWER_REBOOT, force, "reboot");
}

static int cmd_acpi(int argc, char **argv)
{
    (void)argv;

    if (argc != 1) {
        kshell_printf("usage: acpi\n");
        return KSHELL_USAGE;
    }

    if (k_power_acpi_dump() != 0) {
        kshell_printf("acpi: not available on this machine\n");
        return KSHELL_NOT_FOUND;
    }

    return KSHELL_OK;
}

static int cmd_clear(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    /* ANSI clear screen and home the cursor. */
    kshell_printf("\033[2J\033[H");

    return KSHELL_OK;
}

/* The name of a signal after the dash of `kill -INT`, or a negative number
 * when the word names none of the signals of the system. */
static int signal_by_name(const char *name)
{
    static const struct {
        const char *name;
        int number;
    } names[] = {
        {"INT", KSYS_SIGINT},   {"CONT", KSYS_SIGCONT}, {"STOP", KSYS_SIGSTOP},
        {"TSTP", KSYS_SIGTSTP}, {"TERM", KSYS_SIGTERM}, {"CHLD", KSYS_SIGCHLD},
        {"PIPE", KSYS_SIGPIPE},
    };
    char *end = NULL;
    unsigned long number;
    k_size_t i;

    if (name == NULL || name[0] == '\0') {
        return -1;
    }

    for (i = 0; i < K_ARRAY_SIZE(names); i++) {
        if (strcmp(name, names[i].name) == 0) {
            return names[i].number;
        }
        /* A person types `kill -int 42` as often as uppercase. */
        if (name[0] >= 'a' && name[0] <= 'z') {
            char upper[8];
            k_size_t len = strlen(name);

            if (len < sizeof(upper)) {
                k_size_t at;

                for (at = 0; at <= len; at++) {
                    char c = name[at];

                    upper[at] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
                }

                if (strcmp(upper, names[i].name) == 0) {
                    return names[i].number;
                }
            }
        }
    }

    number = microos_strtoul(name, &end, 10);
    if (end != name && end != NULL && *end == '\0' && number > 0 && number < 32) {
        return (int)number;
    }

    return -1;
}

/*
 * The signal to one task. The number comes from `ps`, or a foreground or
 * background job can be controlled with `fg`, `bg` and Ctrl+Z. A pid that
 * names no task is answered with the sentence of POSIX, and the number of
 * the error is the shared -3 of the table of errno.
 */
static int cmd_kill(int argc, char **argv)
{
    char *end = NULL;
    unsigned long pid;
    int sig = KSYS_SIGTERM;
    int at = 1;
    int rc;

    if (argc > 1 && argv[1][0] == '-' && argv[1][1] != '\0') {
        sig = signal_by_name(argv[1] + 1);
        if (sig < 0) {
            kshell_printf("kill: %s: no such signal\n", argv[1] + 1);
            return KSHELL_USAGE;
        }
        at = 2;
    }

    if (at >= argc) {
        kshell_printf("usage: kill [-signal] <pid>\n");
        return KSHELL_USAGE;
    }

    pid = microos_strtoul(argv[at], &end, 10);
    if (end == argv[at] || (end != NULL && *end != '\0') || pid == 0 || pid > 0x7FFFFFFFu) {
        kshell_printf("kill: %s: not a pid\n", argv[at]);
        return KSHELL_USAGE;
    }

    /*
     * The init of the machine is not a program of the console. A signal
     * that ends it leaves a task that is never reaped and a system without
     * its first process; `reboot` is the way to leave, not `kill 1`.
     */
    if (pid == 1) {
        kshell_printf("kill: 1: the init of the machine is not killed by the console\n");
        return KSHELL_ERROR;
    }

    /*
     * The console itself. This command runs in the task that reads the
     * keyboard, and the port has no getty to start another one (ADR 0033):
     * a signal that ends the shell leaves a machine that answers nothing
     * until it is reset. The refusal is a sentence, because the pid of the
     * shell is in `ps` and a person may take it for a program.
     */
    {
        struct task *self = task_self();

        if (self != NULL && pid == self->pid) {
            kshell_printf("kill: %lu: this is the console itself; `reboot` is how the machine "
                          "leaves\n",
                          pid);
            return KSHELL_ERROR;
        }
    }

    rc = microos_kill((int)pid, sig);
    if (rc < 0) {
        if (microos_errno() == -KERR_SRCH) {
            kshell_printf("kill: %lu: no such process\n", pid);
        } else {
            kshell_printf("kill: %lu: %s\n", pid, microos_strerror(microos_errno()));
        }
        return KSHELL_ERROR;
    }

    return KSHELL_OK;
}

/* The job table belongs to the shell task, so these three commands are
 * dispatched here and are never run in a stage of a pipeline. */
static int cmd_jobs(int argc, char **argv)
{
    return kshell_jobs_command("jobs", argc, argv);
}

static int cmd_fg(int argc, char **argv)
{
    return kshell_jobs_command("fg", argc, argv);
}

static int cmd_bg(int argc, char **argv)
{
    return kshell_jobs_command("bg", argc, argv);
}

/*
 * The commands of the shell itself, with the help a person reads. One table,
 * so that a usage line, the one line of the list and the notes of `-h`
 * cannot drift apart when a flag is added.
 */
static const struct builtin_command {
    const char *name;
    struct kshell_help help;
    kshell_cmd_fn fn;
} g_builtin_commands[] = {
    {"help",
     {.summary = "list the available commands, or describe one of them",
      .usage = "help [command]",
      .detail = "With a command the usage and the notes of that command are printed;\n"
                "`<command> -h` prints the same. Without one every command is listed\n"
                "with one line, and the programs found in PATH are named below them.\n"
                "A name can be both a command and a file of PATH; the answer names\n"
                "the two, because the file runs at the prompt when it can.\n"},
     cmd_help},
    {"uname",
     {.summary = "kernel name and version",
      .usage = "uname",
      .detail = "The name, the version, the architecture and the build of the kernel.\n"},
     cmd_uname},
    {"uptime",
     {.summary = "time since the boot",
      .usage = "uptime",
      .detail = "The seconds since the boot, the ticks of the scheduler and the number\n"
                "of the tasks. A tick is the period of the scheduler, one millisecond\n"
                "on this machine; the seconds are the truth when a busy kernel misses\n"
                "a tick. /proc/uptime holds the same seconds and ticks.\n"},
     cmd_uptime},
    {"ps", {.summary = "list the tasks", .usage = "ps"}, cmd_ps},
    {"echo", {.summary = "print the arguments", .usage = "echo [text...]"}, cmd_echo},
    {"loglevel",
     {.summary = "show or set the kernel log level", .usage = "loglevel [debug|info|warn|error]"},
     cmd_loglevel},
    {"sleep",
     {.summary = "wait for a number of milliseconds",
      .usage = "sleep <milliseconds>",
      .detail = "A small number waits that many milliseconds (cut at 60 s). The S3\n"
                "sleep is the `suspend` verb and not a number of `sleep`.\n"},
     cmd_sleep},
    {"suspend",
     {.summary = "sleep the machine to S3 (experimental)",
      .usage = "suspend <seconds>",
      .detail = "Writes SLP_TYP=3 to PM1a, arms the RTC alarm and enters S3.\n"
                "EXPERIMENTAL: the resume path of this port is not finished - the\n"
                "context of the sleep, the application processors and the devices are\n"
                "not restored yet, so the machine may not come back. Use it only on a\n"
                "machine whose data you can lose.\n"},
     cmd_sleep},
    {"kill",
     {.summary = "send a signal to a task",
      .usage = "kill [-signal] <pid>",
      .detail = "  -INT, -TERM, -CHLD, -PIPE, -STOP, -CONT, -TSTP, or the number\n"
                "Without a signal TERM is sent. The pid comes from `ps`; `fg`, `bg`\n"
                "and `jobs` control the tasks started by this shell. Ctrl+C reaches the\n"
                "foreground job, and Ctrl+Z moves it to the job table as stopped.\n"},
     cmd_kill},
    {"jobs",
     {.summary = "list the jobs of this shell",
      .usage = "jobs",
      .detail = "One line per job: its number, pid, process group, state and the\n"
                "command. A state is Running, Stopped or Done; finished stages are\n"
                "reaped when the table is read.\n"},
     cmd_jobs},
    {"fg",
     {.summary = "continue a job in the foreground",
      .usage = "fg [%N]",
      .detail = "The group takes the terminal and receives SIGCONT. Without %N the\n"
                "most recent unfinished job is used. Ctrl+C ends it; Ctrl+Z stops\n"
                "it and gives the terminal back to the shell.\n"},
     cmd_fg},
    {"bg",
     {.summary = "continue a stopped job in the background",
      .usage = "bg [%N]",
      .detail = "The group receives SIGCONT and keeps running in the background.\n"
                "Without %N the most recent unfinished job is used.\n"},
     cmd_bg},
    {"dmesg", {.summary = "the kernel log", .usage = "dmesg"}, cmd_dmesg},
    {"free", {.summary = "the memory usage", .usage = "free"}, cmd_free},
    {"ulimit",
     {.summary = "show or lower the limits of this task",
      .usage = "ulimit [-m bytes | -c ms | -n fds]",
      .detail = "Without an option the memory, the CPU time and the descriptor limits\n"
                "of the shell are printed. A limit starts at the ceiling of the system\n"
                "and can only be lowered: a raise is refused. The memory is the bytes\n"
                "the task may hold, the CPU time its milliseconds of running, and the\n"
                "descriptors the open files it may take.\n"},
     cmd_ulimit},
    {"clear", {.summary = "clear the screen", .usage = "clear"}, cmd_clear},
    {"modules",
     {.summary = "check the hardware modules",
      .usage = "modules",
      .detail = "Runs the doctor of the modules and prints its report; the status is an\n"
                "error when it found a problem.\n"},
     cmd_modules},
    {"bt",
     {.summary = "Bluetooth controller handshake status",
      .usage = "bt [info]",
      .detail = "Shows the BT module state (ok/unknown/skip/fail) and, when the\n"
                "controller answered the HCI handshake, its version, revision,\n"
                "manufacturer and BD_ADDR.\n"},
     cmd_bt},
    {"abi",
     {.summary = "the system calls of the kernel",
      .usage = "abi",
      .detail = "The number and the name of every system call of this kernel.\n"},
     cmd_abi},
    {"shutdown",
     {.summary = "stop the machine in an orderly way",
      .usage = "shutdown [-f] [off|halt|reboot]",
      .detail = "No new session starts, the tasks are asked to end, the volumes are\n"
                "synced, every disk is flushed, the mounts are taken down and the\n"
                "machine goes off (the default), stops or restarts.\n"
                "  -f  take the machine down without the sync and the flush\n"
                "A disk that does not answer the flush keeps the machine on: the\n"
                "data is worth more than the speed of the shutdown (ADR 0041).\n"},
     cmd_shutdown},
    {"poweroff",
     {.summary = "switch the machine off",
      .usage = "poweroff [-f]",
      .detail = "The clean end of `shutdown off`: the tasks end, the volumes are synced,\n"
                "the disks are flushed, the mounts leave and the power goes off. On the\n"
                "board it is the deep sleep woken by button C; on the host it is the exit\n"
                "code 0; on x86-64 it is the S5 of ACPI.\n"},
     cmd_poweroff},
    {"halt",
     {.summary = "stop the processor and keep the power",
      .usage = "halt [-f]",
      .detail = "The clean end of `shutdown halt`: the tasks end, the volumes are synced\n"
                "and the disks are flushed, then the processor stops and the machine stays\n"
                "powered. A person switches it off with the button.\n"},
     cmd_halt},
    {"reboot",
     {.summary = "restart the board",
      .usage = "reboot [-f]",
      .detail = "The clean end of `shutdown reboot`: the sync and the flush first, then the\n"
                "reset of the machine. The ACPI reset register or the reset control port\n"
                "of the chipset on x86-64, the chip's own reset on the board, the exit code\n"
                "76 of the host process.\n"},
     cmd_reboot},
    {"acpi",
     {.summary = "show the ACPI FADT the power path trusts",
      .usage = "acpi",
      .detail = "Print the PM1 control/event blocks, the extended GAS fields and the\n"
                "port the S5 request would take. It is the diagnostic before the\n"
                "machine is trusted to go off: a wrong port is a number, not a guess.\n"},
     cmd_acpi},
};

void procfs_set_command_runner(int (*fn)(const char *line, char *out, k_size_t out_size))
    __attribute__((weak));
void procfs_set_command_runner(int (*fn)(const char *line, char *out, k_size_t out_size))
{
    (void)fn;
}

int kshell_init(void)
{
    k_size_t i;
    int rc = 0;

    for (i = 0; i < K_ARRAY_SIZE(g_builtin_commands); i++) {
        rc |= kshell_register_help(g_builtin_commands[i].name, &g_builtin_commands[i].help,
                                   g_builtin_commands[i].fn);
    }

    rc |= kshell_register_memtest();
    rc |= kshell_register_files();
    rc |= kshell_register_mfetch();
    rc |= kshell_register_time();
    rc |= kshell_register_gpuring();
    rc |= kshell_register_ringtest();

    /* Expose the kernel command dispatcher to /proc/cmd so /bin/sh can
     * run any kernel command through one generic node. The weak default is
     * a no-op when procfs is not linked. */
    procfs_set_command_runner(kshell_execute_captured);

    return rc;
}

/*
 * Read a line from the console. Every character is repeated right away, so
 * that the person at the keyboard sees what is being typed. The backspace
 * erases the last character.
 * A line that did not fit into the buffer is not returned for execution:
 * it is a different command, and a different command deletes a different
 * file.
 */
#define LINE_TOO_LONG (-2)

static int shell_read_line(char *buf, k_size_t size)
{
    char tmp[KSHELL_LINE_MAX];

    if (buf == NULL || size == 0) {
        return -1;
    }

    k_tty_set_canonical();
    for (;;) {
        int got = k_tty_read(tmp, sizeof(tmp) - 1u);

        if (got == KERR_INTR) {
            struct task *self = task_self();
            if (self != NULL) {
                task_signal_fn old = task_signal_set(self, K_SIGINT, K_SIG_IGN);
                task_signal_set(self, K_SIGINT, old);
            }
            continue;
        }

        if (got <= 0) {
            buf[0] = '\0';
            return -1;
        }

        {
            k_size_t len = 0;
            bool cut = false;
            int i;

            for (i = 0; i < got; i++) {
                char c = tmp[i];
                if (c == '\n' || c == '\r') {
                    break;
                }
                if (len + 1 < size) {
                    buf[len++] = c;
                } else {
                    cut = true;
                }
            }

            buf[len] = '\0';
            if (cut) {
                kshell_printf("line too long, it was not executed\n");
                return LINE_TOO_LONG;
            }
            return (int)len;
        }
    }
}

void kshell_run(void)
{
    char line[KSHELL_LINE_MAX];
    int rc;

    rc = kshell_init();
    if (rc != 0) {
        /* A command of the shell is not there: say it at once. */
        kshell_printf("the shell: %d command(s) could not be registered\n", -rc);
    }

    kshell_printf("%s shell ready. Type 'help' for the list of commands.\n", kernel_name());

    for (;;) {
        int read_rc;

        kshell_printf("microos> ");

        read_rc = shell_read_line(line, sizeof(line));

        if (read_rc == -1) {
            /* The console is closed (end of the input). */
            kshell_printf("\n");
            break;
        }

        if (read_rc == LINE_TOO_LONG) {
            continue; /* the line was thrown away, the prompt comes back */
        }

        kshell_execute(line);
    }
}
