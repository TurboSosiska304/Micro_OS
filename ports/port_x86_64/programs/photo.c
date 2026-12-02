/*
 * Micro OS — /bin/photo, a JPEG image through the present path (1.7).
 *
 * The program opens a file, decodes a baseline JPEG into a surface of the
 * picture, presents the surface through /dev/fb0 (FBIO_PRESENT: the device
 * flips it when it can, and the kernel copies it into the framebuffer when
 * it cannot) and waits for a key. The number it prints is the time of the
 * decode and the present: the gate reads it and the picture is on the screen.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kernel/fb.h"
#include "kernel/input.h"
#include "kernel/ksys.h"
#include "prog.h"
#include "tjpgd.h"

struct photo_file {
    const uint8_t *data;
    size_t size;
    size_t pos;
};

struct photo_out {
    void *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    k_u8_t format;
    size_t bytes;
    int oob;
};

static inline k_u32_t rgb565_to_xrgb8888(k_u16_t p)
{
    k_u32_t r = (k_u32_t)((p >> 11) & 0x1Fu);
    k_u32_t g = (k_u32_t)((p >> 5) & 0x3Fu);
    k_u32_t b = (k_u32_t)(p & 0x1Fu);

    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return (r << 16) | (g << 8) | b;
}

struct photo_ctx {
    struct photo_file file;
    struct photo_out out;
};

static size_t photo_in(JDEC *jd, uint8_t *buf, size_t nbyte)
{
    struct photo_ctx *ctx = (struct photo_ctx *)jd->device;
    struct photo_file *file = &ctx->file;
    size_t left = file->size - file->pos;

    if (nbyte > left) {
        nbyte = left;
    }
    if (buf != NULL) {
        memcpy(buf, file->data + file->pos, nbyte);
    }
    file->pos += nbyte;
    return nbyte;
}

static int photo_out(JDEC *jd, void *bitmap, JRECT *rect)
{
    struct photo_ctx *ctx = (struct photo_ctx *)jd->device;
    struct photo_out *out = &ctx->out;
    uint16_t *src = (uint16_t *)bitmap;
    uint32_t bw = (uint32_t)(rect->right - rect->left + 1);
    uint32_t bh = (uint32_t)(rect->bottom - rect->top + 1);
    uint32_t y;

    for (y = 0; y < bh; y++) {
        uint32_t dy = (uint32_t)rect->top + y;
        uint32_t dx0 = (uint32_t)rect->left;
        uint32_t copy_w = bw;
        uint32_t x;

        if (dy >= out->height) {
            break;
        }
        if (dx0 >= out->width) {
            continue;
        }
        if (dx0 + copy_w > out->width) {
            copy_w = out->width - dx0;
        }
        for (x = 0; x < copy_w; x++) {
            uint32_t dx = dx0 + x;
            size_t off;
            size_t bpp = fb_pixel_bytes(out->format);

            off = ((size_t)dy * (size_t)out->pitch + (size_t)dx) * bpp;
            if (off + bpp > out->bytes) {
                char line[96];
                int n =
                    snprintf(line, sizeof(line), "photo: present index out of range y=%u x=%u\n",
                             (unsigned)dy, (unsigned)dx);
                if (n > 0) {
                    (void)write(1, line, (size_t)n);
                }
                out->oob = 1;
                return 0;
            }

            if (out->format == FB_FORMAT_XRGB8888) {
                ((k_u32_t *)out->pixels)[(size_t)dy * (size_t)out->pitch + (size_t)dx] =
                    rgb565_to_xrgb8888(src[(size_t)y * bw + x]);
            } else {
                ((uint16_t *)out->pixels)[(size_t)dy * (size_t)out->pitch + (size_t)dx] =
                    src[(size_t)y * bw + x];
            }
        }
    }

    return 1;
}

static uint8_t *read_file(const char *path, size_t *size_out)
{
    struct stat st;
    int fd = open(path, O_RDONLY);
    uint8_t *buf;
    size_t got = 0;

    if (fd < 0) {
        return NULL;
    }
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        (void)close(fd);
        return NULL;
    }
    buf = (uint8_t *)malloc((size_t)st.st_size);
    if (buf == NULL) {
        (void)close(fd);
        return NULL;
    }
    while (got < (size_t)st.st_size) {
        size_t want = (size_t)st.st_size - got;
        if (want > 4096u) {
            want = 4096u;
        }
        ssize_t n = read(fd, buf + got, want);
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
    }
    (void)close(fd);
    if (got == 0) {
        free(buf);
        return NULL;
    }
    *size_out = got;
    return buf;
}

static void wait_key(void)
{
    int fd = open("/dev/input0", O_RDONLY);
    int tries;

    if (fd < 0) {
        usleep(5000000u);
        return;
    }
    for (tries = 0; tries < 6000; tries++) {
        struct input_event event;
        ssize_t n = read(fd, &event, sizeof(event));

        if (n == (ssize_t)sizeof(event) && event.value == INPUT_VALUE_PRESS) {
            break;
        }
        usleep(10000u);
    }
    (void)close(fd);
}

int main(int argc, char *const argv[], char *const envp[])
{
    static uint8_t work[4096];
    struct photo_ctx ctx;
    struct fb_info info;
    struct fb_present_surface request;
    JDEC jd;
    JRESULT jr;
    uint8_t *jpeg;
    size_t jpeg_size = 0;
    size_t bytes;
    int fd;
    long t0;
    long t1;
    long rc;
    uint8_t scale = 0;
    unsigned out_w;
    unsigned out_h;
    char line[96];
    int n;

    (void)envp;

    if (argc < 2 || argv[1] == NULL) {
        (void)write(1, "photo: usage: photo FILE\n", 25);
        return 1;
    }

    jpeg = read_file(argv[1], &jpeg_size);
    if (jpeg == NULL) {
        n = snprintf(line, sizeof(line), "photo: cannot read %s\n", argv[1]);
        if (n > 0) {
            (void)write(1, line, (size_t)n);
        }
        return 1;
    }

    ctx.file.data = jpeg;
    ctx.file.size = jpeg_size;
    ctx.file.pos = 0;

    jr = jd_prepare(&jd, photo_in, work, sizeof(work), &ctx);
    if (jr != JDR_OK) {
        n = snprintf(line, sizeof(line), "photo: jpeg prepare failed %d\n", (int)jr);
        if (n > 0) {
            (void)write(1, line, (size_t)n);
        }
        free(jpeg);
        return 1;
    }

    fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) {
        (void)write(1, "photo: no /dev/fb0\n", 19);
        free(jpeg);
        return 1;
    }
    if (read(fd, &info, sizeof(info)) != (long)sizeof(info)) {
        (void)write(1, "photo: cannot read fb info\n", 27);
        (void)close(fd);
        free(jpeg);
        return 1;
    }
    if (info.format != FB_FORMAT_RGB565 && info.format != FB_FORMAT_XRGB8888) {
        n = snprintf(line, sizeof(line), "photo: unsupported fb format %u\n",
                     (unsigned)info.format);
        if (n > 0) {
            (void)write(1, line, (size_t)n);
        }
        (void)close(fd);
        free(jpeg);
        return 1;
    }

#if JD_USE_SCALE
    while (scale < 3 && ((jd.width >> scale) > info.width || (jd.height >> scale) > info.height)) {
        scale++;
    }
#endif
    out_w = (unsigned)(jd.width >> scale);
    out_h = (unsigned)(jd.height >> scale);

    bytes = (size_t)info.pitch * (size_t)info.height * (size_t)fb_pixel_bytes(info.format);
    ctx.out.pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ctx.out.pixels == MAP_FAILED) {
        (void)write(1, "photo: mmap failed\n", 19);
        (void)close(fd);
        free(jpeg);
        return 1;
    }
    memset(ctx.out.pixels, 0, bytes);
    ctx.out.width = info.width;
    ctx.out.height = info.height;
    ctx.out.pitch = info.pitch;
    ctx.out.format = info.format;
    ctx.out.bytes = bytes;
    ctx.out.oob = 0;

    t0 = prog_uptime();
    jr = jd_decomp(&jd, photo_out, scale);

    if (ctx.out.oob != 0) {
        (void)munmap(ctx.out.pixels, bytes);
        (void)close(fd);
        free(jpeg);
        return 1;
    }

    if (jr != JDR_OK) {
        n = snprintf(line, sizeof(line), "photo: jpeg decode failed %d\n", (int)jr);
        if (n > 0) {
            (void)write(1, line, (size_t)n);
        }
        (void)munmap(ctx.out.pixels, bytes);
        (void)close(fd);
        free(jpeg);
        return 1;
    }

    rc = prog_call(KSYS_IOCTL, fd, (long)FBIO_TAKE, 0, 0, 0, 0);
    if (rc < 0) {
        (void)write(1, "photo: FBIO_TAKE failed\n", 24);
        (void)munmap(ctx.out.pixels, bytes);
        (void)close(fd);
        free(jpeg);
        return 1;
    }

    request.base = (k_u64_t)(uintptr_t)ctx.out.pixels;
    request.width = info.width;
    request.height = info.height;
    request.pitch = info.pitch;
    rc = prog_call(KSYS_IOCTL, fd, (long)FBIO_PRESENT, (long)(uintptr_t)&request, 0, 0, 0);
    t1 = prog_uptime();

    if (rc < 0) {
        n = snprintf(line, sizeof(line), "photo: present failed %ld\n", rc);
        if (n > 0) {
            (void)write(1, line, (size_t)n);
        }
        (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
        (void)munmap(ctx.out.pixels, bytes);
        (void)close(fd);
        free(jpeg);
        return 1;
    }

    n = snprintf(line, sizeof(line), "photo: %ux%u in %ld ms\n", out_w, out_h, (long)(t1 - t0));
    if (n > 0) {
        (void)write(1, line, (size_t)n);
    }
    (void)write(1, "photo: frame presented\n", 23);

    wait_key();

    (void)prog_call(KSYS_IOCTL, fd, (long)FBIO_GIVE, 0, 0, 0, 0);
    (void)munmap(ctx.out.pixels, bytes);
    (void)close(fd);
    free(jpeg);
    return 0;
}
