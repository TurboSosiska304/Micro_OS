/*
 * Micro OS — the procfs.
 *
 * A virtual filesystem with the information about the system: the version of
 * the kernel, the time since the boot, the memory and the list of the tasks.
 * The files are generated when they are read, they are not stored anywhere.
 *
 *   /proc/version     the version of the kernel
 *   /proc/uptime      the time since the boot
 *   /proc/stat        the time each core has spent idle
 *   /proc/meminfo     the memory of the system
 *   /proc/tasks       the list of the tasks
 *   /proc/sessions    the sessions of the terminals (who)
 *   /proc/modules     the state of the modules
 *   /proc/kmsg        the ring of the log of the kernel, the newest last
 *   /proc/gpu         the display controller the port found
 *   /proc/acpi        the ACPI FADT the power path trusts
 *   /proc/wifi        the wireless radio the port found
 *   /proc/net         the network modules that are present
 *   /proc/self/       the task that reads the file
 *   /proc/<pid>/      the task with this number
 */
#include "procfs/procfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/blockdev.h"
#include "kernel/board.h"
#include "kernel/config.h"
#include "kernel/cpu.h"
#include "kernel/kmm.h"
#include "kernel/kmod.h"
#include "kernel/log.h"
#include "kernel/sched.h"
#include "kernel/sysinfo.h"
#include "kernel/task.h"
#include "kernel/version.h"
#include "kernel/vfs.h"

/*
 * Diagnostics that belong to a port: a GPU line, the state of the 8265, the
 * name of the network device. The port provides a formatter when it has one;
 * a build that has no such device links no formatter and the file answers that
 * there is nothing to report. A weak reference keeps the procfs portable.
 */
extern const char *port_x86_64_gpu_format(char *buf, k_size_t size) __attribute__((weak));
extern const char *port_x86_64_acpi_format(char *buf, k_size_t size) __attribute__((weak));
extern const char *port_x86_64_wifi_format(char *buf, k_size_t size) __attribute__((weak));
extern const char *port_x86_64_wifi_trace_format(char *buf, k_size_t size) __attribute__((weak));
extern const char *port_x86_64_wifi_ctl(const char *cmd, char *buf, k_size_t size)
    __attribute__((weak));

#define PROCFS_TEXT_MAX 4096
#define PROC_NAME_MAX 32

struct proc_file {
    const char *name;
    /* The task the file belongs to (0 for the files of the root). */
    int (*read)(char *buf, k_size_t size, k_u32_t pid);
    int (*write)(const char *buf, k_size_t size);
};

/*
 * The generic command door: /proc/cmd writes a command line and the kernel
 * runs it through the same dispatcher as the console. A userspace wrapper
 * uses this so that any kernel command is callable from /bin/sh without
 * duplicating the command logic. The runner is registered by kshell at init.
 */
static int (*g_cmd_runner)(const char *line, char *out, k_size_t out_size);

void procfs_set_command_runner(int (*fn)(const char *line, char *out, k_size_t out_size))
{
    g_cmd_runner = fn;
}

/*
 * The context of an open file: the file of the table and the task it
 * belongs to. Both are resolved once, when the file is opened, and kept in
 * the private data of the descriptor. A global would mix the files of two
 * tasks that open them at the same time.
 */
struct procfs_open {
    const struct proc_file *file;
    k_u32_t pid;
    /* The text of the directory an open of a directory names; a file of
     * procfs has it empty. The batch of `readdir` is built from the listing
     * of this path and the position of the descriptor. */
    char path[PROC_NAME_MAX];
};

/* --- the files of the root --- */

static int read_version(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    return snprintf(buf, size, "%s %s (%s)\n", kernel_name(), kernel_version(), kernel_build_id());
}

static int read_uptime(char *buf, k_size_t size, k_u32_t pid)
{
    k_u64_t ms;
    k_u32_t ticks;

    K_UNUSED(pid);

    ms = k_sched_uptime_ms();
    ticks = k_sched_ticks();

    /* The same words as `uptime` of the shell, without the count of the
     * tasks: seconds, then ticks, and a plural that matches the number. */
    return snprintf(buf, size, "up %llu s, %u %s\n", (unsigned long long)(ms / 1000),
                    (unsigned)ticks, ticks == 1 ? "tick" : "ticks");
}

