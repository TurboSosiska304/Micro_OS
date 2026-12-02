/*
 * Micro OS — installer, the disk installer a person can drive.
 *
 * The program is the text UI over the kernel's install engine (KSYS_INSTALL).
 * It shows the disks, the plan and the exact confirmation, then asks the
 * kernel to do the privileged work: the engine owns the block devices, the
 * partition table and the write gates, so a program of ring 3 calls it through
 * the syscall rather than touching the disk itself.
 *
 * The same program runs without interaction for the gates: --yes "INSTALL
 * <disk> <size>" confirms the plan, and --dry-run (the default when --yes is
 * not given) writes nothing.
 */
#include "ulibc.h"

#include <stdio.h>
#include <string.h>

#include "kernel/errno.h"

#define INST_LINE_MAX 256
#define INST_DISKS_MAX 16
#define INST_PARTS_MAX 16

struct inst_disk {
    char name[32];
    unsigned sector_size;
    unsigned long long sectors;
    unsigned long long bytes;
    char model[64];
    int booted_from;
    int mounted;
    char parts[INST_PARTS_MAX][32];
    int part_count;
};

static int streq(const char *a, const char *b)
{
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

static void trim_nl(char *s)
{
    size_t n;

    if (s == NULL) {
        return;
    }
    n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) {
        s[--n] = '\0';
    }
}

static int read_file(const char *path, char *buf, size_t size)
{
    int fd = open(path, ULIBC_O_RDONLY);
    long got;
    size_t off = 0;

    if (fd < 0) {
        return -1;
    }
    while (off + 1 < size) {
        got = read(fd, buf + off, size - 1 - off);
        if (got < 0) {
            if (got == KERR_AGAIN) {
                continue;
            }
            close(fd);
            return -1;
        }
        if (got == 0) {
            break;
        }
        off += (size_t)got;
    }
    buf[off] = '\0';
    close(fd);
    return 0;
}

