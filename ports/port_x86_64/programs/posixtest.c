/*
 * Micro OS — the POSIX behaviour gate (3.1 #1).
 *
 * Each subcommand checks behaviour, not just symbol presence. The gate
 * (tools/x86_libc_posix_smoke.py) runs them in QEMU and looks for the
 * PASS/FAIL lines.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

static int g_fail = 0;

static void ok(const char *name)
{
    printf("PASS %s\n", name);
}

static void bad(const char *name, const char *why)
{
    printf("FAIL %s: %s (errno=%d)\n", name, why, errno);
    g_fail++;
}

static void badf(const char *name, const char *fmt, long a, long b)
{
    printf("FAIL %s: ", name);
    printf(fmt, a, b);
    printf(" (errno=%d)\n", errno);
    g_fail++;
}

static int write_all(const char *path, const void *buf, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ssize_t w;
    if (fd < 0)
        return -1;
    w = write(fd, buf, len);
    if (close(fd) < 0)
        return -1;
    return (w == (ssize_t)len) ? 0 : -1;
}

static void cmd_stat(void)
{
    struct stat st;
    struct stat fst;
    int fd;
    const char *p = "/tmp/pt_stat";
    const char *msg = "hello";

    unlink(p);
    if (write_all(p, msg, 5) != 0) {
        bad("stat.setup", "write");
        return;
    }

    memset(&st, 0xAA, sizeof(st));
    if (stat(p, &st) != 0) {
        bad("stat.call", "stat failed");
    } else {
        if (S_ISREG(st.st_mode))
            ok("stat.type_regular");
        else
            bad("stat.type_regular", "not regular");
        if (st.st_size == 5)
            ok("stat.size");
        else
            badf("stat.size", "size=%ld want=%ld", st.st_size, 5);
        if (st.st_mtime != 0)
            ok("stat.mtime_nonzero");
        else
            bad("stat.mtime_nonzero", "zero");
        if (st.st_ctime != 0)
            ok("stat.ctime_nonzero");
        else
            bad("stat.ctime_nonzero", "zero");
        if (st.st_nlink >= 1)
            ok("stat.nlink");
        else
            bad("stat.nlink", "zero");
    }

    fd = open(p, O_RDONLY);
    if (fd < 0) {
        bad("fstat.open", "open");
        return;
    }
    memset(&fst, 0xBB, sizeof(fst));
    if (fstat(fd, &fst) != 0) {
        bad("fstat.call", "fstat failed");
    } else {
        if (S_ISREG(fst.st_mode))
            ok("fstat.type_regular");
        else
            bad("fstat.type_regular", "not regular");
        if (fst.st_size == 5)
            ok("fstat.size");
        else
            badf("fstat.size", "size=%ld want=%ld", fst.st_size, 5);
        if (fst.st_mtime == st.st_mtime)
            ok("fstat.mtime_match");
        else
            bad("fstat.mtime_match", "differs from stat");
        if (fst.st_ino == st.st_ino && st.st_ino != 0)
            ok("fstat.ino_match");
        else
            bad("fstat.ino_match", "ino mismatch/zero");
    }
    close(fd);

    /* mtime changes after write */
    {
        struct stat before, after;
        if (stat(p, &before) != 0) {
            bad("stat.mtime_before", "stat");
            return;
        }
        sleep(2);
        fd = open(p, O_WRONLY | O_APPEND);
        if (fd < 0) {
            bad("stat.reopen", "open");
            return;
        }
        write(fd, "!", 1);
        close(fd);
        if (stat(p, &after) != 0) {
            bad("stat.after", "stat");
            return;
        }
        if (after.st_size == 6)
            ok("stat.size_after_write");
        else
            badf("stat.size_after_write", "size=%ld want=%ld", after.st_size, 6);
        if (after.st_mtime >= before.st_mtime && after.st_mtime != 0)
            ok("stat.mtime_updates");
        else
            bad("stat.mtime_updates", "mtime did not advance");
        /* stronger: it should actually change after sleep(2) */
        if (after.st_mtime != before.st_mtime)
            ok("stat.mtime_changed");
        else
            bad("stat.mtime_changed", "same second (sleeped)");
    }

    /* fstat after write */
    {
        struct stat after2;
        fd = open(p, O_RDONLY);
        if (fd < 0) {
            bad("fstat.after_open", "open");
            return;
        }
        if (fstat(fd, &after2) != 0)
            bad("fstat.after", "fstat");
        else if (after2.st_size == 6)
            ok("fstat.size_after_write");
        else
            badf("fstat.size_after_write", "size=%ld want=%ld", after2.st_size, 6);
        close(fd);
    }
    unlink(p);
}