static int read_stat(char *buf, k_size_t size, k_u32_t pid)
{
    k_u32_t cpus = k_cpu_count();
    k_u32_t i;
    int n = 0;

    K_UNUSED(pid);

    for (i = 0; i < cpus && n >= 0 && (k_size_t)n < size; i++) {
        n += snprintf(buf + n, size - (k_size_t)n, "cpu%u idle %llu ms\n", (unsigned)i,
                      (unsigned long long)k_sysinfo_idle_ms(i));
    }

    return n;
}

static int read_cpuinfo(char *buf, k_size_t size, k_u32_t pid)
{
    const struct kernel_board *board = k_board_get();
    const char *machine;
    int n = 0;

    K_UNUSED(pid);

    if (board != NULL && board->desc != NULL) {
        machine = board->desc;
    } else {
        machine = k_sysinfo_platform_name();
    }

    n += snprintf(buf + n, size - (k_size_t)n, "arch: %s\n", kernel_arch());
    n += snprintf(buf + n, size - (k_size_t)n, "platform: %s\n", k_sysinfo_platform_name());
    n += snprintf(buf + n, size - (k_size_t)n, "machine: %s\n", machine != NULL ? machine : "");
    n += snprintf(buf + n, size - (k_size_t)n, "cores: %u\n", (unsigned)k_cpu_count());
    n += snprintf(buf + n, size - (k_size_t)n, "online: %u\n", (unsigned)k_sched_cpu_count());

    return n;
}

static int read_meminfo(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    struct vfs_statfs fs;
    int n;

#if KERNEL_PSRAM
    n = snprintf(
        buf, size,
        "kernel heap: %u KB free of %u KB\n"
        "psram: %u KB free of %u KB\n",
        (unsigned)(k_sysinfo_heap_free() / 1024), (unsigned)(k_sysinfo_heap_total() / 1024),
        (unsigned)(k_sysinfo_psram_free() / 1024), (unsigned)(k_sysinfo_psram_total() / 1024));
#else
    n = snprintf(buf, size, "kernel heap: %u KB free of %u KB\n",
                 (unsigned)(k_sysinfo_heap_free() / 1024),
                 (unsigned)(k_sysinfo_heap_total() / 1024));
#endif

    if (vfs_statfs("/", &fs) == 0) {
        n += snprintf(buf + n, size - (k_size_t)n,
                      "filesystem: %u KB free of %u KB, %u inodes free\n",
                      (unsigned)(fs.free_blocks * fs.block_size / 1024),
                      (unsigned)(fs.total_blocks * fs.block_size / 1024), (unsigned)fs.free_inodes);
    }

    return n;
}

static int read_tasks(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    k_size_t count = task_count();
    k_size_t i;
    int n = 0;

    n += snprintf(buf + n, size - (k_size_t)n, "PID PPID PRIO STATE    NAME\n");

    for (i = 0; i < count + 8; i++) {
        struct task *t = task_get_by_index(i);
        k_u32_t ppid;

        if (t == NULL) {
            continue;
        }

        ppid = (t->parent != NULL) ? t->parent->pid : 0u;
        n +=
            snprintf(buf + n, size - (k_size_t)n, "%3u %4u %4u %-8s %s\n", (unsigned)t->pid,
                     (unsigned)ppid, (unsigned)t->prio, task_state_name(task_state_of(t)), t->name);
    }

    return n;
}

/*
 * The sessions of the machine: a task that opened a terminal and has not
 * left it (ADR 0033, the second half of the accounts). The file is a utmp
 * that a boot cannot lose: it is made of the table of the tasks, so a
 * session that ends is not a line somebody has to delete, and a reset takes
 * every line with it. `who` prints the names of /etc/passwd beside these
 * numbers; the kernel keeps the uid and not the name.
 */
static int read_sessions(char *buf, k_size_t size, k_u32_t pid)
{
    k_size_t count = task_count();
    k_size_t i;
    int n = 0;

    K_UNUSED(pid);

    n += snprintf(buf + n, size - (k_size_t)n, "pid  uid  tty       name\n");

    for (i = 0; i < count + 8; i++) {
        struct task *t = task_get_by_index(i);

        if (t == NULL || task_get_tty(t) == TASK_TTY_NONE) {
            continue;
        }

        n += snprintf(buf + n, size - (k_size_t)n, "%4u  %3u  %-8s  %s\n", (unsigned)t->pid,
                      (unsigned)task_get_uid(t), task_tty_name(task_get_tty(t)), t->name);
    }

    return n;
}

