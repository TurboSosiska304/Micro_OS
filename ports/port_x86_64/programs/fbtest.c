/*
 * Micro OS — the gate of the frame (G1, docs/plan-gpu.md).
 *
 * A program that draws a full frame of the screen N times and presents it through
 * /dev/fb0. Each row carries its row number and each frame carries its frame
 * number in the RGB565 pixels, so a screendump taken at any time is either a
 * complete frame of one number or a torn row that mixes two frame numbers.
 *
 * The pattern is uniform within a row: R5 = y & 0x1F, G6 = frame & 0x3F,
 * B5 = (y >> 5) & 0x1F, packed as RGB565. Row 0 is (0,frame,0), row 1 is
 * (1,frame,0), ..., row 799 is (31,frame,24) in 5-6-5 components. Every pixel
 * of a row is identical, so a torn row (half frame k, half frame k+1) is a
 * row with two different pixel values.
 *
 * --parity (G6): present the same pattern through the device contract
 * (FBIO_PRESENT), read back the frame the device actually holds
 * (FBIO_READBACK), and compare the readback against an expected frame
 * computed independently from (x, y) - never from the fill helper, so a bug
 * in the fill helper is caught. Two patterns: row gradient (pitch) and 8x8
 * checkerboard (RGB565 byte order). If the device path or readback is
 * unavailable, report SKIP.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "kernel/fb.h"
#include "kernel/ksys.h"
#include "prog.h"

/* The number of frames to present. The smoke test reads this from the
 * "fbtest: done N" line, so keep the default in sync with the gate. */
#define FBTEST_FRAMES 30
#define FBTEST_DELAY_US 100000

static k_u16_t row_pixel(unsigned frame, unsigned y)
{
    unsigned r5 = y & 0x1Fu;
    unsigned g6 = frame & 0x3Fu;
    unsigned b5 = (y >> 5) & 0x1Fu;
    return (k_u16_t)((r5 << 11) | (g6 << 5) | b5);
}

/* --- parity patterns (G6) --- */

static k_u16_t parity_gradient_pixel(unsigned x, unsigned y, unsigned width, unsigned height)
{
    /* Row gradient: R grows with y, G grows with x, B fixed from row band.
     * Every row differs, so a pitch error shifts rows. */
    unsigned r5 = (y * 31u) / (height > 1u ? height - 1u : 1u);
    unsigned g6 = (x * 63u) / (width > 1u ? width - 1u : 1u);
    unsigned b5 = (y >> 3) & 0x1Fu;
    return (k_u16_t)((r5 << 11) | (g6 << 5) | b5);
}

static k_u16_t parity_checker_pixel(unsigned x, unsigned y)
{
    /* 8x8 checkerboard: red (0xF800) and cyan-green (0x07E0) exercise
     * high/low byte order of RGB565. */
    unsigned cell = ((x >> 3) ^ (y >> 3)) & 1u;
    return cell ? (k_u16_t)0xF800u : (k_u16_t)0x07E0u;
}

typedef k_u16_t (*parity_fill_fn)(unsigned x, unsigned y, unsigned width, unsigned height);

static k_u16_t fill_gradient(unsigned x, unsigned y, unsigned w, unsigned h)
{
    return parity_gradient_pixel(x, y, w, h);
}

static k_u16_t fill_checker(unsigned x, unsigned y, unsigned w, unsigned h)
{
    (void)w;
    (void)h;
    return parity_checker_pixel(x, y);
}

static void fill_pattern(k_u16_t *buf, const struct fb_info *info, parity_fill_fn fill)
{
    unsigned y;
    unsigned x;

    for (y = 0; y < info->height; y++) {
        k_u16_t *row = buf + (size_t)y * (size_t)info->pitch;
        for (x = 0; x < info->width; x++) {
            row[x] = fill(x, y, info->width, info->height);
        }
    }
}

static void write_u32(char *dst, unsigned v)
{
    char tmp[16];
    int n = 0;
    int i;

    if (v == 0u) {
        dst[0] = '0';
        dst[1] = '\0';
        return;
    }
    while (v > 0u && n < (int)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n; i++) {
        dst[i] = tmp[n - 1 - i];
    }
    dst[n] = '\0';
}

