/*
 * Micro OS — the proof that an orphan is a child of init.
 *
 * The program forks. The child reads its parent before the parent leaves,
 * sleeps long enough for the parent to end, and reads its parent again: the
 * first answer is the pid of the parent that made it, the second is 1,
 * because the kernel hands an orphan to init when its parent exits. The
 * parent leaves early so the shell gets its prompt back and the smoke can
 * read the lines the child prints after it.
 */
#include "prog.h"

static void put_u(const char *label, unsigned long value)
{
    prog_puts(label);
    prog_put_dec(value);
    prog_puts("\n");
}

static int read_file(const char *path, char *buf, unsigned long size)
{
    long fd = prog_open(path, KSYS_O_RDONLY);
    long n = 0;
    long got;

    if (fd < 0 || size == 0) {
        if (fd >= 0) {
            prog_close((int)fd);
        }
        return -1;
    }

    while ((unsigned long)n + 1 < size) {
        got = prog_read((int)fd, buf + n, size - 1 - (unsigned long)n);
        if (got < 0) {
            prog_close((int)fd);
            return -1;
        }
        if (got == 0) {
            break;
        }
        n += got;
    }

    buf[n] = '\0';
    prog_close((int)fd);
    return (int)n;
}

static int ps_ppid_of(long pid, long *ppid)
{
    char buf[4096];
    char *p;

    if (read_file("/proc/tasks", buf, sizeof(buf)) < 0) {
        return -1;
    }

    p = buf;
    while (*p != '\0') {
        long row_pid = 0;
        long row_ppid = 0;
        char *end;

        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (*p < '0' || *p > '9') {
            while (*p != '\0' && *p != '\n') {
                p++;
            }
            continue;
        }

        row_pid = 0;
        while (*p >= '0' && *p <= '9') {
            row_pid = row_pid * 10 + (*p - '0');
            p++;
        }
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        row_ppid = 0;
        end = p;
        while (*end >= '0' && *end <= '9') {
            row_ppid = row_ppid * 10 + (*end - '0');
            end++;
        }
        if (end != p) {
            p = end;
        }
        if (row_pid == pid) {
            *ppid = row_ppid;
            return 0;
        }
        while (*p != '\0' && *p != '\n') {
            p++;
        }
    }

    return -1;
}

int orphan_main(int argc, char *const argv[])
{
    long child;
    long parent_pid;
    long self_ppid;
    long before;
    long after;
    long ps_ppid = -1;

    (void)argc;
    (void)argv;

    parent_pid = prog_getpid();
    self_ppid = prog_getppid();
    put_u("ORPHAN: parent pid ", (unsigned long)parent_pid);
    put_u("ORPHAN: self ppid ", (unsigned long)self_ppid);

    if (ps_ppid_of(parent_pid, &ps_ppid) == 0) {
        put_u("ORPHAN: self ppid_in_ps ", (unsigned long)ps_ppid);
    } else {
        prog_puts("ORPHAN: self ppid_in_ps missing\n");
    }

    child = prog_fork();
    if (child < 0) {
        prog_puts("ORPHAN: fork failed\n");
        prog_exit(1);
        return 1;
    }

    if (child == 0) {
        /*
         * The child: before the parent ends its ppid is the parent. After
         * the parent ends the kernel reparents the child to init, so the
         * same question has a different answer.
         */
        before = prog_getppid();
        put_u("ORPHAN: child pid ", (unsigned long)prog_getpid());
        put_u("ORPHAN: before ppid ", (unsigned long)before);

        /* Give the parent time to leave and the kernel time to reparent. */
        prog_sleep(1500);

        after = prog_getppid();
        put_u("ORPHAN: after ppid ", (unsigned long)after);

        /*
         * Stay alive so the smoke can run `ps` and see this task as a
         * child of init in the table of the tasks.
         */
        prog_sleep(5000);

        prog_exit(after == 1 ? 0 : 1);
        return 0;
    }

    put_u("ORPHAN: forked child ", (unsigned long)child);

    /*
     * The parent leaves before the child reads its ppid the second time.
     * The shell waits for this process, so returning here gives the prompt
     * back while the child is still running.
     */
    prog_sleep(300);
    prog_exit(0);
    return 0;
}