/*
 * The ring of the log of the kernel, which is what `dmesg` reads: the newest
 * messages are the last lines of the file, and the buffer of the caller is
 * filled with as much of the ring as fits (kernel/log.c decides where the
 * cut is). The interface of 1.4 reads it to show the log in its window.
 */
static int read_kmsg(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    return (int)klog_dump(buf, size);
}

static int read_modules(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    k_size_t count = kmod_count();
    k_size_t i;
    int n = 0;

    n += snprintf(buf + n, size - (k_size_t)n, "module     state     detail\n");

    for (i = 0; i < count; i++) {
        const struct kmod *mod = kmod_get(i);

        if (mod == NULL) {
            continue;
        }

        n += snprintf(buf + n, size - (k_size_t)n, "%-10s %-9s %s\n", mod->name,
                      kmod_state_name(mod->state), mod->info[0] != '\0' ? mod->info : mod->desc);
    }

    return n;
}

/*
 * The block devices and the cache above them. A person who wonders where the
 * writes of the last minute are, and whether a `sync` of the filesystem left
 * anything behind, reads this: the boxes of the cache, the ones that hold a
 * sector, and the ones the medium does not have yet. The dirty count is the
 * number of sectors a machine that stops now would lose - the price of the
 * write-back cache, and the reason the filesystems settle themselves when
 * they close a file.
 */
static int read_blockdev(char *buf, k_size_t size, k_u32_t pid)
{
    k_size_t count = k_blockdev_count();
    k_size_t i;
    int n = 0;

    K_UNUSED(pid);

    n += snprintf(buf + n, size - (k_size_t)n,
                  "device     bytes  sectors      cache  valid  dirty  mode\n");

    for (i = 0; i < count && n > 0 && (k_size_t)n < size; i++) {
        const struct k_blockdev *dev = k_blockdev_at(i);
        struct k_blockdev_cache_stats stats;
        const char *mode;

        if (dev == NULL || k_blockdev_cache_stats(dev, &stats) != 0) {
            continue;
        }

        if (!stats.present) {
            mode = "none";
        } else if (stats.write_back) {
            mode = "write-back";
        } else {
            mode = "write-through";
        }

        n += snprintf(buf + n, size - (k_size_t)n, "%-10s %-6u %-12u %-6u %-6u %-6u %s\n",
                      dev->name, (unsigned)dev->sector_size, (unsigned)dev->sectors,
                      (unsigned)stats.capacity, (unsigned)stats.valid, (unsigned)stats.dirty, mode);
    }

    return n;
}

/*
 * The mounted filesystems: the point, the volume behind it, the type and
 * whether the mount may write. The last word is the answer of ADR 0041 §2 -
 * `ro` for a volume of a medium with a door that no mount asked about, `rw`
 * for the root of the boot when the rule allowed it - and it is the file a
 * person reads when `df` counts the blocks of a volume and says nothing
 * about the writes.
 */
static int read_mounts(char *buf, k_size_t size, k_u32_t pid)
{
    k_size_t count = vfs_mount_count();
    k_size_t i;
    int n = 0;

    K_UNUSED(pid);

    n += snprintf(buf + n, size - (k_size_t)n, "device     point      type  mode\n");

    for (i = 0; i < count && n > 0 && (k_size_t)n < size; i++) {
        const char *device = vfs_mount_device(i);
        const char *type = vfs_mount_type_name(i);

        n += snprintf(buf + n, size - (k_size_t)n, "%-10s %-10s %-5s %s\n",
                      device != NULL ? device : "-", vfs_mount_name(i),
                      (type != NULL && type[0] != '\0') ? type : "-",
                      vfs_mount_is_read_only(i) ? "ro" : "rw");
    }

    return n;
}

static int read_gpu(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    if (port_x86_64_gpu_format != NULL) {
        int n = (int)strlen(port_x86_64_gpu_format(buf, size));
        if (n > 0 && buf[n - 1] != '\n' && (k_size_t)n + 1 < size) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        return n;
    }

    return snprintf(buf, size, "gpu: no display driver\n");
}