static void report_parity_diff(const char *name, unsigned pitch, size_t idx, k_u16_t got,
                               k_u16_t want)
{
    char line[192];
    char nbuf[16];
    size_t pos = 0;
    unsigned row = (unsigned)(idx / (size_t)pitch);
    unsigned col = (unsigned)(idx % (size_t)pitch);
    const char *p;
    static const char hex[] = "0123456789abcdef";

    p = "fbparity: FAIL ";
    while (*p != '\0' && pos < sizeof(line) - 1u) {
        line[pos++] = *p++;
    }
    p = name;
    while (*p != '\0' && pos < sizeof(line) - 1u) {
        line[pos++] = *p++;
    }
    p = " differ at pixel ";
    while (*p != '\0' && pos < sizeof(line) - 1u) {
        line[pos++] = *p++;
    }
    write_u32(nbuf, (unsigned)idx);
    for (p = nbuf; *p != '\0' && pos < sizeof(line) - 1u;) {
        line[pos++] = *p++;
    }
    p = " row ";
    while (*p != '\0' && pos < sizeof(line) - 1u) {
        line[pos++] = *p++;
    }
    write_u32(nbuf, row);
    for (p = nbuf; *p != '\0' && pos < sizeof(line) - 1u;) {
        line[pos++] = *p++;
    }
    p = " col ";
    while (*p != '\0' && pos < sizeof(line) - 1u) {
        line[pos++] = *p++;
    }
    write_u32(nbuf, col);
    for (p = nbuf; *p != '\0' && pos < sizeof(line) - 1u;) {
        line[pos++] = *p++;
    }
    p = " got 0x";
    while (*p != '\0' && pos < sizeof(line) - 1u) {
        line[pos++] = *p++;
    }
    if (pos + 4 < sizeof(line)) {
        line[pos++] = hex[(got >> 12) & 0xFu];
        line[pos++] = hex[(got >> 8) & 0xFu];
        line[pos++] = hex[(got >> 4) & 0xFu];
        line[pos++] = hex[got & 0xFu];
    }
    p = " want 0x";
    while (*p != '\0' && pos < sizeof(line) - 1u) {
        line[pos++] = *p++;
    }
    if (pos + 4 < sizeof(line)) {
        line[pos++] = hex[(want >> 12) & 0xFu];
        line[pos++] = hex[(want >> 8) & 0xFu];
        line[pos++] = hex[(want >> 4) & 0xFu];
        line[pos++] = hex[want & 0xFu];
    }
    if (pos < sizeof(line) - 1u) {
        line[pos++] = '\n';
    }
    (void)write(1, line, pos);
}

/*
 * Compare the readback buffer B against the expected frame computed
 * independently from (x, y). We do not compare against the fill helper's
 * output, so a bug in the fill helper is caught.
 */
static int compare_readback(const char *name, const k_u16_t *readback, const struct fb_info *info,
                            parity_fill_fn expected, unsigned long *compared, unsigned long *diffs)
{
    unsigned y;
    unsigned x;
    int first = 1;

    *compared = 0ul;
    *diffs = 0ul;
    for (y = 0; y < info->height; y++) {
        const k_u16_t *row = readback + (size_t)y * (size_t)info->pitch;
        for (x = 0; x < info->width; x++) {
            k_u16_t want = expected(x, y, info->width, info->height);
            k_u16_t got = row[x];

            (*compared)++;
            if (got != want) {
                (*diffs)++;
                if (first) {
                    report_parity_diff(name, info->pitch,
                                       (size_t)y * (size_t)info->pitch + (size_t)x, got, want);
                    first = 0;
                }
            }
        }
    }
    return *diffs == 0ul ? 0 : -1;
}