static int read_line(char *buf, size_t size)
{
    size_t off = 0;

    if (size == 0) {
        return -1;
    }
    while (off + 1 < size) {
        char c;
        long got = read(0, &c, 1);

        if (got < 0) {
            if (got == KERR_AGAIN) {
                continue;
            }
            return -1;
        }
        if (got == 0) {
            if (off == 0) {
                return -1;
            }
            break;
        }
        if (c == '\n') {
            break;
        }
        if (c != '\r') {
            buf[off++] = c;
        }
    }
    buf[off] = '\0';
    return 0;
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int is_base_disk_name(const char *name)
{
    size_t n = strlen(name);

    if (n == 0) {
        return 0;
    }
    /* nvme0, ahci0, hd0, vd0 are base disks; nvme0p1 is a partition. */
    if (strncmp(name, "nvme", 4) == 0) {
        const char *p = name + 4;
        while (*p != '\0' && is_digit(*p)) {
            p++;
        }
        return *p == '\0';
    }
    if (strncmp(name, "ahci", 4) == 0) {
        const char *p = name + 4;
        while (*p != '\0' && is_digit(*p)) {
            p++;
        }
        return *p == '\0';
    }
    if ((strncmp(name, "hd", 2) == 0 || strncmp(name, "vd", 2) == 0) && is_digit(name[2])) {
        const char *p = name + 2;
        while (*p != '\0' && is_digit(*p)) {
            p++;
        }
        return *p == '\0';
    }
    return 0;
}

static int is_partition_of(const char *disk, const char *part)
{
    size_t dn = strlen(disk);

    if (strncmp(part, disk, dn) != 0) {
        return 0;
    }
    if (part[dn] == '\0') {
        return 0;
    }
    if (strncmp(disk, "nvme", 4) == 0 || strncmp(disk, "mmcblk", 6) == 0) {
        return part[dn] == 'p' && is_digit(part[dn + 1]);
    }
    return is_digit(part[dn]);
}

static struct inst_disk *find_disk(struct inst_disk *disks, int count, const char *name)
{
    int i;

    for (i = 0; i < count; i++) {
        if (streq(disks[i].name, name)) {
            return &disks[i];
        }
    }
    return NULL;
}

static void mark_mounted(struct inst_disk *disks, int count, const char *dev)
{
    int i;

    if (dev == NULL || dev[0] == '\0') {
        return;
    }
    for (i = 0; i < count; i++) {
        if (streq(disks[i].name, dev) || is_partition_of(disks[i].name, dev)) {
            disks[i].mounted = 1;
            disks[i].booted_from = 1;
        }
    }
}

static void load_mounts(struct inst_disk *disks, int count)
{
    char buf[4096];
    char *p;
    char *end;

    if (read_file("/proc/mounts", buf, sizeof(buf)) != 0) {
        return;
    }
    p = buf;
    end = buf + strlen(buf);
    while (p < end) {
        char *line = p;
        char *nl = strchr(p, '\n');
        char dev[64];
        char point[64];
        int n = 0;
        char *q;

        if (nl != NULL) {
            *nl = '\0';
            p = nl + 1;
        } else {
            p = end;
        }

        q = line;
        dev[0] = '\0';
        point[0] = '\0';
        while (*q == ' ') {
            q++;
        }
        while (*q != '\0' && *q != ' ' && n < (int)sizeof(dev) - 1) {
            dev[n++] = *q++;
        }
        dev[n] = '\0';
        while (*q == ' ') {
            q++;
        }
        n = 0;
        while (*q != '\0' && *q != ' ' && n < (int)sizeof(point) - 1) {
            point[n++] = *q++;
        }
        point[n] = '\0';
        if (dev[0] != '\0') {
            mark_mounted(disks, count, dev);
        }
        (void)point;
    }
}

static int load_disks(struct inst_disk *disks, int max)
{
    char buf[4096];
    char *p;
    char *end;
    int count = 0;
    int i;

    for (i = 0; i < max; i++) {
        memset(&disks[i], 0, sizeof(disks[i]));
        snprintf(disks[i].model, sizeof(disks[i].model), "-");
    }

    if (read_file("/proc/blockdev", buf, sizeof(buf)) != 0) {
        return 0;
    }

    p = buf;
    end = buf + strlen(buf);
    while (p < end) {
        char *line = p;
        char *nl = strchr(p, '\n');
        char name[32];
        unsigned sector_size = 0;
        unsigned long long sectors = 0;
        char *q;
        int n = 0;

        if (nl != NULL) {
            *nl = '\0';
            p = nl + 1;
        } else {
            p = end;
        }
        if (strncmp(line, "device", 6) == 0) {
            continue;
        }
        q = line;
        while (*q == ' ') {
            q++;
        }
        while (*q != '\0' && *q != ' ' && n < (int)sizeof(name) - 1) {
            name[n++] = *q++;
        }
        name[n] = '\0';
        if (name[0] == '\0') {
            continue;
        }
        while (*q == ' ') {
            q++;
        }
        sector_size = (unsigned)strtoul(q, &q, 10);
        while (*q == ' ') {
            q++;
        }
        sectors = strtoull(q, &q, 10);

        if (is_base_disk_name(name)) {
            struct inst_disk *d;
            if (count >= max) {
                continue;
            }
            d = &disks[count++];
            memset(d, 0, sizeof(*d));
            snprintf(d->name, sizeof(d->name), "%s", name);
            snprintf(d->model, sizeof(d->model), "-");
            d->sector_size = sector_size;
            d->sectors = sectors;
            d->bytes = sectors * (unsigned long long)(sector_size ? sector_size : 512u);
        }
    }

    /* Second pass: attach partitions. */
    if (read_file("/proc/blockdev", buf, sizeof(buf)) == 0) {
        p = buf;
        end = buf + strlen(buf);
        while (p < end) {
            char *line = p;
            char *nl = strchr(p, '\n');
            char name[32];
            char *q;
            int n = 0;

            if (nl != NULL) {
                *nl = '\0';
                p = nl + 1;
            } else {
                p = end;
            }
            if (strncmp(line, "device", 6) == 0) {
                continue;
            }
            q = line;
            while (*q == ' ') {
                q++;
            }
            while (*q != '\0' && *q != ' ' && n < (int)sizeof(name) - 1) {
                name[n++] = *q++;
            }
            name[n] = '\0';
            if (name[0] == '\0' || is_base_disk_name(name)) {
                continue;
            }
            for (i = 0; i < count; i++) {
                struct inst_disk *d = &disks[i];
                if (is_partition_of(d->name, name) && d->part_count < INST_PARTS_MAX) {
                    snprintf(d->parts[d->part_count], sizeof(d->parts[d->part_count]), "%s", name);
                    d->part_count++;
                    break;
                }
            }
        }
    }

    load_mounts(disks, count);

    /* Heuristic: if nothing is marked booted (live UEFI boot where the ESP
     * is not mounted as a VFS volume), mark small disks (<= 512M) that are
     * not the obvious install target as booted from. This keeps the live
     * medium safe when mount info is unavailable. */
    {
        int any_booted = 0;
        for (i = 0; i < count; i++) {
            if (disks[i].booted_from || disks[i].mounted) {
                any_booted = 1;
                break;
            }
        }
        if (!any_booted) {
            for (i = 0; i < count; i++) {
                if (disks[i].bytes > 0 && disks[i].bytes <= 512ull * 1024ull * 1024ull) {
                    disks[i].booted_from = 1;
                }
            }
        }
    }

    return count;
}

static void print_size(unsigned long long bytes, char *out, size_t size)
{
    unsigned long long gib10 = (bytes * 10u) / (1024ull * 1024ull * 1024ull);
    unsigned long long mib = bytes / (1024ull * 1024ull);

    if (bytes >= 1024ull * 1024ull * 1024ull) {
        snprintf(out, size, "%llu.%lluG", gib10 / 10u, gib10 % 10u);
    } else {
        snprintf(out, size, "%lluM", mib);
    }
}

static void screen1(struct inst_disk *disks, int count)
{
    int i;

    printf("\n=== Micro OS installer — 1/4: disks ===\n");
    if (count == 0) {
        printf("  (no disks found)\n");
        return;
    }
    for (i = 0; i < count; i++) {
        struct inst_disk *d = &disks[i];
        char sz[32];
        int j;

        print_size(d->bytes, sz, sizeof(sz));
        printf("  %s  %s  model=%s", d->name, sz, d->model[0] ? d->model : "-");
        if (d->part_count > 0) {
            printf("  partitions:");
            for (j = 0; j < d->part_count; j++) {
                printf(" %s", d->parts[j]);
            }
        } else {
            printf("  partitions: (none)");
        }
        printf("\n");
        if (d->booted_from || d->mounted) {
            printf("    ^ this is the disk you booted from — install refused here\n");
        }
    }
}

static int disk_is_booted(struct inst_disk *disks, int count, const char *name)
{
    struct inst_disk *d = find_disk(disks, count, name);
    return d != NULL && (d->booted_from || d->mounted);
}

static const char *default_size_for(struct inst_disk *d)
{
    (void)d;
    return "24M";
}

static int ask(const char *prompt, const char *def, char *out, size_t size)
{
    char line[INST_LINE_MAX];

    if (def != NULL && def[0] != '\0') {
        printf("%s [%s]: ", prompt, def);
    } else {
        printf("%s: ", prompt);
    }
    fflush(stdout);
    if (read_line(line, sizeof(line)) != 0) {
        return -1;
    }
    trim_nl(line);
    if (line[0] == '\0' && def != NULL) {
        snprintf(out, size, "%s", def);
        return 0;
    }
    snprintf(out, size, "%s", line);
    return 0;
}

static int run_install(const char *disk, const char *size, const char *fs, const char *confirm,
                       const char *esp_flag, const char *nvram, int dry_run)
{
    char args[512];
    int rc;

    if (dry_run) {
        snprintf(args, sizeof(args), "--disk %s --size %s --fs %s --esp %s --dry-run", disk, size,
                 fs, esp_flag ? esp_flag : "yes");
    } else {
        snprintf(args, sizeof(args),
                 "--disk %s --size %s --fs %s --confirm \"%s\" --nvram %s --esp %s", disk, size, fs,
                 confirm, nvram ? nvram : "no", esp_flag ? esp_flag : "yes");
    }

    rc = microos_install(args);
    return rc;
}

static int parse_yes(const char *yes, char *disk, size_t dsz, char *size, size_t ssz)
{
    /* Format: "INSTALL <disk> <size>" */
    const char *p = yes;
    char word[64];
    int n;

    if (strncmp(p, "INSTALL ", 8) != 0) {
        return -1;
    }
    p += 8;
    n = 0;
    while (*p != '\0' && *p != ' ' && n < (int)sizeof(word) - 1) {
        word[n++] = *p++;
    }
    word[n] = '\0';
    snprintf(disk, dsz, "%s", word);
    while (*p == ' ') {
        p++;
    }
    n = 0;
    while (*p != '\0' && *p != ' ' && n < (int)sizeof(word) - 1) {
        word[n++] = *p++;
    }
    word[n] = '\0';
    snprintf(size, ssz, "%s", word);
    return (disk[0] != '\0' && size[0] != '\0') ? 0 : -1;
}

static void usage(void)
{
    printf("usage: installer [--disk NAME --size N{G|M} --fs ext2|mfs]\n");
    printf("                 [--yes \"INSTALL NAME SIZE\"] [--esp yes|no] [--nvram yes|no]\n");
    printf("                 [--dry-run]\n");
    printf("  interactive by default: shows disks, plan and asks for confirmation\n");
    printf("  --yes      confirm without prompts (for gates)\n");
    printf("  --dry-run  print the plan, write nothing\n");
}

int main(int argc, char *const argv[], char *const envp[])
{
    struct inst_disk disks[INST_DISKS_MAX];
    int disk_count;
    char disk[64] = "";
    char size[32] = "";
    char fs[16] = "ext2";
    char yes[96] = "";
    char esp_flag[8] = "";
    char nvram[8] = "no";
    int dry_run = 0;
    int yes_mode = 0;
    int i;

    (void)envp;

    for (i = 1; i < argc; i++) {
        if (streq(argv[i], "--disk") && i + 1 < argc) {
            snprintf(disk, sizeof(disk), "%s", argv[++i]);
        } else if (strncmp(argv[i], "--disk=", 7) == 0) {
            snprintf(disk, sizeof(disk), "%s", argv[i] + 7);
        } else if (streq(argv[i], "--size") && i + 1 < argc) {
            snprintf(size, sizeof(size), "%s", argv[++i]);
        } else if (strncmp(argv[i], "--size=", 7) == 0) {
            snprintf(size, sizeof(size), "%s", argv[i] + 7);
        } else if (streq(argv[i], "--fs") && i + 1 < argc) {
            snprintf(fs, sizeof(fs), "%s", argv[++i]);
        } else if (strncmp(argv[i], "--fs=", 5) == 0) {
            snprintf(fs, sizeof(fs), "%s", argv[i] + 5);
        } else if (streq(argv[i], "--yes") && i + 1 < argc) {
            snprintf(yes, sizeof(yes), "%s", argv[++i]);
            yes_mode = 1;
        } else if (strncmp(argv[i], "--yes=", 6) == 0) {
            snprintf(yes, sizeof(yes), "%s", argv[i] + 6);
            yes_mode = 1;
        } else if (streq(argv[i], "--esp") && i + 1 < argc) {
            snprintf(esp_flag, sizeof(esp_flag), "%s", argv[++i]);
        } else if (strncmp(argv[i], "--esp=", 6) == 0) {
            snprintf(esp_flag, sizeof(esp_flag), "%s", argv[i] + 6);
        } else if (streq(argv[i], "--nvram") && i + 1 < argc) {
            snprintf(nvram, sizeof(nvram), "%s", argv[++i]);
        } else if (strncmp(argv[i], "--nvram=", 8) == 0) {
            snprintf(nvram, sizeof(nvram), "%s", argv[i] + 8);
        } else if (streq(argv[i], "--dry-run")) {
            dry_run = 1;
        } else if (streq(argv[i], "--help") || streq(argv[i], "-h")) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        } else {
            printf("installer: unknown argument: %s\n", argv[i]);
            usage();
            return ULIBC_EXIT_FAILURE;
        }
    }

    if (yes[0] != '\0') {
        char yd[64] = "";
        char ys[32] = "";
        if (parse_yes(yes, yd, sizeof(yd), ys, sizeof(ys)) != 0) {
            printf("installer: --yes must be exactly \"INSTALL <disk> <size>\"\n");
            return ULIBC_EXIT_FAILURE;
        }
        if (disk[0] == '\0') {
            snprintf(disk, sizeof(disk), "%s", yd);
        }
        if (size[0] == '\0') {
            snprintf(size, sizeof(size), "%s", ys);
        }
        if (!streq(disk, yd) || !streq(size, ys)) {
            printf("installer: --yes does not match --disk/--size\n");
            return ULIBC_EXIT_FAILURE;
        }
    }

    disk_count = load_disks(disks, INST_DISKS_MAX);

    if (yes_mode) {
        /* Non-interactive gate mode. */
        int rc;
        struct inst_disk *d;

        if (disk[0] == '\0' || size[0] == '\0') {
            printf("installer: --yes requires disk and size\n");
            return ULIBC_EXIT_FAILURE;
        }
        d = find_disk(disks, disk_count, disk);
        if (d == NULL) {
            printf("installer: no such disk: %s\n", disk);
            return ULIBC_EXIT_FAILURE;
        }
        if (disk_is_booted(disks, disk_count, disk)) {
            printf("installer: %s is the disk you booted from — install refused\n", disk);
            return ULIBC_EXIT_FAILURE;
        }
        if (esp_flag[0] == '\0') {
            snprintf(esp_flag, sizeof(esp_flag), "yes");
        }

        printf("=== Micro OS installer (non-interactive) ===\n");
        screen1(disks, disk_count);
        printf("\n=== 2/4: plan ===\n");
        printf("disk: %s  size: %s  fs: %s  esp: %s  nvram: %s\n", disk, size, fs, esp_flag, nvram);
        run_install(disk, size, fs, yes, esp_flag, nvram, 1);

        if (dry_run) {
            printf("\n=== 3/4: confirmation ===\n");
            printf("dry-run requested, nothing written\n");
            printf("\n=== 4/4: result ===\n");
            printf("dry-run: nothing written\n");
            return ULIBC_EXIT_SUCCESS;
        }

        printf("\n=== 3/4: confirmation ===\n");
        printf("confirmed by --yes: %s\n", yes);
        if (streq(esp_flag, "yes")) {
            printf("ESP: will write the loader to the ESP of %s\n", disk);
        } else {
            printf("ESP: the loader will NOT be written to the ESP of %s\n", disk);
        }

        printf("\n=== 4/4: progress ===\n");
        rc = run_install(disk, size, fs, yes, esp_flag, nvram, 0);
        if (rc == 0) {
            printf("\n=== 4/4: result ===\n");
            printf("installed: %s %s %s\n", disk, size, fs);
            return ULIBC_EXIT_SUCCESS;
        }
        printf("\n=== 4/4: result ===\n");
        printf("install failed: error %d\n", rc);
        return ULIBC_EXIT_FAILURE;
    }

    /* Interactive mode. */
    {
        char line[INST_LINE_MAX];
        struct inst_disk *d;
        char confirm[96];
        char confirm_want[96];
        int rc;

        screen1(disks, disk_count);
        if (disk_count == 0) {
            return ULIBC_EXIT_FAILURE;
        }

        if (ask("disk", disk[0] ? disk : NULL, line, sizeof(line)) != 0) {
            return ULIBC_EXIT_FAILURE;
        }
        snprintf(disk, sizeof(disk), "%s", line);
        d = find_disk(disks, disk_count, disk);
        if (d == NULL) {
            printf("installer: no such disk: %s\n", disk);
            return ULIBC_EXIT_FAILURE;
        }
        if (disk_is_booted(disks, disk_count, disk)) {
            printf("installer: %s is the disk you booted from — install refused\n", disk);
            return ULIBC_EXIT_FAILURE;
        }

        printf("\n=== Micro OS installer — 2/4: size, fs, plan ===\n");
        if (ask("size", size[0] ? size : default_size_for(d), line, sizeof(line)) != 0) {
            return ULIBC_EXIT_FAILURE;
        }
        snprintf(size, sizeof(size), "%s", line);

        if (ask("filesystem (ext2/mfs)", fs[0] ? fs : "ext2", line, sizeof(line)) != 0) {
            return ULIBC_EXIT_FAILURE;
        }
        snprintf(fs, sizeof(fs), "%s", line);
        if (!streq(fs, "ext2") && !streq(fs, "mfs")) {
            printf("installer: fs must be ext2 or mfs\n");
            return ULIBC_EXIT_FAILURE;
        }

        if (esp_flag[0] == '\0') {
            printf("\nwrite the loader to the ESP of disk %s? (yes/no) [yes]: ", disk);
            fflush(stdout);
            if (read_line(line, sizeof(line)) != 0) {
                return ULIBC_EXIT_FAILURE;
            }
            trim_nl(line);
            if (line[0] == '\0') {
                snprintf(esp_flag, sizeof(esp_flag), "yes");
            } else {
                snprintf(esp_flag, sizeof(esp_flag), "%s", line);
            }
        }
        if (!streq(esp_flag, "yes") && !streq(esp_flag, "no")) {
            printf("installer: esp must be yes or no\n");
            return ULIBC_EXIT_FAILURE;
        }

        printf("\n--- plan (dry-run, nothing written) ---\n");
        run_install(disk, size, fs, "", esp_flag, nvram, 1);

        if (dry_run) {
            printf("\n=== 4/4: result ===\n");
            printf("dry-run: nothing written\n");
            return ULIBC_EXIT_SUCCESS;
        }

        printf("\n=== Micro OS installer — 3/4: confirmation ===\n");
        snprintf(confirm_want, sizeof(confirm_want), "INSTALL %s %s", disk, size);
        printf("Type exactly: %s\n", confirm_want);
        if (streq(esp_flag, "yes")) {
            printf("The loader will be written to the ESP of %s (explicitly confirmed below).\n",
                   disk);
        } else {
            printf("The ESP will NOT be touched; the disk will not boot in UEFI until you copy "
                   "the loader.\n");
        }
        printf("confirm: ");
        fflush(stdout);
        if (read_line(confirm, sizeof(confirm)) != 0) {
            return ULIBC_EXIT_FAILURE;
        }
        trim_nl(confirm);
        if (!streq(confirm, confirm_want)) {
            printf("installer: confirmation did not match; nothing written\n");
            printf("\n=== 4/4: result ===\n");
            printf("dry-run: nothing written\n");
            return ULIBC_EXIT_FAILURE;
        }

        printf("\n=== Micro OS installer — 4/4: progress ===\n");
        rc = run_install(disk, size, fs, confirm, esp_flag, nvram, 0);
        printf("\n=== 4/4: result ===\n");
        if (rc == 0) {
            printf("installed: %s %s %s\n", disk, size, fs);
            return ULIBC_EXIT_SUCCESS;
        }
        printf("install failed: error %d\n", rc);
        return ULIBC_EXIT_FAILURE;
    }
}