static int read_acpi(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    if (port_x86_64_acpi_format != NULL) {
        return (int)strlen(port_x86_64_acpi_format(buf, size));
    }

    return snprintf(buf, size, "acpi: not available on this machine\n");
}

static int read_wifi(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    if (port_x86_64_wifi_format != NULL) {
        return (int)strlen(port_x86_64_wifi_format(buf, size));
    }

    return snprintf(buf, size, "wifi: no wireless driver\n");
}

static int read_wifi_trace(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    if (port_x86_64_wifi_trace_format != NULL) {
        return (int)strlen(port_x86_64_wifi_trace_format(buf, size));
    }

    return snprintf(buf, size, "wifi: no wireless driver\n");
}

static char g_wifi_ctl_result[PROCFS_TEXT_MAX];

static int read_wifi_ctl(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);

    if (g_wifi_ctl_result[0] == '\0') {
        return read_wifi(buf, size, 0);
    }
    return snprintf(buf, size, "%s", g_wifi_ctl_result);
}

static int write_wifi_ctl(const char *buf, k_size_t size)
{
    char cmd[128];
    k_size_t n = size;

    if (n >= sizeof(cmd)) {
        n = sizeof(cmd) - 1u;
    }
    memcpy(cmd, buf, n);
    cmd[n] = '\0';

    if (port_x86_64_wifi_ctl != NULL) {
        (void)port_x86_64_wifi_ctl(cmd, g_wifi_ctl_result, sizeof(g_wifi_ctl_result));
    } else {
        snprintf(g_wifi_ctl_result, sizeof(g_wifi_ctl_result), "wifi: no wireless driver\n");
    }
    return (int)size;
}

static int read_net(char *buf, k_size_t size, k_u32_t pid)
{
    static const char *names[] = {"wifi", "e1000e", "http", "ntp", "mqtt", "tls", "httpd"};
    k_size_t count = kmod_count();
    k_size_t i;
    k_size_t j;
    int n = 0;

    K_UNUSED(pid);

    n += snprintf(buf + n, size - (k_size_t)n, "name       state     detail\n");

    for (i = 0; i < count && n > 0 && (k_size_t)n < size; i++) {
        const struct kmod *mod = kmod_get(i);
        bool wanted = false;

        if (mod == NULL) {
            continue;
        }

        for (j = 0; j < K_ARRAY_SIZE(names); j++) {
            if (strcmp(mod->name, names[j]) == 0) {
                wanted = true;
                break;
            }
        }

        if (!wanted) {
            continue;
        }

        n += snprintf(buf + n, size - (k_size_t)n, "%-10s %-9s %s\n", mod->name,
                      kmod_state_name(mod->state), mod->info[0] != '\0' ? mod->info : "");
    }

    if (n == (int)strlen("name       state     detail\n")) {
        n += snprintf(buf + n, size - (k_size_t)n, "(no network modules)\n");
    }

    return n;
}

#define PROC_CMD_MAX 2048

static char g_cmd_last[PROC_CMD_MAX] = "rc=0\n";

static int read_cmd(char *buf, k_size_t size, k_u32_t pid)
{
    K_UNUSED(pid);
    return snprintf(buf, size, "%s", g_cmd_last);
}

static int write_cmd(const char *buf, k_size_t size)
{
    char line[256];
    char out[PROC_CMD_MAX - 32];
    k_size_t n = size;
    int rc;

    if (g_cmd_runner == NULL) {
        snprintf(g_cmd_last, sizeof(g_cmd_last), "rc=-1\nno runner\n");
        return -2;
    }
    if (n >= sizeof(line)) {
        n = sizeof(line) - 1u;
    }
    memcpy(line, buf, n);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        n--;
    }
    line[n] = '\0';
    if (line[0] == '\0') {
        return (int)size;
    }

    out[0] = '\0';
    rc = g_cmd_runner(line, out, sizeof(out));
    snprintf(g_cmd_last, sizeof(g_cmd_last), "rc=%d\n%s", rc, out);
    return (int)size;
}

