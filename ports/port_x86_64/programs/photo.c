/*
 * Micro OS — /bin/photo, a JPEG image in a window of the desktop.
 *
 * The program opens a file, decodes a baseline JPEG into the RGB565 surface of
 * its window and commits the picture once. The window is a surface the server
 * of the desktop composites; the console never paints over it and no /dev/fb0
 * is taken. The number it prints is the time of the decode and the commit: the
 * gate reads it and the picture is on the screen.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kernel/errno.h"
#include "kernel/fb.h"
#include "kernel/input.h"
#include "kernel/ksys.h"
#include "prog.h"
#include "tjpgd.h"
#include "ui/wm_client.h"
#include "ui/wm_protocol.h"

struct photo_file {
    const uint8_t *data;
    size_t size;
    size_t pos;
};

struct photo_out {
    k_u16_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    size_t bytes;
    int xoff;
    int yoff;
    int oob;
};

struct photo_ctx {
    struct photo_file file;
    struct photo_out out;
};

struct photo_link {
    void *mapping;
    k_size_t mapping_size;
    unsigned char inbox[WM_MESSAGE_BYTES];
    unsigned inbox_bytes;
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

        if ((int)dy + out->yoff < 0) {
            continue;
        }
        if ((int)dy + out->yoff >= (int)out->height) {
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
            int px = (int)dx + out->xoff;
            int py = (int)dy + out->yoff;
            size_t off;

            if (px < 0 || px >= (int)out->width || py < 0 || py >= (int)out->height) {
                continue;
            }

            off = (size_t)py * (size_t)out->pitch + (size_t)px;
            if ((off + 1u) * sizeof(k_u16_t) > out->bytes) {
                out->oob = 1;
                return 0;
            }

            out->pixels[off] = src[(size_t)y * bw + x];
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
        if (want > 65536u) {
            want = 65536u;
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

static int photo_link_map(void *context, int width, int height, k_u16_t **pixels)
{
    struct photo_link *link = (struct photo_link *)context;
    k_size_t bytes;
    k_size_t size;
    void *mapping;

    if (width <= 0 || height <= 0 || pixels == NULL) {
        return -1;
    }

    bytes = (k_size_t)width * (k_size_t)height * FB_PIXEL_BYTES;
    size = (bytes + KSYS_PAGE_SIZE - 1u) / KSYS_PAGE_SIZE * KSYS_PAGE_SIZE;
    mapping = mmap(NULL, size, KSYS_PROT_READ | KSYS_PROT_WRITE, KSYS_MAP_SHARED, WM_FD_BUFFER, 0);
    if (mapping == MAP_FAILED) {
        return -1;
    }

    link->mapping = mapping;
    link->mapping_size = size;
    *pixels = (k_u16_t *)mapping;
    return 0;
}

static int photo_link_sync(void *context)
{
    struct photo_link *link = (struct photo_link *)context;

    if (link->mapping == NULL || link->mapping_size == 0u) {
        return -1;
    }

    return msync(link->mapping, link->mapping_size);
}

static int photo_link_send(void *context, const struct wm_message *message)
{
    const char *bytes = (const char *)message;
    k_size_t left = sizeof(*message);

    (void)context;
    if (message == NULL) {
        return -1;
    }

    while (left > 0) {
        long put = write(WM_FD_REQUESTS, bytes, left);

        if (put <= 0) {
            return put < 0 ? (int)put : -1;
        }

        bytes += put;
        left -= (k_size_t)put;
    }

    return 0;
}

static int photo_link_recv(void *context, struct wm_message *message, bool wait)
{
    struct photo_link *link = (struct photo_link *)context;

    if (message == NULL) {
        return -1;
    }

    for (;;) {
        long got;

        if (link->inbox_bytes == WM_MESSAGE_BYTES) {
            memcpy(message, link->inbox, WM_MESSAGE_BYTES);
            link->inbox_bytes = 0;
            return 1;
        }

        if (!wait) {
            struct pollfd entry;

            entry.fd = WM_FD_EVENTS;
            entry.events = KSYS_POLLIN;
            entry.revents = 0;
            if (poll(&entry, 1, 0) <= 0) {
                return 0;
            }
        }

        got = read(WM_FD_EVENTS, link->inbox + link->inbox_bytes,
                   WM_MESSAGE_BYTES - link->inbox_bytes);
        if (got < 0) {
            if (got == -KERR_AGAIN) {
                return 0;
            }
            return (int)got;
        }
        if (got == 0) {
            return -1;
        }
        link->inbox_bytes += (unsigned)got;
    }
}

static void photo_wait_key(struct wm_client *client)
{
    for (int tries = 0; tries < 6000; tries++) {
        struct input_event event;
        int rc = wm_client_poll(client, &event);

        if (wm_client_closing(client)) {
            return;
        }
        if (rc == 1 && event.value == INPUT_VALUE_PRESS) {
            return;
        }
        if (rc == 0) {
            usleep(10000u);
        }
    }
}

int main(int argc, char *const argv[], char *const envp[])
{
    static uint8_t work[4096];
    struct photo_ctx ctx;
    struct wm_client client;
    struct photo_link plink;
    struct wm_link link;
    JDEC jd;
    JRESULT jr;
    uint8_t *jpeg;
    size_t jpeg_size = 0;
    long t0;
    long t1;
    uint8_t scale = 0;
    unsigned out_w;
    unsigned out_h;
    int fit_w;
    int fit_h;
    char line[96];
    int n;

    (void)envp;

    if (argc >= 2 && argv[1] != NULL &&
        (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        (void)write(1, "usage: photo FILE\n", 18);
        (void)write(1, "Show a JPEG image in a window.\n", 32);
        return 0;
    }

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

    memset(&plink, 0, sizeof(plink));
    memset(&client, 0, sizeof(client));
    link.context = &plink;
    link.map = photo_link_map;
    link.sync = photo_link_sync;
    link.send = photo_link_send;
    link.recv = photo_link_recv;

    if (ui_surface_create(&client, &link) != 0) {
        (void)write(1, "photo: no window\n", 17);
        free(jpeg);
        return 1;
    }

    fit_w = client.width;
    fit_h = client.height;

    out_w = (unsigned)jd.width;
    out_h = (unsigned)jd.height;
    if ((int)out_w > fit_w || (int)out_h > fit_h) {
        unsigned sw = (unsigned)fit_w;
        unsigned sh = (unsigned)((unsigned long long)out_h * sw / out_w);
        if ((int)sh > fit_h) {
            sh = (unsigned)fit_h;
            sw = (unsigned)((unsigned long long)out_w * sh / out_h);
        }
        out_w = sw;
        out_h = sh;
    }

#if JD_USE_SCALE
    /* Use TJpgDec power-of-two scaling only to keep the temp decode buffer
     * small; the nearest-neighbor scaler below produces the final aspect-fit
     * size so quadrant checks and visual proportions stay correct. */
    while (scale < 3) {
        unsigned dw = (unsigned)(jd.width >> scale);
        unsigned dh = (unsigned)(jd.height >> scale);
        if ((size_t)dw * (size_t)dh * sizeof(k_u16_t) <= 2u * 1024u * 1024u) {
            break;
        }
        scale++;
    }