static void cmd_utime(void)
{
    const char *p = "/tmp/pt_utime";
    struct utimbuf ut;
    struct stat st;
    int fd;
    struct timespec ts[2];

    unlink(p);
    if (write_all(p, "x", 1) != 0) {
        bad("utime.setup", "write");
        return;
    }

    ut.actime = 1000;
    ut.modtime = 2000;
    if (utime(p, &ut) != 0) {
        bad("utime.call", "utime failed");
    } else {
        if (stat(p, &st) != 0)
            bad("utime.stat", "stat failed");
        else {
            if (st.st_mtime == 2000)
                ok("utime.mtime");
            else
                badf("utime.mtime", "mtime=%ld want=%ld", st.st_mtime, 2000);
            if (st.st_atime == 2000 || st.st_atime == 1000)
                ok("utime.atime_field");
            else
                badf("utime.atime_field", "atime=%ld want=1000or2000", st.st_atime, 0);
        }
    }

    /* utime(path, NULL) sets current time */
    ut.actime = 500;
    ut.modtime = 500;
    if (utime(p, &ut) != 0) {
        bad("utime.set500", "utime failed");
    } else {
        if (utime(p, NULL) != 0)
            bad("utime.null", "utime NULL failed");
        else {
            if (stat(p, &st) != 0)
                bad("utime.null_stat", "stat failed");
            else if (st.st_mtime != 500)
                ok("utime.null_changed");
            else
                bad("utime.null_changed", "mtime still 500");
        }
    }

    /* futimens */
    fd = open(p, O_RDWR);
    if (fd < 0) {
        bad("futimens.open", "open");
        return;
    }
    ts[0].tv_sec = 3000;
    ts[0].tv_nsec = 0;
    ts[1].tv_sec = 4000;
    ts[1].tv_nsec = 0;
    if (futimens(fd, ts) != 0) {
        bad("futimens.call", "futimens failed");
    } else {
        if (fstat(fd, &st) != 0)
            bad("futimens.fstat", "fstat failed");
        else if (st.st_mtime == 4000)
            ok("futimens.mtime");
        else
            badf("futimens.mtime", "mtime=%ld want=%ld", st.st_mtime, 4000);
    }
    close(fd);

    /* futimens on path via utimensat? not required but nice; skip if absent */
    unlink(p);
}

static int has_name(const char *names[], int n, const char *want)
{
    int i;
    for (i = 0; i < n; i++)
        if (strcmp(names[i], want) == 0)
            return 1;
    return 0;
}

static void cmd_dir(void)
{
    DIR *d;
    struct dirent *de;
    const char *names[64];
    char buf[64][64];
    int n = 0;
    int saw_dot = 0, saw_dotdot = 0;
    int pass2 = 0;

    mkdir("/tmp/pt_dir", 0755);
    write_all("/tmp/pt_dir/a.txt", "a", 1);
    write_all("/tmp/pt_dir/b.txt", "b", 1);
    write_all("/tmp/pt_dir/c.txt", "c", 1);

    d = opendir("/tmp/pt_dir");
    if (d == NULL) {
        bad("dir.opendir", "opendir failed");
        return;
    }
    ok("dir.opendir");

    while ((de = readdir(d)) != NULL && n < 64) {
        size_t l = strlen(de->d_name);
        if (l >= sizeof(buf[0]))
            l = sizeof(buf[0]) - 1;
        memcpy(buf[n], de->d_name, l);
        buf[n][l] = '\0';
        names[n] = buf[n];
        if (strcmp(de->d_name, ".") == 0)
            saw_dot = 1;
        if (strcmp(de->d_name, "..") == 0)
            saw_dotdot = 1;
        n++;
    }
    if (saw_dot)
        ok("dir.has_dot");
    else
        bad("dir.has_dot", "missing .");
    if (saw_dotdot)
        ok("dir.has_dotdot");
    else
        bad("dir.has_dotdot", "missing ..");
    if (has_name(names, n, "a.txt"))
        ok("dir.has_a");
    else
        bad("dir.has_a", "missing a.txt");
    if (has_name(names, n, "b.txt"))
        ok("dir.has_b");
    else
        bad("dir.has_b", "missing b.txt");
    if (has_name(names, n, "c.txt"))
        ok("dir.has_c");
    else
        bad("dir.has_c", "missing c.txt");

    /* repeat pass */
    rewinddir(d);
    {
        int saw_a = 0;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, "a.txt") == 0)
                saw_a = 1;
            pass2++;
        }
        if (saw_a)
            ok("dir.rewind_saw_a");
        else
            bad("dir.rewind_saw_a", "missing a.txt on rewind");
        if (pass2 == n)
            ok("dir.rewind_count");
        else
            badf("dir.rewind_count", "count=%ld want=%ld", pass2, n);
    }

    if (closedir(d) == 0)
        ok("dir.closedir");
    else
        bad("dir.closedir", "closedir failed");

    /* cleanup */
    unlink("/tmp/pt_dir/a.txt");
    unlink("/tmp/pt_dir/b.txt");
    unlink("/tmp/pt_dir/c.txt");
    rmdir("/tmp/pt_dir");
}

