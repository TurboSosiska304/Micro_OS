/*
 * Micro OS — mfetch, the report of the system as a program.
 *
 * The kernel shell had this as a builtin; a shell of ring 3 reads the same
 * facts from /proc and the clock. The logo is the same letter M in the
 * characters of the 5x7 font, so it reads the same on the board and on a
 * serial console.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MFETCH_COLOR_1 "\033[32m"
#define MFETCH_COLOR_2 "\033[37m"
#define MFETCH_COLOR_OFF "\033[0m"
#define MFETCH_LOGO_COLS 5
#define MFETCH_INFO_COLS (MFETCH_LOGO_COLS + 2)
#define MFETCH_KEY_COLS 12
#define MFETCH_LINE_MAX 176
#define MFETCH_BAR_COLS 10

/* clang-format off */
static const char *const g_logo[] = {
    "$1M   M",
    "$1MM MM",
    "$1M M M",
    "$1M   M",
    "$1M   M",
};
/* clang-format on */

#define MFETCH_LOGO_LINES (sizeof(g_logo) / sizeof(g_logo[0]))

static int read_file(const char *path, char *buf, size_t size)
{
    int fd = open(path, O_RDONLY);
    long got;
    size_t used = 0;

    if (fd < 0 || size == 0) {
        if (fd >= 0) {
            close(fd);
        }
        return -1;
    }

    while (used + 1 < size) {
        got = read(fd, buf + used, size - 1 - used);
        if (got < 0) {
            close(fd);
            return -1;
        }
        if (got == 0) {
            break;
        }
        used += (size_t)got;
    }

    buf[used] = '\0';
    close(fd);
    return (int)used;
}

static void append_char(char *line, size_t *len, char c)
{
    if (*len + 2 < MFETCH_LINE_MAX) {
        line[(*len)++] = c;
    }
}

static void append(char *line, size_t *len, const char *text)
{
    while (text != NULL && *text != '\0') {
        append_char(line, len, *text++);
    }
}

static void append_logo(char *line, size_t *len, size_t row, bool color)
{
    const char *text = (row < MFETCH_LOGO_LINES) ? g_logo[row] : NULL;
    size_t cols = 0;

    while (text != NULL && *text != '\0') {
        if (text[0] == '$' && (text[1] == '1' || text[1] == '2')) {
            if (color) {
                append(line, len, (text[1] == '1') ? MFETCH_COLOR_1 : MFETCH_COLOR_2);
            }
            text += 2;
            continue;
        }
        if (((unsigned char)*text & 0xC0u) != 0x80u) {
            cols++;
        }
        append_char(line, len, *text);
        text++;
    }

    if (color && row < MFETCH_LOGO_LINES) {
        append(line, len, MFETCH_COLOR_OFF);
    }

    while (cols < MFETCH_INFO_COLS) {
        append_char(line, len, ' ');
        cols++;
    }
}

static void print_row(size_t row, bool color, const char *key, const char *value)
{
    char line[MFETCH_LINE_MAX];
    char label[MFETCH_KEY_COLS + 1];
    size_t len = 0;

    append_logo(line, &len, row, color);
    snprintf(label, sizeof(label), "%-*s", MFETCH_KEY_COLS, key);
    append(line, &len, label);
    append(line, &len, " ");
    append(line, &len, value);
    append(line, &len, "\n");
    line[len] = '\0';
    printf("%s", line);
}

static bool size_in_mib(unsigned long long bytes)
{
    return bytes >= (1024ull * 1024ull);
}

static void format_size(char *out, size_t out_size, unsigned long long bytes, bool mib)
{
    if (mib) {
        unsigned long long whole = bytes / (1024ull * 1024ull);
        unsigned long long tenth = ((bytes % (1024ull * 1024ull)) * 10ull) / (1024ull * 1024ull);
        snprintf(out, out_size, "%llu.%llu MiB", whole, tenth);
    } else {
        snprintf(out, out_size, "%llu KiB", bytes / 1024ull);
    }
}