static const struct proc_file s_root_files[] = {
    {"version", read_version, NULL},
    {"uptime", read_uptime, NULL},
    {"stat", read_stat, NULL},
    {"cpuinfo", read_cpuinfo, NULL},
    {"meminfo", read_meminfo, NULL},
    {"tasks", read_tasks, NULL},
    {"modules", read_modules, NULL},
    {"kmsg", read_kmsg, NULL},
    {"blockdev", read_blockdev, NULL},
    {"sessions", read_sessions, NULL},
    {"mounts", read_mounts, NULL},
    {"gpu", read_gpu, NULL},
    {"acpi", read_acpi, NULL},
    {"wifi", read_wifi, NULL},
    {"wifi_trace", read_wifi_trace, NULL},
    {"net", read_net, NULL},
    {"cmd", read_cmd, write_cmd},
    {"wifi_ctl", read_wifi_ctl, write_wifi_ctl},
};

static const k_size_t s_root_file_count = K_ARRAY_SIZE(s_root_files);

/* --- the files of a task --- */

/* The point where the filesystem is mounted. */
static char s_point[PROC_NAME_MAX];

static int read_status(char *buf, k_size_t size, k_u32_t pid)
{
    struct task *t = (pid != 0) ? task_by_pid(pid) : NULL;
    int n;

    n = snprintf(buf, size, "Name:\t%s\nPid:\t%u\nState:\t%s\nPrio:\t%u\n",
                 (t != NULL) ? t->name : "?", (unsigned)pid,
                 (t != NULL) ? task_state_name(task_state_of(t)) : "?", (t != NULL) ? t->prio : 0);

    if (t != NULL) {
        n += snprintf(buf + n, size - (k_size_t)n, "ExitCode:\t%d\n", (int)t->exit_code);
    }

    return n;
}

static const struct proc_file s_task_files[] = {
    {"status", read_status, NULL},
};

static const k_size_t s_task_file_count = K_ARRAY_SIZE(s_task_files);

/* --- the paths --- */

/* The path without the point of the mount. */
static const char *relative_path(const char *path)
{
    k_size_t len = strlen(s_point);

    if (strncmp(path, s_point, len) != 0) {
        return path;
    }

    path += len;
    while (*path == '/') {
        path++;
    }

    return path;
}

/* The name of the file without the directory. */
static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');

    if (slash == NULL) {
        return path;
    }

    return slash + 1;
}

/*
 * The name of the directory of the path: the last component of the parent.
 * For "/proc/self/status" it is "self", for "/proc/version" it is empty.
 */
static void dir_name(const char *path, char *out, k_size_t size)
{
    const char *slash;
    const char *start;
    k_size_t len;

    if (size == 0) {
        return;
    }

    out[0] = '\0';

    slash = strrchr(path, '/');
    if (slash == NULL) {
        return;
    }

    /* The last component of the parent. */
    start = slash;
    while (start > path && start[-1] != '/') {
        start--;
    }

    len = (k_size_t)(slash - start);
    if (len >= size) {
        len = size - 1;
    }

    memcpy(out, start, len);
    out[len] = '\0';
}

/* The number of the task of a directory: "self" or the number. */
static k_u32_t dir_task_pid(const char *dir)
{
    k_u32_t pid = 0;

    if (dir[0] == '\0' || strcmp(dir, "/") == 0) {
        return 0;
    }

    if (strcmp(dir, "self") == 0) {
        struct task *self = task_self();

        return (self != NULL) ? self->pid : 0;
    }

    /* The directory of a task is its number. */
    pid = (k_u32_t)strtoul(dir, NULL, 10);

    return pid;
}

static const struct proc_file *find_root_file(const char *name)
{
    k_size_t i;

    for (i = 0; i < s_root_file_count; i++) {
        if (strcmp(s_root_files[i].name, name) == 0) {
            return &s_root_files[i];
        }
    }

    return NULL;
}

static const struct proc_file *find_task_file(const char *name)
{
    k_size_t i;

    for (i = 0; i < s_task_file_count; i++) {
        if (strcmp(s_task_files[i].name, name) == 0) {
            return &s_task_files[i];
        }
    }

    return NULL;
}

/* --- the operations --- */

static int procfs_stat(void *ctx, const char *path, struct vfs_stat *out);