static int sorted_strings(char **v, size_t n)
{
    size_t i;
    for (i = 1; i < n; i++) {
        if (strcmp(v[i - 1], v[i]) > 0)
            return 0;
    }
    return 1;
}

static void cmd_glob(void)
{
    glob_t g;
    int rc;
    char **p;
    size_t i;

    mkdir("/tmp/pt_glob", 0755);
    write_all("/tmp/pt_glob/a1.txt", "1", 1);
    write_all("/tmp/pt_glob/a2.txt", "2", 1);
    write_all("/tmp/pt_glob/b1.txt", "3", 1);
    write_all("/tmp/pt_glob/.hid", "h", 1);

    memset(&g, 0, sizeof(g));
    rc = glob("/tmp/pt_glob/*.txt", 0, NULL, &g);
    if (rc != 0) {
        bad("glob.star.rc", "glob failed");
    } else {
        if (g.gl_pathc == 3)
            ok("glob.star.count");
        else
            badf("glob.star.count", "count=%ld want=%ld", (long)g.gl_pathc, 3);
        if (g.gl_pathc > 0 && sorted_strings(g.gl_pathv, g.gl_pathc))
            ok("glob.star.sorted");
        else
            bad("glob.star.sorted", "not sorted");
        /* no hidden */
        {
            int hid = 0;
            for (i = 0; i < g.gl_pathc; i++)
                if (strstr(g.gl_pathv[i], ".hid"))
                    hid = 1;
            if (!hid)
                ok("glob.star.nohidden");
            else
                bad("glob.star.nohidden", "hidden matched");
        }
        globfree(&g);
    }

    memset(&g, 0, sizeof(g));
    rc = glob("/tmp/pt_glob/a?.txt", 0, NULL, &g);
    if (rc != 0) {
        bad("glob.q.rc", "glob failed");
    } else {
        if (g.gl_pathc == 2)
            ok("glob.q.count");
        else
            badf("glob.q.count", "count=%ld want=%ld", (long)g.gl_pathc, 2);
        globfree(&g);
    }

    memset(&g, 0, sizeof(g));
    rc = glob("/tmp/pt_glob/[a-z]1.txt", 0, NULL, &g);
    if (rc != 0) {
        bad("glob.class.rc", "glob failed");
    } else {
        if (g.gl_pathc == 2)
            ok("glob.class.count");
        else
            badf("glob.class.count", "count=%ld want=%ld", (long)g.gl_pathc, 2);
        /* should include a1 and b1 */
        {
            int a1 = 0, b1 = 0;
            for (i = 0; i < g.gl_pathc; i++) {
                if (strstr(g.gl_pathv[i], "a1.txt"))
                    a1 = 1;
                if (strstr(g.gl_pathv[i], "b1.txt"))
                    b1 = 1;
            }
            if (a1 && b1)
                ok("glob.class.names");
            else
                bad("glob.class.names", "wrong names");
        }
        globfree(&g);
    }

    /* cleanup */
    unlink("/tmp/pt_glob/a1.txt");
    unlink("/tmp/pt_glob/a2.txt");
    unlink("/tmp/pt_glob/b1.txt");
    unlink("/tmp/pt_glob/.hid");
    rmdir("/tmp/pt_glob");
    (void)p;
}

