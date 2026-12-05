/*
 * Micro OS — the tests of the C library.
 *
 * The library is checked against the library of the system: the same real
 * data (the corpus of the project) has to give the same result, no matter
 * which of the two libraries formats it.
 */
#include "ktest.h"
#include "tests/tests.h"

/*
 * The library of the system comes first: its functions are needed under
 * their own names, to compare the results. The library of Micro OS comes
 * after and takes the usual names for itself.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int (*sys_snprintf)(char *, size_t, const char *, ...) = snprintf;
static unsigned long (*sys_strtoul)(const char *, char **, int) = strtoul;
static long (*sys_strtol)(const char *, char **, int) = strtol;

#include "libc/stdio.h"
#include "libc/stdlib.h"
#include "libc/unistd.h"

#include "kernel/config.h"
#include "kernel/errno.h"
#include "kernel/kmm.h"
#include "kernel/ksys.h"
#include "kernel/log.h"
#include "kernel/sched.h"
#include "kernel/task.h"
#include "kernel/vfs.h"
#include "mfs/mfs.h"
#include "mfs/mfs_ram_device.h"
#include "mfs/mfs_vfs.h"

#ifndef KTEST_CORPUS
#define KTEST_CORPUS "tests/corpus/vectors.txt"
#endif

#define MAX_LINES 512
#define LINE_MAX 64

/* The ends of the range, spelled here: <limits.h> is not included, and the
 * name LINE_MAX of the file is not the one of the C library. */
#ifndef LLONG_MAX
#define LLONG_MAX 9223372036854775807LL
#define LLONG_MIN (-LLONG_MAX - 1LL)
#endif

static struct mfs_ram_device g_volume;
static struct k_blockdev g_device;

static char g_lines[MAX_LINES][LINE_MAX];
static int g_count;

static char g_buffer[16384];
static char g_reference[16384];

static void setup(void)
{
    if (mfs_ram_init(&g_volume, 512) != 0) {
        return;
    }

    mfs_ram_device(&g_volume, &g_device);
    mfs_format(&g_device, 64);
    mfs_mount(&g_device);
    mfs_vfs_register("/");
    ksys_init();

    g_count = 0;
}

static void teardown(void)
{
    vfs_umount("/");
    mfs_unmount();
    mfs_ram_free(&g_volume);
}

/* The two numbers are the same when they differ less than this. */
static int nearly(double a, double b)
{
    double diff = a - b;
    double scale = (a < 0.0) ? -a : a;

    if (diff < 0.0) {
        diff = -diff;
    }
    if (scale < 1.0) {
        scale = 1.0;
    }

    return diff <= scale * 1e-9;
}

/* Read the corpus: the real numbers of the project. */
static void load_corpus(void)
{
    FILE *file = fopen(KTEST_CORPUS, "r");
    char line[LINE_MAX];

    g_count = 0;

    if (file == NULL) {
        return;
    }

    while (fgets(line, sizeof(line), file) != NULL && g_count < MAX_LINES) {
        size_t len = strlen(line);

        if (len > 0 && line[len - 1] == '\n') {
            line[--len] = '\0';
        }
        if (len == 0) {
            continue;
        }

        memcpy(g_lines[g_count], line, len + 1);
        g_count++;
    }

    fclose(file);
}

/*
 * The property: the number that the library of Micro OS prints and the
 * number that the library of the system prints are the same number.
 */
static void test_float_matches_the_system(void)
{
    int i;
    int checked = 0;

    ktest_begin("libc: the float that the library prints is the number of the corpus");

    setup();
    load_corpus();
    KT_CHECK(g_count > 0);

    for (i = 0; i < g_count; i++) {
        double value = strtod(g_lines[i], NULL);
        double ours;
        double theirs;
        int n1;
        int n2;

        /* %f with the default precision. */
        n1 = microos_snprintf(g_buffer, sizeof(g_buffer), "%f", value);
        n2 = sys_snprintf(g_reference, sizeof(g_reference), "%f", value);
        KT_CHECK_INT_EQ(n1, n2);
        ours = strtod(g_buffer, NULL);
        theirs = strtod(g_reference, NULL);
        KT_CHECK(nearly(ours, theirs));

        /* %e and %g. */
        n1 = microos_snprintf(g_buffer, sizeof(g_buffer), "%e", value);
        n2 = sys_snprintf(g_reference, sizeof(g_reference), "%e", value);
        KT_CHECK_INT_EQ(n1, n2);
        ours = strtod(g_buffer, NULL);
        theirs = strtod(g_reference, NULL);
        KT_CHECK(nearly(ours, theirs));

        n1 = microos_snprintf(g_buffer, sizeof(g_buffer), "%.12g", value);
        n2 = sys_snprintf(g_reference, sizeof(g_reference), "%.12g", value);
        KT_CHECK_INT_EQ(n1, n2);
        ours = strtod(g_buffer, NULL);
        theirs = strtod(g_reference, NULL);
        KT_CHECK(nearly(ours, theirs));

        /* The precision changes the form, not the number. */
        n1 = microos_snprintf(g_buffer, sizeof(g_buffer), "%.3f", value);
        n2 = sys_snprintf(g_reference, sizeof(g_reference), "%.3f", value);
        KT_CHECK_INT_EQ(n1, n2);
        ours = strtod(g_buffer, NULL);
        theirs = strtod(g_reference, NULL);
        KT_CHECK(nearly(ours, theirs) || nearly(ours * 1000.0, theirs * 1000.0));

        checked++;
    }

    KT_CHECK_INT_EQ(checked, g_count);

    teardown();
}