static int procfs_open(void *ctx, const char *path, int flags, struct vfs_file *out)
{
    char dir[PROC_NAME_MAX];
    const char *rel = relative_path(path);
    const char *name = base_name(rel);
    struct procfs_open *open = (struct procfs_open *)out->priv;
    const struct proc_file *file = NULL;
    k_u32_t pid;

    K_UNUSED(ctx);

    /* A directory is opened for `readdir`; the files of the root and of a
     * task are opened for `read`. The two are one tree and two shapes of a
     * descriptor. */
    if ((flags & VFS_O_DIRECTORY) != 0) {
        struct vfs_stat info;

        if (procfs_stat(ctx, path, &info) != 0 || info.type != 2) {
            return -2;
        }
        if (open == NULL || strlen(path) >= sizeof(open->path)) {
            return -1;
        }
        memset(open, 0, sizeof(*open));
        memcpy(open->path, path, strlen(path) + 1);

        return 0;
    }

    /* The task of the path is decided once, here: /proc/self becomes the
     * number of the task that opened the file. */
    dir_name(rel, dir, sizeof(dir));
    pid = dir_task_pid(dir);

    file = (pid != 0) ? find_task_file(name) : find_root_file(name);
    if (file == NULL) {
        return -2;
    }

    /* A file of a task is only there while the task is: the status of a
     * task that has exited does not open any more. */
    if (pid != 0 && task_by_pid(pid) == NULL) {
        return -2;
    }

    if (open == NULL) {
        return -1;
    }

    open->file = file;
    open->pid = pid;

    return 0;
}

static int procfs_read(void *ctx, struct vfs_file *file, void *buf, k_size_t size)
{
    const struct procfs_open *open = (const struct procfs_open *)file->priv;
    const struct proc_file *proc;
    char text[PROCFS_TEXT_MAX];
    int total;

    K_UNUSED(ctx);

    if (open == NULL || open->file == NULL) {
        return -2;
    }

    proc = open->file;

    total = proc->read(text, sizeof(text) - 1, open->pid);
    if (total < 0) {
        total = 0;
    }
    text[total] = '\0';

    if (file->offset >= (k_u64_t)total) {
        return 0; /* the end of the file */
    }

    if (file->offset + size > (k_u64_t)total) {
        size = (k_size_t)((k_u64_t)total - file->offset);
    }

    memcpy(buf, text + file->offset, size);
    file->offset += size;

    return (int)size;
}

static int procfs_write(void *ctx, struct vfs_file *file, const void *buf, k_size_t size)
{
    const struct procfs_open *open = (const struct procfs_open *)file->priv;
    const struct proc_file *proc;

    K_UNUSED(ctx);

    if (open == NULL || open->file == NULL || open->file->write == NULL) {
        return -2;
    }
    if (buf == NULL || size == 0u) {
        return 0;
    }

    proc = open->file;
    return proc->write((const char *)buf, size);
}

static int procfs_list_from(void *ctx, const char *path, struct vfs_dirent *out, k_size_t max,
                            k_size_t *count, k_size_t skip)
{
    char dir[PROC_NAME_MAX];
    const char *rel = relative_path(path);
    k_size_t i;
    k_size_t found = 0;
    k_size_t seen = 0;
    k_u32_t pid;

    K_UNUSED(ctx);

    /*
     * The listing of the root has the files and the directories of the tasks,
     * the listing of a task has the files of the task.
     */
    dir_name(rel, dir, sizeof(dir));
    if (dir[0] == '\0') {
        /* The root: the name of the path is the task, if there is one. */
        pid = dir_task_pid(rel);
    } else {
        pid = dir_task_pid(dir);
    }

    if (pid != 0) {
        /* The files of a task. */
        for (i = 0; i < s_task_file_count && found < max; i++) {
            if (seen++ < skip) {
                continue;
            }
            memset(&out[found], 0, sizeof(out[found]));
            snprintf(out[found].name, sizeof(out[found].name), "%s", s_task_files[i].name);
            out[found].type = 1;
            found++;
        }
    } else {
        /* The files of the root. */
        for (i = 0; i < s_root_file_count && found < max; i++) {
            if (seen++ < skip) {
                continue;
            }
            memset(&out[found], 0, sizeof(out[found]));
            snprintf(out[found].name, sizeof(out[found].name), "%s", s_root_files[i].name);
            out[found].type = 1;
            found++;
        }

        /* The directory of the task that reads the file. */
        {
            struct task *self = task_self();

            if (self != NULL && found < max) {
                if (seen++ >= skip) {
                    memset(&out[found], 0, sizeof(out[found]));
                    snprintf(out[found].name, sizeof(out[found].name), "self");
                    out[found].type = 2;
                    found++;
                }
            }
        }

        /* The directories of the tasks. */
        for (i = 0; i < TASK_MAX_TASKS && found < max; i++) {
            struct task *t = task_get_by_index(i);

            if (t == NULL) {
                continue;
            }
            if (seen++ < skip) {
                continue;
            }

            memset(&out[found], 0, sizeof(out[found]));
            snprintf(out[found].name, sizeof(out[found].name), "%u", (unsigned)t->pid);
            out[found].type = 2;
            out[found].inode = t->pid;
            found++;
        }
    }

    if (count != NULL) {
        *count = found;
    }

    return 0;
}