static void cmd_mmap(void)
{
    const char *p = "/tmp/pt_mmap";
    char buf[64];
    int fd;
    void *map;
    size_t len = 4096;
    char *page;

    /* prepare file */
    fd = open(p, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        bad("mmap.setup_open", "open");
        return;
    }
    {
        char zero[4096];
        memset(zero, 'A', sizeof(zero));
        if (write(fd, zero, sizeof(zero)) != (ssize_t)sizeof(zero)) {
            bad("mmap.setup_write", "write");
            close(fd);
            return;
        }
    }
    close(fd);

    /* MAP_SHARED */
    fd = open(p, O_RDWR);
    if (fd < 0) {
        bad("mmap.open_shared", "open");
        return;
    }
    map = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        bad("mmap.map_shared", "mmap failed");
        close(fd);
        return;
    }
    ok("mmap.map_shared");
    page = (char *)map;
    if (page[0] == 'A')
        ok("mmap.shared_read");
    else
        bad("mmap.shared_read", "wrong content");
    page[0] = 'Z';
    page[1] = 'Y';
    if (msync(map, len) != 0)
        bad("mmap.msync_shared", "msync failed");
    else
        ok("mmap.msync_shared");
    if (munmap(map, len) != 0)
        bad("mmap.munmap_shared", "munmap failed");
    else
        ok("mmap.munmap_shared");
    close(fd);

    memset(buf, 0, sizeof(buf));
    fd = open(p, O_RDONLY);
    if (fd < 0) {
        bad("mmap.open_check", "open");
        return;
    }
    if (read(fd, buf, 4) < 2) {
        bad("mmap.readback", "read");
        close(fd);
        return;
    }
    close(fd);
    if (buf[0] == 'Z' && buf[1] == 'Y')
        ok("mmap.shared_visible");
    else
        bad("mmap.shared_visible", "file not updated");

    /* MAP_PRIVATE */
    fd = open(p, O_RDWR);
    if (fd < 0) {
        bad("mmap.open_private", "open");
        return;
    }
    map = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        bad("mmap.map_private", "mmap failed");
        close(fd);
        return;
    }
    ok("mmap.map_private");
    page = (char *)map;
    page[0] = 'P';
    if (msync(map, len) != 0) {
        /* msync on private may be implementation-defined; don't hard fail, but record */
        printf("INFO mmap.msync_private rc=errno %d\n", errno);
    } else {
        ok("mmap.msync_private");
    }
    if (munmap(map, len) != 0)
        bad("mmap.munmap_private", "munmap failed");
    else
        ok("mmap.munmap_private");
    close(fd);

    memset(buf, 0, sizeof(buf));
    fd = open(p, O_RDONLY);
    if (fd < 0) {
        bad("mmap.open_check2", "open");
        return;
    }
    read(fd, buf, 4);
    close(fd);
    if (buf[0] == 'Z')
        ok("mmap.private_not_visible");
    else
        badf("mmap.private_not_visible", "got=%ld want=%ld", buf[0], 'Z');

    unlink(p);
}

static void check_str(const char *name, const char *got, const char *want)
{
    if (strcmp(got, want) == 0)
        ok(name);
    else {
        printf("FAIL %s: got=[%s] want=[%s]\n", name, got, want);
        g_fail++;
    }
}

static void cmd_printf(void)
{
    char buf[128];

    snprintf(buf, sizeof(buf), "%zu", (size_t)42);
    check_str("printf.zu", buf, "42");

    snprintf(buf, sizeof(buf), "%zu", (size_t)0);
    check_str("printf.zu_zero", buf, "0");

    snprintf(buf, sizeof(buf), "%lld", (long long)-1234567890123LL);
    check_str("printf.lld_neg", buf, "-1234567890123");

    snprintf(buf, sizeof(buf), "%lld", (long long)1234567890123LL);
    check_str("printf.lld_pos", buf, "1234567890123");

    snprintf(buf, sizeof(buf), "%10s", "hi");
    check_str("printf.s_width", buf, "        hi");

    snprintf(buf, sizeof(buf), "%-10s!", "hi");
    check_str("printf.s_lalign", buf, "hi        !");

    snprintf(buf, sizeof(buf), "%.3s", "hello");
    check_str("printf.s_prec", buf, "hel");

    snprintf(buf, sizeof(buf), "%8.3s", "hello");
    check_str("printf.s_width_prec", buf, "     hel");

    snprintf(buf, sizeof(buf), "%x", 0x2a);
    check_str("printf.x", buf, "2a");

    snprintf(buf, sizeof(buf), "%X", 0x2a);
    check_str("printf.X", buf, "2A");

    snprintf(buf, sizeof(buf), "%o", 0755);
    check_str("printf.o", buf, "755");

    snprintf(buf, sizeof(buf), "%d", -42);
    check_str("printf.d_neg", buf, "-42");

    snprintf(buf, sizeof(buf), "%+d", 42);
    check_str("printf.d_plus", buf, "+42");

    snprintf(buf, sizeof(buf), "%05d", -7);
    check_str("printf.d_zero_pad", buf, "-0007");

    snprintf(buf, sizeof(buf), "%u", 3000000000u);
    check_str("printf.u", buf, "3000000000");
}