/*
 * The property: the whole numbers of the corpus are printed the same way
 * by both libraries, with every flag.
 */
static void test_integer_matches_the_system(void)
{
    static const char *formats[] = {"%d",  "%u",  "%x",   "%X",     "%08d",  "%-10d",
                                    "%+d", "% d", "%10d", "%-10d",  "%#x",   "%20.5d",
                                    "%ld", "%lu", "%llx", "%08llu", "%-20u", "%+020d"};
    const int nformats = (int)(sizeof(formats) / sizeof(formats[0]));
    int i;
    int f;

    ktest_begin("libc: the whole numbers of the corpus are printed the same way");

    setup();
    load_corpus();
    KT_CHECK(g_count > 0);

    for (i = 0; i < g_count; i++) {
        long long value;
        char *end = NULL;

        /* Only the lines that are whole numbers. */
        if (strpbrk(g_lines[i], ".eE") != NULL) {
            continue;
        }

        value = strtoll(g_lines[i], &end, 10);
        if (end == g_lines[i] || (end != NULL && *end != '\0')) {
            continue;
        }

        for (f = 0; f < nformats; f++) {
            int n1 = microos_snprintf(g_buffer, sizeof(g_buffer), formats[f], value);
            int n2 = sys_snprintf(g_reference, sizeof(g_reference), formats[f], value);

            KT_CHECK_INT_EQ(n1, n2);
            if (strcmp(g_buffer, g_reference) != 0) {
                KT_CHECK_STR_EQ(g_buffer, g_reference);
                break;
            }
        }
    }

    teardown();
}

/*
 * The property: the strings are printed the same way, with the width and
 * the precision.
 */
static void test_string_matches_the_system(void)
{
    static const char *formats[] = {"%s", "%10s", "%-10s", "%.5s", "%20.10s", "[%s]"};
    const int nformats = (int)(sizeof(formats) / sizeof(formats[0]));
    int i;
    int f;

    ktest_begin("libc: the strings of the corpus are printed the same way");

    setup();
    load_corpus();
    KT_CHECK(g_count > 0);

    for (i = 0; i < g_count; i += 7) {
        char text[LINE_MAX + 16];

        /* A real string, built from the real numbers. */
        snprintf(text, sizeof(text), "value-%s.bin", g_lines[i]);

        for (f = 0; f < nformats; f++) {
            int n1 = microos_snprintf(g_buffer, sizeof(g_buffer), formats[f], text);
            int n2 = sys_snprintf(g_reference, sizeof(g_reference), formats[f], text);

            KT_CHECK_INT_EQ(n1, n2);
            if (strcmp(g_buffer, g_reference) != 0) {
                KT_CHECK_STR_EQ(g_buffer, g_reference);
                break;
            }
        }
    }

    teardown();
}

/*
 * The property: the data that goes through the calls of the system comes
 * back the same, no matter in which pieces it was written and read.
 */