static int procfs_list(void *ctx, const char *path, struct vfs_dirent *out, k_size_t max,
                       k_size_t *count)
{
    return procfs_list_from(ctx, path, out, max, count, 0);
}

/*
 * The next entries of a directory of procfs that was opened for `readdir`.
 * The position of the descriptor is the number of entries already answered;
 * the listing is built again from the path and the batch is the part after
 * it. /proc is small enough that building it again costs less than keeping
 * a copy of it in the descriptor.
 */
static int procfs_readdir(void *ctx, struct vfs_file *file, struct vfs_dirent *out, k_size_t max,
                          k_size_t *count)
{
    const struct procfs_open *open = (const struct procfs_open *)file->priv;
    int rc;

    if (open == NULL || open->path[0] == '\0') {
        return -2;
    }

    rc = procfs_list_from(ctx, open->path, out, max, count, (k_size_t)file->offset);
    if (rc == 0) {
        file->offset += (count != NULL) ? *count : 0;
    }

    return rc;
}

static int procfs_stat(void *ctx, const char *path, struct vfs_stat *out)
{
    char dir[PROC_NAME_MAX];
    const char *rel = relative_path(path);
    const char *name = base_name(rel);
    const struct proc_file *file;
    k_u32_t pid;

    K_UNUSED(ctx);

    memset(out, 0, sizeof(*out));

    /* The point of the mount is a directory. */
    if (rel[0] == '\0') {
        out->type = 2;
        return 0;
    }

    dir_name(rel, dir, sizeof(dir));

    if (dir[0] != '\0') {
        /* "/proc/<task>/<file>": the task has to still be there, and the
         * name has to be one of the files of a task. */
        pid = dir_task_pid(dir);
        if (pid == 0 || task_by_pid(pid) == NULL) {
            return -2;
        }

        if (find_task_file(name) == NULL) {
            return -2;
        }

        out->type = 1;
        return 0;
    }

    /* A single component: a file of the root, or the directory of a task. */
    file = find_root_file(name);
    if (file != NULL) {
        out->type = 1;
        return 0;
    }

    /* The directory of a task: "self", or the number of one that is alive.
     * A number of a task that is gone is not a directory any more, so that
     * "cd /proc/<pid>" of a task that has exited says so instead of lying. */
    pid = dir_task_pid(name);
    if (pid != 0 && task_by_pid(pid) != NULL) {
        out->type = 2;
        return 0;
    }

    return -2;
}

static const struct vfs_operations g_operations = {
    .open = procfs_open,
    .read = procfs_read,
    .write = procfs_write,
    .truncate = NULL, /* a file of procfs has no size a program may cut */
    .close = NULL,
    .list = procfs_list,
    .readdir = procfs_readdir,
    .stat = procfs_stat,
    .mkdir = NULL,
    .unlink = NULL,
    .strerror = NULL,
};

int procfs_register(const char *point)
{
    k_size_t len;

    if (point == NULL) {
        return -1;
    }

    len = strlen(point);
    if (len >= sizeof(s_point)) {
        return -1;
    }

    memcpy(s_point, point, len + 1);

    return vfs_mount(point, &g_operations, NULL);
}