static void format_bar(char *out, size_t out_size, unsigned long long used,
                       unsigned long long total)
{
    char bar[MFETCH_BAR_COLS + 1];
    unsigned filled = 0;
    unsigned percent = 0;
    size_t i;

    if (total != 0u) {
        filled = (unsigned)((used * MFETCH_BAR_COLS) / total);
        percent = (unsigned)((used * 100u) / total);
    }
    if (filled > MFETCH_BAR_COLS) {
        filled = MFETCH_BAR_COLS;
    }
    for (i = 0; i < MFETCH_BAR_COLS; i++) {
        bar[i] = (i < filled) ? '#' : '-';
    }
    bar[MFETCH_BAR_COLS] = '\0';
    snprintf(out, out_size, "[%s] %u%%", bar, percent);
}

static void format_uptime(char *out, size_t out_size, unsigned long long sec)
{
    unsigned long long days = sec / 86400u;
    unsigned long long hours = (sec % 86400u) / 3600u;
    unsigned long long minutes = (sec % 3600u) / 60u;
    unsigned long long seconds = sec % 60u;

    if (days != 0u) {
        snprintf(out, out_size, "%llud %lluh %llum", days, hours, minutes);
    } else if (hours != 0u) {
        snprintf(out, out_size, "%lluh %llum %llus", hours, minutes, seconds);
    } else if (minutes != 0u) {
        snprintf(out, out_size, "%llum %llus", minutes, seconds);
    } else {
        snprintf(out, out_size, "%llus", seconds);
    }
}

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static bool parse_kv(const char *buf, const char *key, char *out, size_t out_size)
{
    size_t klen = strlen(key);
    const char *p = buf;

    while (*p != '\0') {
        const char *line = p;
        const char *end = strchr(p, '\n');
        size_t len = end != NULL ? (size_t)(end - p) : strlen(p);

        if (len > klen && strncmp(line, key, klen) == 0 && line[klen] == ':') {
            const char *val = skip_ws(line + klen + 1);
            size_t vlen = (size_t)((line + len) - val);
            if (vlen >= out_size) {
                vlen = out_size - 1;
            }
            memcpy(out, val, vlen);
            out[vlen] = '\0';
            return true;
        }

        p = (end != NULL) ? end + 1 : p + len;
    }

    out[0] = '\0';
    return false;
}

static unsigned long long parse_dec_u64(const char *p)
{
    unsigned long long v = 0;

    p = skip_ws(p);
    while (*p >= '0' && *p <= '9') {
        v = v * 10ull + (unsigned long long)(*p - '0');
        p++;
    }
    return v;
}

static unsigned long long parse_ull_after(const char *buf, const char *key)
{
    const char *p = strstr(buf, key);

    if (p == NULL) {
        return 0;
    }
    p += strlen(key);
    return parse_dec_u64(p);
}

static unsigned count_lines(const char *buf)
{
    unsigned n = 0;
    const char *p = buf;

    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
        if (len > 0) {
            n++;
        }
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    return n;
}

static bool next_token(const char **p, char *out, size_t out_size)
{
    size_t n = 0;
    const char *s = *p;

    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if (*s == '\0' || *s == '\n') {
        *p = s;
        return false;
    }
    while (*s != '\0' && *s != ' ' && *s != '\t' && *s != '\n') {
        if (n + 1 < out_size) {
            out[n++] = *s;
        }
        s++;
    }
    out[n] = '\0';
    *p = s;
    return n > 0;
}

static void count_modules(const char *buf, unsigned *total, unsigned *problems)
{
    const char *p = buf;
    bool header = true;

    *total = 0;
    *problems = 0;
    while (*p != '\0') {
        const char *line = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);

        if (header) {
            header = false;
        } else if (len > 0) {
            char name[32];
            char state[32];
            const char *lp = line;
            if (next_token(&lp, name, sizeof(name)) && next_token(&lp, state, sizeof(state))) {
                (*total)++;
                if (strcmp(state, "fail") == 0 || strcmp(state, "degraded") == 0 ||
                    strcmp(state, "unknown") == 0) {
                    (*problems)++;
                }
            }
        }

        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
}