static void test_write_and_read(void)
{
    static const int chunks[] = {1, 3, 7, 64, 512, 1024, 4096};
    const int nchunks = (int)(sizeof(chunks) / sizeof(chunks[0]));
    char text[8192];
    char back[8192];
    int fd;
    int c;

    ktest_begin("libc: the data comes back the same, whatever the size of the pieces");

    setup();
    load_corpus();
    KT_CHECK(g_count > 0);

    /* The text is the corpus, written as it is. */
    {
        size_t used = 0;
        int n;

        for (n = 0; n < g_count; n++) {
            size_t len = strlen(g_lines[n]);

            if (used + len + 2 >= sizeof(text)) {
                break;
            }
            memcpy(text + used, g_lines[n], len);
            used += len;
            text[used++] = '\n';
        }
        text[used] = '\0';

        fd = microos_open("/libc.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
        KT_CHECK(fd >= 0);
        KT_CHECK(microos_write(fd, text, used) == (long)used);
        KT_CHECK(microos_close(fd) == 0);
    }

    for (c = 0; c < nchunks; c++) {
        size_t total = 0;
        size_t offset = 0;

        fd = microos_open("/libc.txt", MICROOS_O_RDONLY);
        KT_CHECK(fd >= 0);

        for (;;) {
            long got = microos_read(fd, back + offset, (size_t)chunks[c]);

            if (got <= 0) {
                break;
            }
            offset += (size_t)got;
            total = offset;
            if (offset >= sizeof(back) - 1) {
                break;
            }
        }

        KT_CHECK(microos_close(fd) == 0);
        KT_CHECK(total > 0);
        KT_CHECK_INT_EQ(memcmp(back, text, total), 0);
    }

    teardown();
}

/*
 * The property: what the library prints into a file is the same as what
 * the library of the system prints into a string.
 */
static void test_formatted_output_to_a_file(void)
{
    int fd;
    int n1;
    int n2;
    int i;

    ktest_begin("libc: the formatted output is the same as the one of the system");

    setup();
    load_corpus();

    fd = microos_open("/libc.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    KT_CHECK(fd >= 0);

    for (i = 0; i < g_count; i++) {
        char text[LINE_MAX];

        snprintf(text, sizeof(text), "line %d: %s", i, g_lines[i]);

        n1 = microos_fprintf(fd, "%s\n", text);
        n2 = sys_snprintf(g_reference, sizeof(g_reference), "%s\n", text);
        KT_CHECK_INT_EQ(n1, n2);
    }

    KT_CHECK(microos_close(fd) == 0);

    /* Read it back and compare it with the reference. */
    {
        char back[16384];
        size_t total = 0;

        fd = microos_open("/libc.txt", MICROOS_O_RDONLY);
        KT_CHECK(fd >= 0);

        for (;;) {
            long got = microos_read(fd, back + total, sizeof(back) - total - 1);

            if (got <= 0) {
                break;
            }
            total += (size_t)got;
        }
        KT_CHECK(microos_close(fd) == 0);
        back[total] = '\0';

        /* The reference is the same text, made by the library of the system. */
        size_t expected = 0;

        for (i = 0; i < g_count; i++) {
            char text[LINE_MAX];
            int n;

            snprintf(text, sizeof(text), "line %d: %s", i, g_lines[i]);
            n = sys_snprintf(g_reference + expected, sizeof(g_reference) - expected, "%s\n", text);
            expected += (size_t)n;
        }

        KT_CHECK_INT_EQ(total, expected);
        KT_CHECK_INT_EQ(memcmp(back, g_reference, total), 0);
    }

    teardown();
}

/*
 * The property: the errors are the errors of POSIX, and the same call
 * always gives the same error.
 */
static void test_errors(void)
{
    int fd;

    ktest_begin("libc: the errors are the codes of POSIX");

    setup();

    /* The file that is not there. */
    fd = microos_open("/nothing-here", MICROOS_O_RDONLY);
    KT_CHECK_INT_EQ(fd, -1);
    KT_CHECK_INT_EQ(microos_errno(), 2); /* ENOENT */

    /* The same call gives the same error. */
    fd = microos_open("/nothing-here", MICROOS_O_RDONLY);
    KT_CHECK_INT_EQ(fd, -1);
    KT_CHECK_INT_EQ(microos_errno(), 2);

    /* The descriptor that is not open. */
    KT_CHECK_INT_EQ(microos_close(42), -1);
    KT_CHECK_INT_EQ(microos_errno(), 9); /* EBADF */

    KT_CHECK(microos_read(42, g_buffer, 10) < 0);
    KT_CHECK_INT_EQ(microos_errno(), 9);

    /* The directory that is not there. */
    KT_CHECK_INT_EQ(microos_mkdir("/no-such-dir/file"), -1);
    KT_CHECK_INT_EQ(microos_errno(), 2);

    /* The text of the error is the usual one. */
    KT_CHECK_STR_EQ(microos_strerror(2), "no such file or directory");
    KT_CHECK_STR_EQ(microos_strerror(9), "bad file descriptor");
    KT_CHECK_STR_EQ(microos_strerror(36), "file name too long");
    KT_CHECK_STR_EQ(microos_strerror(10), "no child processes");
    KT_CHECK_STR_EQ(microos_strerror(0), "no error");

    /*
     * The call returns its code with the minus sign of a system call and
     * microos_errno() keeps it positive; both name the same error.
     */
    KT_CHECK_STR_EQ(microos_strerror(-36), "file name too long");
    KT_CHECK_STR_EQ(microos_strerror(-10), "no child processes");
    KT_CHECK_STR_NE(microos_strerror(-36), "unknown error");
    KT_CHECK_STR_NE(microos_strerror(-10), "unknown error");

    teardown();
}

/*
 * The property: the console of the system accepts the output of the
 * library and counts the characters.
 */
static void test_console(void)
{
    int n;

    ktest_begin("libc: the console takes the output of the library");

    setup();

    n = microos_fprintf(1, "%s", "");
    KT_CHECK_INT_EQ(n, 0);

    /* The number of the characters is the number that was asked for. */
    n = microos_snprintf(g_buffer, sizeof(g_buffer), "%d-%s-%.2f", 42, "text", 1.5);
    KT_CHECK_INT_EQ(n, (int)strlen(g_buffer));
    KT_CHECK_INT_EQ(strcmp(g_buffer, "42-text-1.50"), 0);

    teardown();
}

/*
 * The property: the memory of the program keeps the data, and the data
 * survives the growth of the block.
 */
static void test_memory_keeps_the_data(void)
{
    struct kmm_stats stats;
    struct kmm_stats baseline;
    char *block;
    int i;

    ktest_begin("libc: the memory of the program keeps the data");

    setup();

    /*
     * The volume of the test is mounted, and the filesystem keeps the map
     * of its free blocks in the allocator while it is: the baseline is the
     * memory of the machine as setup left it, and the program has to give
     * back what it took on top of it.
     */
    kmm_get_stats(&baseline);

    block = (char *)microos_malloc(1000);
    KT_CHECK(block != NULL);

    if (block != NULL) {
        for (i = 0; i < 1000; i++) {
            block[i] = (char)(i & 0xFF);
        }

        for (i = 0; i < 1000; i += 97) {
            KT_CHECK_INT_EQ((unsigned char)block[i], (unsigned char)(i & 0xFF));
        }
        KT_CHECK_INT_EQ((unsigned char)block[999], (unsigned char)(999 & 0xFF));

        /* The growth of the block keeps the data. */
        {
            char *bigger = (char *)microos_realloc(block, 4000);

            KT_CHECK(bigger != NULL);
            if (bigger != NULL) {
                for (i = 0; i < 1000; i += 97) {
                    KT_CHECK_INT_EQ((unsigned char)bigger[i], (unsigned char)(i & 0xFF));
                }
                microos_free(bigger);
                block = NULL;
            }
        }
    }

    microos_free(block);

    /* The memory of the manager is back to what the mount holds. */
    kmm_get_stats(&stats);
    KT_CHECK_INT_EQ(stats.allocations, baseline.allocations);
    KT_CHECK_INT_EQ(stats.total_bytes, baseline.total_bytes);

    teardown();
}

/*
 * The property: the memory of calloc is empty, and the multiplication that
 * overflows gives nothing instead of a small block.
 */
static void test_calloc_is_empty(void)
{
    char *block;
    int i;
    int empty = 1;

    ktest_begin("libc: the memory of calloc is empty");

    setup();

    block = (char *)microos_calloc(64, 4);
    KT_CHECK(block != NULL);

    if (block != NULL) {
        for (i = 0; i < 256; i++) {
            if (block[i] != 0) {
                empty = 0;
            }
        }
        KT_CHECK_INT_EQ(empty, 1);
        microos_free(block);
    }

    /* The multiplication that does not fit gives nothing. */
    KT_CHECK(microos_calloc((size_t)-1, 2) == NULL);

    teardown();
}

/*
 * The property: the values that are not ordinary numbers, and the numbers
 * that do not fit into the integers of the machine, are printed the way
 * the system library prints them.
 */
static void test_special_values_match_the_system(void)
{
    static const double values[] = {
        0.0,   1.5,
        -1.5,  1e30,
        -1e30, 1.7976931348623157e308,
        1e20,  -1.8446744e19,
        1e-30, 18446744073709551616.0,
    };
    static const char *kinds[] = {"%f", "%e", "%.12g", "%08.3f", "%014.3e"};
    size_t i;
    size_t f;

    ktest_begin("libc: the special values are printed like the system prints them");

    setup();

    for (i = 0; i < K_ARRAY_SIZE(values); i++) {
        for (f = 0; f < K_ARRAY_SIZE(kinds); f++) {
            int n1 = microos_snprintf(g_buffer, sizeof(g_buffer), kinds[f], values[i]);
            int n2 = sys_snprintf(g_reference, sizeof(g_reference), kinds[f], values[i]);

            KT_CHECK_INT_EQ(n1, n2);
            KT_CHECK_STR_EQ(g_buffer, g_reference);
        }
    }

    /* The infinity and the NaN come from the library of the system. */
    {
        double specials[4];
        size_t k;

        specials[0] = 0.0;
        specials[1] = strtod("inf", NULL);
        specials[2] = -specials[1];
        specials[3] = strtod("nan", NULL);

        for (k = 0; k < K_ARRAY_SIZE(specials); k++) {
            int n1 = microos_snprintf(g_buffer, sizeof(g_buffer), "%f|%e|%g", specials[k],
                                      specials[k], specials[k]);
            int n2 = sys_snprintf(g_reference, sizeof(g_reference), "%f|%e|%g", specials[k],
                                  specials[k], specials[k]);

            /* The library must not hang on them, and must say the same. */
            KT_CHECK_INT_EQ(n1, n2);
            KT_CHECK_STR_EQ(g_buffer, g_reference);
        }
    }

    /* The short lengths really shorten the number. */
    {
        int n1 = microos_snprintf(g_buffer, sizeof(g_buffer), "%hhu %hd %hhi %hu", 300, 70000, -200,
                                  65535u);
        int n2 = sys_snprintf(g_reference, sizeof(g_reference), "%hhu %hd %hhi %hu", 300, 70000,
                              -200, 65535u);

        KT_CHECK_INT_EQ(n1, n2);
        KT_CHECK_STR_EQ(g_buffer, g_reference);
    }

    /*
     * The zeros of the width are not used when the precision is given.
     * The format is not a literal on purpose: the compiler of the system
     * would warn that its own library ignores the flag.
     */
    {
        const char *fmt = "%08.3d %08d";
        int n1 = microos_snprintf(g_buffer, sizeof(g_buffer), fmt, 7, 7);
        int n2 = sys_snprintf(g_reference, sizeof(g_reference), fmt, 7, 7);

        KT_CHECK_INT_EQ(n1, n2);
        KT_CHECK_STR_EQ(g_buffer, g_reference);
    }

    teardown();
}

/*
 * The property: the conversion of numbers gives the same value and stops
 * at the same place as the library of the system. The input is the real
 * data of the project: the corpus, the text around it and the edges of
 * the range.
 */
/*
 * The conversion with a sign, against the numbers themselves and not against
 * the system: strtol and strtoll negated the magnitude before the test of the
 * range, so every negative number answered LLONG_MIN with ERANGE and
 * atoi("-7") answered 0 (1.6.1).
 */
static void test_signed_numbers_are_numbers(void)
{
    char *end = NULL;

    ktest_begin("libc: a negative number of a conversion is a number and not ERANGE");

    KT_CHECK_INT_EQ((long long)atoll("-7"), -7LL);
    KT_CHECK_INT_EQ((long long)strtol("-42", NULL, 10), -42L);
    KT_CHECK_INT_EQ((long long)atoi("-9"), -9);
    KT_CHECK_INT_EQ((long long)strtoll("-1234567890123", NULL, 10), -1234567890123LL);
    KT_CHECK_INT_EQ((long long)strtoll("7", NULL, 10), 7LL);
    KT_CHECK_INT_EQ((long long)strtoll("-0", NULL, 10), 0LL);
    KT_CHECK_INT_EQ((long long)strtoll("-2147483648", NULL, 10), -2147483648LL);
    KT_CHECK_INT_EQ((long long)strtoll("-9223372036854775808", NULL, 10), LLONG_MIN);

    errno = 0;
    KT_CHECK_INT_EQ((long long)strtoll("9223372036854775808", NULL, 10), LLONG_MAX);
    KT_CHECK_INT_EQ(errno, ERANGE);
    errno = 0;
    KT_CHECK_INT_EQ((long long)strtoll("-9223372036854775809", NULL, 10), LLONG_MIN);
    KT_CHECK_INT_EQ(errno, ERANGE);

    KT_CHECK_INT_EQ((long long)strtoll("-1000000", &end, 16), -16777216LL);
    KT_CHECK(end != NULL && *end == '\0');
}

static void test_numbers_match_the_system(void)
{
    static const char *texts[] = {
        "",
        "   ",
        "abc",
        "0",
        "-0",
        "1",
        "+42",
        "-42",
        "0777",
        "0x1f",
        "0X1Fz",
        "z",
        "36zzzz",
        "  -12abc",
        "12.99",
        "99999999999999999999999",
        "-99999999999999999999999",
        "18446744073709551615",
        "18446744073709551616",
        "9223372036854775807",
        "9223372036854775808",
        "-9223372036854775808",
        "-9223372036854775809",
    };
    static const int bases[] = {0, 2, 8, 10, 16, 36};
    size_t i;
    int b;
    int checked = 0;

    ktest_begin("libc: the conversion of numbers agrees with the system");

    setup();
    load_corpus();

    for (b = 0; b < (int)(sizeof(bases) / sizeof(bases[0])); b++) {
        for (i = 0; i < K_ARRAY_SIZE(texts); i++) {
            char *ours_end = NULL;
            char *their_end = NULL;
            unsigned long ours_u = microos_strtoul(texts[i], &ours_end, bases[b]);
            unsigned long their_u = sys_strtoul(texts[i], &their_end, bases[b]);

            KT_CHECK_INT_EQ((int)(ours_end - texts[i]), (int)(their_end - texts[i]));
            KT_CHECK_INT_EQ((int)ours_u, (int)their_u);
            KT_CHECK(ours_u == their_u);

            ours_end = NULL;
            their_end = NULL;
            {
                long ours_l = microos_strtol(texts[i], &ours_end, bases[b]);
                long their_l = sys_strtol(texts[i], &their_end, bases[b]);

                KT_CHECK_INT_EQ((int)(ours_end - texts[i]), (int)(their_end - texts[i]));
                KT_CHECK(ours_l == their_l);
            }

            checked++;
        }

        /* The real numbers of the project, the same data for both. */
        for (i = 0; i < (size_t)g_count; i++) {
            char *ours_end = NULL;
            char *their_end = NULL;
            unsigned long ours_u = microos_strtoul(g_lines[i], &ours_end, bases[b]);
            unsigned long their_u = sys_strtoul(g_lines[i], &their_end, bases[b]);

            KT_CHECK_INT_EQ((int)(ours_end - g_lines[i]), (int)(their_end - g_lines[i]));
            KT_CHECK(ours_u == their_u);

            checked++;
        }
    }

    KT_CHECK(checked > 0);

    /* The conversion that fails says so with the number of POSIX. */
    {
        char *end = NULL;
        unsigned long value = microos_strtoul("99999999999999999999999", &end, 10);

        KT_CHECK(value == (unsigned long)-1);
        KT_CHECK_INT_EQ(microos_errno(), MICROOS_ERANGE);
    }

    teardown();
}

/*
 * The property: chmod and chown from the library change the numbers the
 * kernel reports, and the errors are the errors of POSIX. The library
 * checks the width of the two numbers before the kernel is asked.
 */
static void test_permissions(void)
{
    struct vfs_stat info;
    k_ssize_t got;
    int fd;

    ktest_begin("libc: chmod and chown change the mode and the owner");

    setup();

    fd = microos_open("/lib-mode.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    KT_CHECK(fd >= 0);
    KT_CHECK(microos_close(fd) == 0);

    KT_CHECK_INT_EQ(microos_chmod("/lib-mode.txt", 0600), 0);
    KT_CHECK_INT_EQ(microos_errno(), 0);

    KT_CHECK_INT_EQ(microos_chown("/lib-mode.txt", 9), 0);
    KT_CHECK_INT_EQ(ksys_stat("/lib-mode.txt", &info), 0);
    KT_CHECK_INT_EQ(info.mode, 0600);
    KT_CHECK_INT_EQ(info.owner, 9);

    /*
     * The mode is real: a file of 0400 is opened to be written to by root,
     * which passes the triads, and refused to a task of another uid, which
     * reads the triad of the others.
     */
    KT_CHECK_INT_EQ(microos_chmod("/lib-mode.txt", 0400), 0);
    fd = microos_open("/lib-mode.txt", MICROOS_O_WRONLY);
    KT_CHECK(fd >= 0);
    if (fd >= 0) {
        KT_CHECK(microos_close(fd) == 0);
    }

    task_set_uid(task_self(), 7);
    KT_CHECK_INT_EQ(microos_open("/lib-mode.txt", MICROOS_O_WRONLY), -1);
    KT_CHECK_INT_EQ(microos_errno(), 1); /* EPERM */
    task_set_uid(task_self(), 0);

    /* The numbers a record of the filesystem cannot hold are refused here. */
    KT_CHECK_INT_EQ(microos_chmod("/lib-mode.txt", 01000), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22); /* EINVAL */
    KT_CHECK_INT_EQ(microos_chown("/lib-mode.txt", 0x8000u), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22);

    /* And an object that is not there gives the error of POSIX. */
    KT_CHECK_INT_EQ(microos_chmod("/nothing-here", 0644), -1);
    KT_CHECK_INT_EQ(microos_errno(), 2); /* ENOENT */

    /*
     * The directory flag of the library reaches the kernel. Without it the
     * open of a directory is EISDIR; with it the descriptor reads the
     * entries through readdir.
     */
    KT_CHECK_INT_EQ(microos_mkdir("/lib-dir"), 0);
    fd = microos_open("/lib-dir/one.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    KT_CHECK(fd >= 0);
    if (fd >= 0) {
        KT_CHECK(microos_close(fd) == 0);
    }

    KT_CHECK_INT_EQ(microos_open("/lib-dir", MICROOS_O_RDONLY), -1);
    KT_CHECK_INT_EQ(microos_errno(), 21); /* EISDIR */

    fd = microos_open("/lib-dir", MICROOS_O_RDONLY | MICROOS_O_DIRECTORY);
    KT_CHECK(fd >= 0);
    if (fd >= 0) {
        struct vfs_dirent entries[4];
        int saw_one = 0;
        int n;
        int j;

        memset(entries, 0, sizeof(entries));
        got = ksys_readdir(fd, entries, sizeof(entries));
        KT_CHECK(got >= (k_ssize_t)sizeof(struct vfs_dirent));
        n = (int)(got / (k_ssize_t)sizeof(struct vfs_dirent));
        for (j = 0; j < n; j++) {
            if (strcmp(entries[j].name, "one.txt") == 0) {
                saw_one = 1;
            }
        }
        KT_CHECK(saw_one);
        KT_CHECK(microos_close(fd) == 0);
    }

    /* A file is not a directory, even when the flags ask for one. */
    KT_CHECK_INT_EQ(microos_open("/lib-dir/one.txt", MICROOS_O_RDONLY | MICROOS_O_DIRECTORY), -1);
    KT_CHECK_INT_EQ(microos_errno(), 20); /* ENOTDIR */

    /* The flag of a directory goes with O_RDONLY and nothing else. */
    KT_CHECK_INT_EQ(microos_open("/lib-dir", MICROOS_O_WRONLY | MICROOS_O_DIRECTORY), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22); /* EINVAL */

    teardown();
}

/*
 * The property: statx of the library reports the numbers of the kernel and
 * the moments of the record, and the errors are the errors of POSIX.
 */
static void test_statx(void)
{
    struct microos_statx info;
    int fd;

    ktest_begin("libc: statx reports the object and its moments");

    setup();

    fd = microos_open("/lib-statx.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    KT_CHECK(fd >= 0);
    if (fd >= 0) {
        KT_CHECK(microos_write(fd, "hello", 5) == 5);
        KT_CHECK(microos_close(fd) == 0);
    }

    memset(&info, 0, sizeof(info));
    KT_CHECK_INT_EQ(microos_statx("/lib-statx.txt", &info), 0);
    KT_CHECK_INT_EQ(microos_errno(), 0);
    KT_CHECK_INT_EQ(info.size, 5u);
    KT_CHECK_INT_EQ(info.type, 1u);
    KT_CHECK_INT_EQ(info.mode, MFS_MODE_DEFAULT);
    KT_CHECK_INT_EQ(info.owner, 0u);
    KT_CHECK(info.inode != 0u);

    KT_CHECK_INT_EQ(microos_mkdir("/lib-statx-dir"), 0);
    KT_CHECK_INT_EQ(microos_statx("/lib-statx-dir", &info), 0);
    KT_CHECK_INT_EQ(info.type, 2u);

    /* An object that is not there is ENOENT, not a zeroed answer. */
    KT_CHECK_INT_EQ(microos_statx("/lib-statx-missing", &info), -1);
    KT_CHECK_INT_EQ(microos_errno(), 2);

    /* A NULL path or a NULL answer is a mistake of the caller. */
    KT_CHECK_INT_EQ(microos_statx(NULL, &info), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22);
    KT_CHECK_INT_EQ(microos_statx("/lib-statx.txt", NULL), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22);

    teardown();
}

/*
 * The property: execve of the library does not come back on success, and
 * every refusal it does come back with is the code of POSIX - including the
 * ENOSYS of the machine that cannot run a program at all, which is what the
 * simulator says for a file of the format of the system.
 */
#if KERNEL_EXEC
static void test_execve(void)
{
    static const char junk[] = "not a program of this system, honestly\n";
    int fd;

    ktest_begin("libc: execve reports the reason it did not run");

    setup();

    /* A file that is not there. */
    KT_CHECK_INT_EQ(microos_execve("/no/such/program", NULL), -1);
    KT_CHECK_INT_EQ(microos_errno(), 2); /* ENOENT */

    /* A directory is not a program. */
    KT_CHECK_INT_EQ(microos_execve("/", NULL), -1);
    KT_CHECK_INT_EQ(microos_errno(), 21); /* EISDIR */

    /* A file that is not an image of the format of the system. */
    fd = microos_open("/lib-junk", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    KT_CHECK(fd >= 0);
    if (fd >= 0) {
        KT_CHECK(microos_write(fd, junk, sizeof(junk) - 1) == (long)(sizeof(junk) - 1));
        KT_CHECK(microos_close(fd) == 0);
    }
    KT_CHECK_INT_EQ(microos_chmod("/lib-junk", 0755), 0);
    KT_CHECK_INT_EQ(microos_execve("/lib-junk", NULL), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22); /* EINVAL: no image, no MOX1 */

    /* A NULL path is a mistake of the caller, caught before the kernel. */
    KT_CHECK_INT_EQ(microos_execve(NULL, NULL), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22);

    teardown();
}
#endif /* KERNEL_EXEC */

/*
 * The property: pipe and dup2 of the library are the calls of POSIX - two
 * descriptors of one pipe, the output of a number sent to a file, and the
 * code of the error in microos_errno().
 */
static void test_pipe_and_dup2(void)
{
    char buf[16];
    int ends[2];
    int fd;

    ktest_begin("libc: pipe and dup2 are the calls of POSIX");

    setup();

    KT_CHECK_INT_EQ(microos_pipe(ends), 0);
    KT_CHECK_INT_EQ(microos_errno(), 0);
    KT_CHECK(ends[0] != ends[1]);
    KT_CHECK_INT_EQ((int)microos_write(ends[1], "libc", 4), 4);
    memset(buf, 0, sizeof(buf));
    KT_CHECK_INT_EQ((int)microos_read(ends[0], buf, sizeof(buf)), 4);
    KT_CHECK_STR_EQ(buf, "libc");
    KT_CHECK_INT_EQ(microos_close(ends[0]), 0);
    KT_CHECK_INT_EQ(microos_close(ends[1]), 0);

    /* A write with the reading end closed is EPIPE, and the library names
     * it as such instead of keeping the code of the system call. */
    KT_CHECK_INT_EQ(microos_pipe(ends), 0);
    KT_CHECK_INT_EQ(microos_close(ends[0]), 0);
    KT_CHECK_INT_EQ(microos_write(ends[1], "x", 1), -1);
    KT_CHECK_INT_EQ(microos_errno(), 32); /* EPIPE */
    KT_CHECK_STR_EQ(microos_strerror(microos_errno()), "broken pipe");
    KT_CHECK_INT_EQ(microos_close(ends[1]), 0);

    /* dup2 sends the output of a number to a file, and the copy outlives
     * the descriptor it was made from. */
    fd = microos_open("/lib-pipe.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    KT_CHECK(fd >= 0);
    KT_CHECK_INT_EQ(microos_dup2(fd, 1), 1);
    KT_CHECK_INT_EQ(microos_close(fd), 0);
    KT_CHECK_INT_EQ((int)microos_write(1, "redirected", 10), 10);
    KT_CHECK_INT_EQ(microos_close(1), 0);

    fd = microos_open("/lib-pipe.txt", MICROOS_O_RDONLY);
    KT_CHECK(fd >= 0);
    memset(buf, 0, sizeof(buf));
    KT_CHECK_INT_EQ((int)microos_read(fd, buf, sizeof(buf)), 10);
    KT_CHECK_STR_EQ(buf, "redirected");
    KT_CHECK_INT_EQ(microos_close(fd), 0);

    /* The mistakes of the caller are caught by the library, and the
     * numbers it answers are the ones of POSIX. */
    KT_CHECK_INT_EQ(microos_pipe(NULL), -1);
    KT_CHECK_INT_EQ(microos_errno(), 22); /* EINVAL */
    KT_CHECK_INT_EQ(microos_dup2(-1, 0), -1);
    KT_CHECK_INT_EQ(microos_errno(), 9); /* EBADF */
    KT_CHECK_INT_EQ(microos_dup2(0, 1), -1);
    KT_CHECK_INT_EQ(microos_errno(), 9);

    teardown();
}

/*
 * The property: the wrappers of the limits are the calls with the errno of
 * POSIX. The test runs in a task of its own: a limit belongs to the task and
 * the runner is one task for every test of the library.
 */
static int g_limit_rc[10];
static struct microos_rlimit g_limit_set;
static unsigned long long g_limit_fds;

static void limits_worker(void *arg)
{
    uint64_t value = 0;
    int fds[2];

    K_UNUSED(arg);

    g_limit_rc[0] = microos_getrlimits(&g_limit_set);
    g_limit_rc[1] = microos_getlimit(MICROOS_RLIMIT_FDS, &value);
    g_limit_fds = value;
    g_limit_rc[2] = microos_getlimit(0, &value);
    g_limit_rc[3] = microos_errno();
    g_limit_rc[4] = microos_getlimit(MICROOS_RLIMIT_FDS, NULL);
    g_limit_rc[5] = microos_errno();

    /* Two descriptors, and the third open is EMFILE. */
    g_limit_rc[6] = microos_setlimit(MICROOS_RLIMIT_FDS, 2);
    fds[0] = microos_open("/lim0.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    fds[1] = microos_open("/lim1.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    g_limit_rc[7] = microos_open("/lim2.txt", MICROOS_O_WRONLY | MICROOS_O_CREAT | MICROOS_O_TRUNC);
    g_limit_rc[8] = microos_errno();
    if (fds[0] >= 0) {
        microos_close(fds[0]);
    }
    if (fds[1] >= 0) {
        microos_close(fds[1]);
    }
    /* The ceiling is not reachable from the task again. */
    g_limit_rc[9] = microos_setlimit(MICROOS_RLIMIT_FDS, MICROOS_RLIMIT_FDS + 1);
}

static void test_limits(void)
{
    struct task *worker;

    ktest_begin("libc: the limit wrappers keep the policy and the errno");

    setup();

    worker = task_create("libc-limits", limits_worker, NULL, TASK_PRIO_DEFAULT);
    KT_CHECK(worker != NULL);

    if (worker != NULL) {
        KT_CHECK_INT_EQ(task_wait(worker->pid, NULL, 2000), 0);

        KT_CHECK_INT_EQ(g_limit_rc[0], 0);
        KT_CHECK_INT_EQ((int)g_limit_set.memory, (int)task_memory_limit());
        KT_CHECK_INT_EQ((int)g_limit_set.cpu_ms, (int)KSYS_RLIMIT_CPU_MAX);
        KT_CHECK_INT_EQ((int)g_limit_set.fds, (int)KSYS_RLIMIT_FDS_MAX);
        KT_CHECK_INT_EQ(g_limit_rc[1], 0);
        KT_CHECK_INT_EQ((int)g_limit_fds, KSYS_RLIMIT_FDS_MAX);
        KT_CHECK_INT_EQ(g_limit_rc[2], -1);
        KT_CHECK_INT_EQ(g_limit_rc[3], 22); /* EINVAL */
        KT_CHECK_INT_EQ(g_limit_rc[4], -1);
        KT_CHECK_INT_EQ(g_limit_rc[5], 22);
        KT_CHECK_INT_EQ(g_limit_rc[6], 0);
        KT_CHECK_INT_EQ(g_limit_rc[7], -1);
        KT_CHECK_INT_EQ(g_limit_rc[8], 24); /* EMFILE */
        KT_CHECK_INT_EQ(g_limit_rc[9], -1);
    }

    teardown();
}

void test_libc(void)
{
    test_float_matches_the_system();
    test_special_values_match_the_system();
    test_signed_numbers_are_numbers();
    test_numbers_match_the_system();
    test_integer_matches_the_system();
    test_string_matches_the_system();
    test_write_and_read();
    test_formatted_output_to_a_file();
    test_errors();
    test_console();
    test_memory_keeps_the_data();
    test_calloc_is_empty();
    test_permissions();
    test_statx();
    test_pipe_and_dup2();
    test_limits();
#if KERNEL_EXEC
    test_execve();
#endif
}
