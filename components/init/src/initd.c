/*
 * Micro OS — the init scripts.
 *
 * The board has no execve: the "programs" of the system are the commands of
 * the shell. A script of /etc/init.d is a list of those commands, one per
 * line, and the comments start with '#' as in the shell script of Linux.
 */
#include "init/initd.h"

#include <string.h>

#include "kernel/errno.h"
#include "kernel/kmm.h"
#include "kernel/ksys.h"
#include "kernel/log.h"
#include "kernel/task.h"
#include "kernel/vfs.h"
#include "kshell/kshell.h"

/* The size of one read of a script; the lines are assembled from it. */
#define INITD_READ_CHUNK 64

/* The place of one line: one command of the shell, as in the shell itself. */
#define INITD_LINE_MAX 128

extern int k_service_httpd(const char *arg) __attribute__((weak));
extern int k_service_telnet(const char *arg) __attribute__((weak));
extern int k_service_ntp(const char *arg) __attribute__((weak));

static int run_service_line(const char *args)
{
    char name[32];
    const char *arg;
    k_size_t i = 0;

    while (*args == ' ' || *args == '\t') {
        args++;
    }
    while (args[i] != '\0' && args[i] != ' ' && args[i] != '\t' && i + 1 < sizeof(name)) {
        name[i] = args[i];
        i++;
    }
    name[i] = '\0';
    arg = args + i;
    while (*arg == ' ' || *arg == '\t') {
        arg++;
    }
    if (name[0] == '\0') {
        return KSHELL_USAGE;
    }

    {
        int rc = KERR_NOSYS;

        if (strcmp(name, "httpd") == 0) {
            rc = (k_service_httpd != NULL) ? k_service_httpd(arg) : KERR_NOSYS;
        } else if (strcmp(name, "telnet") == 0) {
            rc = (k_service_telnet != NULL) ? k_service_telnet(arg) : KERR_NOSYS;
        } else if (strcmp(name, "ntp") == 0) {
            rc = (k_service_ntp != NULL) ? k_service_ntp(arg) : KERR_NOSYS;
        } else {
            return KSHELL_NOT_FOUND;
        }

        if (rc == 0) {
            return KSHELL_OK;
        }
        if (rc == KERR_NOSYS) {
            return KSHELL_OK;
        }
        return KSHELL_ERROR;
    }
}

/*
 * Run one line of a script. The spaces around it are not a part of the
 * command, and a comment is not a command at all.
 */
static int run_line(char *line)
{
    char *start = line;
    k_size_t len;

    while (*start == ' ' || *start == '\t') {
        start++;
    }

    len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t')) {
        start[--len] = '\0';
    }

    if (len == 0 || start[0] == '#') {
        return KSHELL_OK;
    }

    if (strncmp(start, "service ", 8) == 0) {
        int rc = run_service_line(start + 8);
        if (rc == KSHELL_OK) {
            return rc;
        }
        /* Fall back to the shell so /bin/service or a script can answer. */
    }

    return kshell_execute(start);
}