int main(int argc, char *const argv[], char *const envp[])
{
    char version[256];
    char cpuinfo[256];
    char statbuf[512];
    char meminfo[512];
    char uptimebuf[128];
    char tasksbuf[2048];
    char modulesbuf[1024];
    char value[128];
    char used_text[24];
    char total_text[24];
    char bar[24];
    bool color = false;
    size_t row = 0;

    (void)envp;

    if (argc > 1) {
        if (strcmp(argv[1], "color") == 0 || strcmp(argv[1], "--color") == 0) {
            color = true;
        } else {
            printf("usage: mfetch [color]\n");
            return ULIBC_EXIT_FAILURE;
        }
    }

    if (read_file("/proc/version", version, sizeof(version)) < 0) {
        snprintf(version, sizeof(version), "MicroOS\n");
    }
    if (read_file("/proc/cpuinfo", cpuinfo, sizeof(cpuinfo)) < 0) {
        cpuinfo[0] = '\0';
    }
    if (read_file("/proc/stat", statbuf, sizeof(statbuf)) < 0) {
        statbuf[0] = '\0';
    }
    if (read_file("/proc/meminfo", meminfo, sizeof(meminfo)) < 0) {
        meminfo[0] = '\0';
    }
    if (read_file("/proc/uptime", uptimebuf, sizeof(uptimebuf)) < 0) {
        uptimebuf[0] = '\0';
    }
    if (read_file("/proc/tasks", tasksbuf, sizeof(tasksbuf)) < 0) {
        tasksbuf[0] = '\0';
    }
    if (read_file("/proc/modules", modulesbuf, sizeof(modulesbuf)) < 0) {
        modulesbuf[0] = '\0';
    }

    {
        char *nl = strchr(version, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        print_row(row++, color, "OS", version[0] != '\0' ? version : "MicroOS");
    }

    {
        char machine[96];
        char arch[48];
        char platform[48];
        if (!parse_kv(cpuinfo, "machine", machine, sizeof(machine)) || machine[0] == '\0') {
            parse_kv(cpuinfo, "arch", arch, sizeof(arch));
            parse_kv(cpuinfo, "platform", platform, sizeof(platform));
            if (arch[0] != '\0' && platform[0] != '\0') {
                snprintf(machine, sizeof(machine), "%s, %s", arch, platform);
            } else if (arch[0] != '\0') {
                snprintf(machine, sizeof(machine), "%s", arch);
            } else {
                snprintf(machine, sizeof(machine), "unknown");
            }
        }
        print_row(row++, color, "Machine", machine);
    }

    {
        char cores[32];
        char online[32];
        unsigned c = 0, o = 0;
        parse_kv(cpuinfo, "cores", cores, sizeof(cores));
        parse_kv(cpuinfo, "online", online, sizeof(online));
        c = (unsigned)parse_dec_u64(cores[0] != '\0' ? cores : "0");
        o = (unsigned)parse_dec_u64(online[0] != '\0' ? online : "0");
        snprintf(value, sizeof(value), "%u core(s), %u in use", c, o);
        print_row(row++, color, "CPU", value);
    }

    {
        unsigned long long total_idle = 0;
        const char *p = statbuf;
        int n = 0;
        char idle_list[96];
        size_t ilen = 0;
        unsigned cpus = 0;

        idle_list[0] = '\0';
        while (*p != '\0') {
            unsigned long long ms = 0;
            const char *idle = strstr(p, "idle ");

            if (strncmp(p, "cpu", 3) == 0 && idle != NULL) {
                const char *nl = strchr(p, '\n');
                if (nl == NULL || idle < nl) {
                    ms = parse_dec_u64(idle + 5);
                    total_idle += ms;
                    cpus++;
                    if (ilen + 24 < sizeof(idle_list)) {
                        n = snprintf(idle_list + ilen, sizeof(idle_list) - ilen, "%s%llu",
                                     ilen == 0 ? "" : " ", ms);
                        if (n > 0) {
                            ilen += (size_t)n;
                        }
                    }
                }
            }
            p = strchr(p, '\n');
            if (p == NULL) {
                break;
            }
            p++;
        }
        if (cpus > 1) {
            snprintf(value, sizeof(value), "%llu ms (%s)", total_idle, idle_list);
        } else {
            snprintf(value, sizeof(value), "%llu ms", total_idle);
        }
        print_row(row++, color, "Idle", value);
    }

    {
        unsigned long long heap_free = parse_ull_after(meminfo, "kernel heap:") ? 0 : 0;
        /* parse "kernel heap: X KB free of Y KB" */
        unsigned long long hfree = 0, htotal = 0;
        const char *hp = strstr(meminfo, "kernel heap:");
        if (hp != NULL) {
            const char *fr = strstr(hp, "KB free of ");
            hfree = parse_dec_u64(hp + strlen("kernel heap:"));
            if (fr != NULL) {
                htotal = parse_dec_u64(fr + strlen("KB free of "));
            }
        }
        unsigned long long hused = (htotal > hfree) ? (htotal - hfree) : 0;
        unsigned long long htotal_b = htotal * 1024ull;
        unsigned long long hused_b = hused * 1024ull;
        bool mib = size_in_mib(htotal_b);
        format_bar(bar, sizeof(bar), hused_b, htotal_b);
        format_size(used_text, sizeof(used_text), hused_b, mib);
        format_size(total_text, sizeof(total_text), htotal_b, mib);

        {
            unsigned long long pfree = 0, ptotal = 0;
            const char *pp = strstr(meminfo, "psram:");
            if (pp != NULL) {
                const char *fr = strstr(pp, "KB free of ");
                pfree = parse_dec_u64(pp + strlen("psram:"));
                if (fr != NULL) {
                    ptotal = parse_dec_u64(fr + strlen("KB free of "));
                }
            }
            if (pp != NULL && ptotal > 0) {
                char pu[24], pt[24];
                unsigned long long pused = (ptotal > pfree) ? (ptotal - pfree) : 0;
                format_size(pu, sizeof(pu), pused * 1024ull, size_in_mib(ptotal * 1024ull));
                format_size(pt, sizeof(pt), ptotal * 1024ull, size_in_mib(ptotal * 1024ull));
                snprintf(value, sizeof(value), "%s %s/%s, psram %s/%s", bar, used_text, total_text,
                         pu, pt);
            } else {
                snprintf(value, sizeof(value), "%s %s/%s", bar, used_text, total_text);
            }
        }
        print_row(row++, color, "Memory", value);
        (void)heap_free;
    }

    {
        unsigned long long ffree = 0, ftotal = 0;
        const char *fp = strstr(meminfo, "filesystem:");
        if (fp != NULL) {
            const char *fr = strstr(fp, "KB free of ");
            ffree = parse_dec_u64(fp + strlen("filesystem:"));
            if (fr != NULL) {
                ftotal = parse_dec_u64(fr + strlen("KB free of "));
            }
        }
        if (fp != NULL && ftotal > 0) {
            unsigned long long fused = (ftotal > ffree) ? (ftotal - ffree) : 0;
            unsigned long long ftotal_b = ftotal * 1024ull;
            unsigned long long fused_b = fused * 1024ull;
            bool mib = size_in_mib(ftotal_b);
            format_bar(bar, sizeof(bar), fused_b, ftotal_b);
            format_size(used_text, sizeof(used_text), fused_b, mib);
            format_size(total_text, sizeof(total_text), ftotal_b, mib);
            snprintf(value, sizeof(value), "%s %s/%s", bar, used_text, total_text);
        } else {
            snprintf(value, sizeof(value), "not mounted");
        }
        print_row(row++, color, "Disk", value);
    }

    {
        unsigned long long upsec = 0;
        unsigned taskn = 0;
        char uptext[32];

        {
            const char *up = strstr(uptimebuf, "up ");
            if (up != NULL) {
                upsec = parse_dec_u64(up + 3);
            } else {
                struct timespec mono;
                if (clock_gettime(CLOCK_MONOTONIC, &mono) == 0) {
                    upsec = (unsigned long long)mono.tv_sec;
                }
            }
        }
        {
            unsigned lines = count_lines(tasksbuf);
            taskn = (lines > 0) ? (lines - 1) : 0;
        }
        format_uptime(uptext, sizeof(uptext), upsec);
        snprintf(value, sizeof(value), "%s, %u task(s)", uptext, taskn);
        print_row(row++, color, "Uptime", value);
    }

    {
        unsigned mod_total = 0;
        unsigned mod_problems = 0;

        count_modules(modulesbuf, &mod_total, &mod_problems);
        snprintf(value, sizeof(value), "%u, %u problem(s)", mod_total, mod_problems);
        print_row(row++, color, "Modules", value);
    }

    return ULIBC_EXIT_SUCCESS;
}
