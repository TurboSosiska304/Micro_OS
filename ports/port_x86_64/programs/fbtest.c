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
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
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

int main(int argc, char *const argv[], char *const envp[])
{
    int fd;
    struct fb_info info;
    struct fb_present_surface request;
    k_u16_t *buf;
    size_t bytes;
    int frames = FBTEST_FRAMES;
    int i;
    long rc;

    (void)argc;
    (void)argv;
    (void)envp;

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

    /*
     * The size of the screen belongs to the machine: the framebuffer of the
     * QEMU is 1280x800 and the panel of a laptop is 1920x1080, and a gate of
     * the frame is not a gate of one panel. The frame is whatever the device
     * reports, and the pattern carries the row in every pixel of the row.
     */
    if (info.width == 0u || info.height == 0u || info.width > 4096u || info.height > 4096u) {
        char line[80];
        int n = snprintf(line, sizeof(line), "fbtest: unexpected size %ux%u\n",
                         (unsigned)info.width, (unsigned)info.height);
        if (n > 0)
            (void)write(1, line, (size_t)n);
        (void)close(fd);
        return 1;
    }

    bytes = (size_t)info.pitch * (size_t)info.height * fb_pixel_bytes(info.format);
    buf = (k_u16_t *)mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (buf == MAP_FAILED) {
        (void)write(1, "fbtest: mmap failed\n", 20);
        (void)close(fd);
        return 1;
    }

    rc = prog_call(KSYS_IOCTL, fd, (long)FBIO_TAKE, 0, 0, 0, 0);
    if (rc < 0) {
        (void)write(1, "fbtest: FBIO_TAKE failed\n", 25);
        (void)munmap(buf, bytes);
        (void)close(fd);
        return 1;
    }

    request.width = info.width;
    request.height = info.height;
    request.pitch = info.pitch;

    for (i = 0; i < frames; i++) {
        unsigned y;
        unsigned x;

        for (y = 0; y < info.height; y++) {
            k_u16_t pixel = row_pixel((unsigned)i, y);
            k_u16_t *row = buf + (size_t)y * (size_t)info.pitch;
            for (x = 0; x < info.width; x++) {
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
    (void)close(fd);
    return i == frames ? 0 : 1;
}