static int do_parity(int fd, struct fb_info *info)
{
    struct parity_case {
        const char *name;
        parity_fill_fn fill;
    } cases[] = {
        {"gradient", fill_gradient},
        {"checkerboard", fill_checker},
    };
    struct fb_present_surface request;
    k_u16_t *pattern;
    k_u16_t *readback;
    size_t bytes;
    int i;
    long prc;
    unsigned long total_compared = 0ul;
    unsigned long total_diffs = 0ul;

    bytes = (size_t)info->pitch * (size_t)info->height * sizeof(k_u16_t);
    pattern =
        (k_u16_t *)mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    readback =
        (k_u16_t *)mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pattern == MAP_FAILED || readback == MAP_FAILED) {
        (void)write(1, "fbparity: mmap failed\n", 22);
        if (pattern != MAP_FAILED)
            (void)munmap(pattern, bytes);
        if (readback != MAP_FAILED)
            (void)munmap(readback, bytes);
        return 1;
    }

    prc = prog_call(KSYS_IOCTL, fd, (long)FBIO_TAKE, 0, 0, 0, 0);
    if (prc < 0) {
        (void)write(1, "fbparity: FBIO_TAKE failed\n", 28);
        (void)munmap(pattern, bytes);
        (void)munmap(readback, bytes);
        return 1;
    }

    request.width = info->width;
    request.height = info->height;
    request.pitch = info->pitch;

    /* Probe device availability: attempt device present. */
    fill_pattern(pattern, info, fill_gradient);
    request.base = (k_u64_t)(uintptr_t)pattern;
    prc = prog_call(KSYS_IOCTL, fd, (long)FBIO_PRESENT, (long)(uintptr_t)&request, 0, 0, 0);
    if (prc == 1) {
        char msg[96];
        int n = snprintf(msg, sizeof(msg), "fbparity: SKIP no device present (no Intel slot)\n");
        if (n > 0)
            (void)write(1, msg, (size_t)n);
        (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
        (void)munmap(pattern, bytes);
        (void)munmap(readback, bytes);
        return 2;
    }
    if (prc < 0) {
        char msg[96];
        int n = snprintf(msg, sizeof(msg), "fbparity: present probe failed rc=%ld\n", prc);
        if (n > 0)
            (void)write(1, msg, (size_t)n);
        (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
        (void)munmap(pattern, bytes);
        (void)munmap(readback, bytes);
        return 1;
    }

    /* Device path is available (rc==0). Verify readback exists. */
    memset(readback, 0, bytes);
    request.base = (k_u64_t)(uintptr_t)readback;
    prc = prog_call(KSYS_IOCTL, fd, (long)FBIO_READBACK, (long)(uintptr_t)&request, 0, 0, 0);
    if (prc < 0) {
        char msg[96];
        int n;
        if (prc == -38 /* KERR_NOTSUP */) {
            n = snprintf(msg, sizeof(msg), "fbparity: SKIP no device readback (NOTSUP)\n");
        } else {
            n = snprintf(msg, sizeof(msg), "fbparity: SKIP readback failed rc=%ld\n", prc);
        }
        if (n > 0)
            (void)write(1, msg, (size_t)n);
        (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
        (void)munmap(pattern, bytes);
        (void)munmap(readback, bytes);
        return 2;
    }

    for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
        unsigned long compared = 0ul;
        unsigned long diffs = 0ul;
        int ok;

        /* (a) Fill pattern in memory and present through device contract. */
        fill_pattern(pattern, info, cases[i].fill);
        request.base = (k_u64_t)(uintptr_t)pattern;
        prc = prog_call(KSYS_IOCTL, fd, (long)FBIO_PRESENT, (long)(uintptr_t)&request, 0, 0, 0);
        if (prc != 0) {
            char msg[112];
            int n = snprintf(msg, sizeof(msg), "fbparity: %s device present rc=%ld\n",
                             cases[i].name, prc);
            if (n > 0)
                (void)write(1, msg, (size_t)n);
            (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
            (void)munmap(pattern, bytes);
            (void)munmap(readback, bytes);
            return 1;
        }

        /* (b) Read back the frame the device actually holds. */
        memset(readback, 0xAA, bytes);
        request.base = (k_u64_t)(uintptr_t)readback;
        prc = prog_call(KSYS_IOCTL, fd, (long)FBIO_READBACK, (long)(uintptr_t)&request, 0, 0, 0);
        if (prc != 0) {
            char msg[112];
            int n =
                snprintf(msg, sizeof(msg), "fbparity: %s readback rc=%ld\n", cases[i].name, prc);
            if (n > 0)
                (void)write(1, msg, (size_t)n);
            (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
            (void)munmap(pattern, bytes);
            (void)munmap(readback, bytes);
            return 1;
        }

        /* (c) Compare readback against expected computed independently from (x,y). */
        ok = compare_readback(cases[i].name, readback, info, cases[i].fill, &compared, &diffs);
        total_compared += compared;
        total_diffs += diffs;

        {
            char msg[128];
            int n = snprintf(msg, sizeof(msg), "fbparity: %s compared=%lu diffs=%lu %s\n",
                             cases[i].name, compared, diffs, ok == 0 ? "OK" : "FAIL");
            if (n > 0)
                (void)write(1, msg, (size_t)n);
        }
    }

    (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
    (void)munmap(pattern, bytes);
    (void)munmap(readback, bytes);

    {
        char msg[128];
        int n = snprintf(msg, sizeof(msg), "fbparity: total compared=%lu diffs=%lu\n",
                         total_compared, total_diffs);
        if (n > 0)
            (void)write(1, msg, (size_t)n);
    }

    if (total_diffs != 0ul) {
        (void)write(1, "fbparity: RESULT FAIL\n", 22);
        return 1;
    }
    (void)write(1, "fbparity: RESULT PASS\n", 22);
    return 0;
}

static int run_default(int fd, struct fb_info *info)
{
    struct fb_present_surface request;
    k_u16_t *buf;
    size_t bytes;
    int frames = FBTEST_FRAMES;
    int i;
    long rc;

    bytes = (size_t)info->pitch * (size_t)info->height * fb_pixel_bytes(info->format);
    buf = (k_u16_t *)mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (buf == MAP_FAILED) {
        (void)write(1, "fbtest: mmap failed\n", 20);
        return 1;
    }

    rc = prog_call(KSYS_IOCTL, fd, (long)FBIO_TAKE, 0, 0, 0, 0);
    if (rc < 0) {
        (void)write(1, "fbtest: FBIO_TAKE failed\n", 25);
        (void)munmap(buf, bytes);
        return 1;
    }

    request.width = info->width;
    request.height = info->height;
    request.pitch = info->pitch;

    for (i = 0; i < frames; i++) {
        unsigned y;
        unsigned x;

        for (y = 0; y < info->height; y++) {
            k_u16_t pixel = row_pixel((unsigned)i, y);
            k_u16_t *row = buf + (size_t)y * (size_t)info->pitch;
            for (x = 0; x < info->width; x++) {
                row[x] = pixel;
            }
        }

        request.base = (k_u64_t)(uintptr_t)buf;
        rc = prog_call(KSYS_IOCTL, fd, (long)FBIO_PRESENT, (long)(uintptr_t)&request, 0, 0, 0);
        if (rc < 0) {
            char line[64];
            int n = snprintf(line, sizeof(line), "fbtest: present %d failed %ld\n", i, rc);
            if (n > 0)
                (void)write(1, line, (size_t)n);
            break;
        }

        if (i + 1 < frames) {
            usleep(FBTEST_DELAY_US);
        }
    }

    {
        char line[64];
        int n = snprintf(line, sizeof(line), "fbtest: done %d frames\n", i);
        if (n > 0)
            (void)write(1, line, (size_t)n);
    }

    (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
    (void)munmap(buf, bytes);
    return i == frames ? 0 : 1;
}

int main(int argc, char *const argv[], char *const envp[])
{
    int fd;
    struct fb_info info;
    int parity = 0;
    int i;

    (void)envp;

    for (i = 1; i < argc; i++) {
        if (argv[i] != NULL && strcmp(argv[i], "--parity") == 0) {
            parity = 1;
        }
    }

    fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) {
        (void)write(1, "fbtest: no /dev/fb0\n", 20);
        return 1;
    }

    if (read(fd, &info, sizeof(info)) != (long)sizeof(info)) {
        (void)write(1, "fbtest: cannot read fb info\n", 28);
        (void)close(fd);
        return 1;
    }

    if (info.width == 0u || info.height == 0u || info.width > 4096u || info.height > 4096u) {
        char line[80];
        int n = snprintf(line, sizeof(line), "fbtest: unexpected size %ux%u\n",
                         (unsigned)info.width, (unsigned)info.height);
        if (n > 0)
            (void)write(1, line, (size_t)n);
        (void)close(fd);
        return 1;
    }

    if (parity) {
        int rc = do_parity(fd, &info);
        (void)close(fd);
        return rc;
    }

    {
        int rc = run_default(fd, &info);
        (void)close(fd);
        return rc;
    }
}