static void check_err(int code, const char *label)
{
    char name[64];
    const char *s = strerror(code);
    snprintf(name, sizeof(name), "strerror.%s.notnull", label);
    if (s == NULL) {
        bad(name, "NULL");
        return;
    }
    ok(name);
    snprintf(name, sizeof(name), "strerror.%s.nonempty", label);
    if (s[0] == '\0') {
        bad(name, "empty");
        return;
    }
    ok(name);
    snprintf(name, sizeof(name), "strerror.%s.known", label);
    if (strncmp(s, "unknown error", 13) == 0) {
        bad(name, s);
        return;
    }
    ok(name);
}

static void cmd_strerror(void)
{
    check_err(ENOENT, "ENOENT");
    check_err(EINVAL, "EINVAL");
    check_err(EACCES, "EACCES");
    check_err(EBADF, "EBADF");
    check_err(ENOSYS, "ENOSYS");
    check_err(EEXIST, "EEXIST");
    check_err(ENOTDIR, "ENOTDIR");
    check_err(EISDIR, "EISDIR");
    check_err(ENOMEM, "ENOMEM");
    check_err(EPERM, "EPERM");
    check_err(EFAULT, "EFAULT");
    check_err(ENOTEMPTY, "ENOTEMPTY");
    check_err(ERANGE, "ERANGE");
    check_err(EIO, "EIO");
    check_err(ESPIPE, "ESPIPE");
    check_err(ENOSPC, "ENOSPC");
    check_err(0, "0");

    /* specific content */
    {
        const char *s = strerror(ENOENT);
        if (strstr(s, "no such") != NULL || strstr(s, "ENOENT") != NULL)
            ok("strerror.ENOENT.text");
        else {
            printf("FAIL strerror.ENOENT.text: got=[%s]\n", s);
            g_fail++;
        }
    }
    {
        const char *s = strerror(EINVAL);
        if (strstr(s, "invalid") != NULL || strstr(s, "EINVAL") != NULL)
            ok("strerror.EINVAL.text");
        else {
            printf("FAIL strerror.EINVAL.text: got=[%s]\n", s);
            g_fail++;
        }
    }
}

static void usage(void)
{
    printf("usage: posixtest stat|utime|dir|glob|mmap|printf|strerror|all\n");
}

int main(int argc, char **argv)
{
    const char *cmd = (argc > 1) ? argv[1] : "all";

    mkdir("/tmp", 0755);

    if (strcmp(cmd, "stat") == 0)
        cmd_stat();
    else if (strcmp(cmd, "utime") == 0)
        cmd_utime();
    else if (strcmp(cmd, "dir") == 0)
        cmd_dir();
    else if (strcmp(cmd, "glob") == 0)
        cmd_glob();
    else if (strcmp(cmd, "mmap") == 0)
        cmd_mmap();
    else if (strcmp(cmd, "printf") == 0)
        cmd_printf();
    else if (strcmp(cmd, "strerror") == 0)
        cmd_strerror();
    else if (strcmp(cmd, "all") == 0) {
        cmd_stat();
        cmd_utime();
        cmd_dir();
        cmd_glob();
        cmd_mmap();
        cmd_printf();
        cmd_strerror();
    } else {
        usage();
        return 2;
    }

    if (g_fail == 0) {
        printf("POSIXTEST_OK\n");
        return 0;
    }
    printf("POSIXTEST_FAIL %d\n", g_fail);
    return 1;
}