int initd_run_script(const char *path)
{
    struct vfs_file file;
    k_u8_t priv[VFS_FILE_DATA_SIZE];
    char line[INITD_LINE_MAX];
    char chunk[INITD_READ_CHUNK];
    k_size_t used = 0;
    k_size_t total = 0;
    int skip = 0;
    int result = 0;
    int rc;

    if (path == NULL) {
        return -1;
    }

    rc = vfs_open(path, VFS_O_RDONLY, &file, priv);
    if (rc != 0) {
        kwarn("init: cannot open the script %s (rc=%d)", path, rc);
        return rc;
    }

    for (;;) {
        int n = vfs_read(&file, chunk, sizeof(chunk));
        int i;

        if (n < 0) {
            result = n;
            break;
        }
        if (n == 0) {
            break;
        }

        total += (k_size_t)n;
        if (total > INITD_SCRIPT_MAX) {
            kwarn("init: the script %s is longer than %d bytes, the rest is ignored", path,
                  INITD_SCRIPT_MAX);
            break;
        }

        for (i = 0; i < n; i++) {
            if (chunk[i] == '\n') {
                if (!skip) {
                    line[used] = '\0';
                    {
                        int lrc = run_line(line);
                        if (lrc == KSHELL_NOT_FOUND) {
                            kinfo("init: %s is not in this image, skipped", line);
                        } else if (lrc != KSHELL_OK) {
                            kwarn("init: a command of %s failed", path);
                        }
                    }
                }
                used = 0;
                skip = 0;
                continue;
            }

            if (skip) {
                continue;
            }

            if (used + 1 < sizeof(line)) {
                line[used++] = chunk[i];
            } else {
                kwarn("init: a line of %s is longer than %d characters", path, INITD_LINE_MAX - 1);
                skip = 1;
            }
        }
    }

    if (!skip && used > 0) {
        line[used] = '\0';
        {
            int lrc = run_line(line);
            if (lrc == KSHELL_NOT_FOUND) {
                kinfo("init: %s is not in this image, skipped", line);
            } else if (lrc != KSHELL_OK) {
                kwarn("init: a command of %s failed", path);
            }
        }
    }

    vfs_close(&file);

    return result;
}

/* The task of one script: run the commands, free the path, end. */
static void script_task(void *arg)
{
    char *path = arg;

    (void)initd_run_script(path);
    kmm_free(path);
    task_exit(0);
}

static int start_script(const char *dir, const char *name)
{
    char *path;
    k_size_t dlen = strlen(dir);
    k_size_t nlen = strlen(name);
    struct task *task;

    if (dlen + 1 + nlen + 1 > VFS_PATH_MAX) {
        kwarn("init: the path of the script %s/%s is too long", dir, name);
        return -1;
    }

    path = kmm_alloc(dlen + 1 + nlen + 1, KMM_PRIORITY_SYSTEM);
    if (path == NULL) {
        kwarn("init: no memory for the script %s/%s", dir, name);
        return -1;
    }

    memcpy(path, dir, dlen);
    path[dlen] = '/';
    memcpy(path + dlen + 1, name, nlen);
    path[dlen + 1 + nlen] = '\0';

    kinfo("init: starting %s", path);

    task = task_create(name, script_task, path, TASK_PRIO_DEFAULT);
    if (task == NULL) {
        kwarn("init: cannot start the script %s", path);
        kmm_free(path);
        return -1;
    }

    /*
     * A script of the boot is a child of init in the tree of the tasks: the
     * directory of the services belongs to the system, not to the task that
     * happened to read it.
     */
    task_reparent_to_init(task);

    return 0;
}

int initd_run(const char *dir)
{
    struct vfs_dirent entries[INITD_MAX_SCRIPTS];
    k_size_t count = 0;
    k_size_t i;
    int started = 0;
    int rc;

    if (dir == NULL) {
        return -1;
    }

    rc = vfs_mkdir_p(dir);
    if (rc != 0) {
        kwarn("init: cannot create the directory %s (rc=%d)", dir, rc);
        return rc;
    }

    rc = vfs_list(dir, entries, K_ARRAY_SIZE(entries), &count);
    if (rc != 0) {
        kwarn("init: cannot read the directory %s (rc=%d)", dir, rc);
        return rc;
    }

    /* Run in name order: 10-network before 20-httpd, so a script that
     * needs the wire finds it up. vfs_list gives no order of its own. */
    for (i = 0; i < count; i++) {
        k_size_t j;

        for (j = i + 1; j < count; j++) {
            if (strcmp(entries[i].name, entries[j].name) > 0) {
                struct vfs_dirent tmp = entries[i];
                entries[i] = entries[j];
                entries[j] = tmp;
            }
        }
    }

    for (i = 0; i < count; i++) {
        if (entries[i].type != 1 || entries[i].name[0] == '.') {
            continue;
        }

        if (start_script(dir, entries[i].name) == 0) {
            started++;
        }
    }

    return started;
}