#endif

    memset(client.pixels, 0, (size_t)client.width * (size_t)client.height * sizeof(k_u16_t));

    ctx.out.pixels = client.pixels;
    ctx.out.width = (uint32_t)client.width;
    ctx.out.height = (uint32_t)client.height;
    ctx.out.pitch = (uint32_t)client.width;
    ctx.out.bytes = (size_t)client.width * (size_t)client.height * sizeof(k_u16_t);
    ctx.out.xoff = ((int)client.width - (int)out_w) / 2;
    ctx.out.yoff = ((int)client.height - (int)out_h) / 2;
    ctx.out.oob = 0;

    t0 = prog_uptime();

    /*
     * Decode at the TJpgDec scale, then nearest-neighbor scale to the
     * aspect-fit target. TJpgDec only scales by powers of two, so the
     * desk-minus-panel case needs this extra step.
     */
    {
        unsigned dec_w = (unsigned)(jd.width >> scale);
        unsigned dec_h = (unsigned)(jd.height >> scale);
        k_u16_t *tmp = NULL;
        size_t tmp_bytes = 0;
        bool need_scale = (dec_w != out_w || dec_h != out_h);

        if (need_scale) {
            int tfd = -1;
            tmp_bytes = (size_t)dec_w * (size_t)dec_h * sizeof(k_u16_t);
            tmp_bytes = (tmp_bytes + KSYS_PAGE_SIZE - 1u) / KSYS_PAGE_SIZE * KSYS_PAGE_SIZE;
            tmp = (k_u16_t *)mmap(NULL, tmp_bytes, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (tmp == MAP_FAILED) {
                tfd = open("/tmp/photo.tmp", O_RDWR | O_CREAT | O_TRUNC, 0600);
                if (tfd >= 0) {
                    (void)ftruncate(tfd, (long)tmp_bytes);
                    tmp = (k_u16_t *)mmap(NULL, tmp_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, tfd,
                                          0);
                    (void)close(tfd);
                    (void)unlink("/tmp/photo.tmp");
                }
            }
            if (tmp == MAP_FAILED || tmp == NULL) {
                (void)write(1, "photo: no memory\n", 17);
                free(jpeg);
                return 1;
            }
            ctx.out.pixels = tmp;
            ctx.out.width = dec_w;
            ctx.out.height = dec_h;
            ctx.out.pitch = dec_w;
            ctx.out.bytes = (size_t)dec_w * (size_t)dec_h * sizeof(k_u16_t);
            ctx.out.xoff = 0;
            ctx.out.yoff = 0;
        }

        jr = jd_decomp(&jd, photo_out, scale);

        if (ctx.out.oob != 0) {
            (void)write(1, "photo: out of range\n", 20);
            if (tmp != NULL && tmp != MAP_FAILED) {
                (void)munmap(tmp, tmp_bytes);
            }
            free(jpeg);
            return 1;
        }

        if (jr != JDR_OK) {
            n = snprintf(line, sizeof(line), "photo: jpeg decode failed %d\n", (int)jr);
            if (n > 0) {
                (void)write(1, line, (size_t)n);
            }
            if (tmp != NULL && tmp != MAP_FAILED) {
                (void)munmap(tmp, tmp_bytes);
            }
            free(jpeg);
            return 1;
        }

        if (need_scale) {
            int dst_x = ((int)client.width - (int)out_w) / 2;
            int dst_y = ((int)client.height - (int)out_h) / 2;
            /* Scale into a centered rectangle of the window buffer. */
            for (int y = 0; y < (int)out_h; y++) {
                int sy = (int)(((long long)y * (int)dec_h) / (int)out_h);
                if (sy >= (int)dec_h) {
                    sy = (int)dec_h - 1;
                }
                for (int x = 0; x < (int)out_w; x++) {
                    int sx = (int)(((long long)x * (int)dec_w) / (int)out_w);
                    if (sx >= (int)dec_w) {
                        sx = (int)dec_w - 1;
                    }
                    int dx = dst_x + x;
                    int dy = dst_y + y;
                    if (dx >= 0 && dx < client.width && dy >= 0 && dy < client.height) {
                        client.pixels[(size_t)dy * (size_t)client.width + (size_t)dx] =
                            tmp[(size_t)sy * (size_t)dec_w + (size_t)sx];
                    }
                }
            }
            (void)munmap(tmp, tmp_bytes);
        }
    }

    {
        struct ui_rect damage = {0, 0, client.width, client.height};
        (void)ui_surface_commit(&client, &damage);
    }
    t1 = prog_uptime();

    n = snprintf(line, sizeof(line), "photo: %ux%u in %ld ms\n", out_w, out_h, (long)(t1 - t0));
    if (n > 0) {
        (void)write(1, line, (size_t)n);
    }
    (void)write(1, "photo: frame presented\n", 23);

    photo_wait_key(&client);

    wm_client_request_close(&client);
    if (plink.mapping != NULL) {
        (void)munmap(plink.mapping, plink.mapping_size);
    }
    free(jpeg);
    return 0;
}
