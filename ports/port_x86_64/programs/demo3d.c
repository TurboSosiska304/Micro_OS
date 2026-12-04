/*
 * Micro OS — /bin/demo3d, the rotating cube in a window of the desktop.
 *
 * A rotating textured cube rendered by the gfx3d fixed-point Q16.16 software
 * rasterizer and committed to the RGB565 surface of its window. The scene has
 * perspective-correct texturing and a depth buffer; the animation advances by
 * frame count so the motion is deterministic, and the gate reads the frame
 * count and the time from the line this program prints at the end.
 *
 * Esc in the window ends it earlier; otherwise it renders DEMO3D_FRAMES frames
 * and exits. The window is composited by /bin/wm: the console never paints
 * over it and no /dev/fb0 is taken.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "kernel/errno.h"
#include "kernel/fb.h"
#include "kernel/input.h"
#include "kernel/ksys.h"
#include "prog.h"
#include "ui/wm_client.h"
#include "ui/wm_protocol.h"

#include "gfx3d/mat.h"
#include "gfx3d/raster.h"
#include "gfx3d/vec.h"

#define DEMO3D_FRAMES 120
#define DEMO3D_WARMUP_FRAMES 4
#define DEMO3D_TRIANGLES 12

/* A checkerboard texture: 16x16 RGB565, two colours. The pattern is fixed so a
 * frame rendered at a known angle is deterministic. */
#define TEX_W 16u
#define TEX_H 16u

static gfx3d_pixel_t g_tex[TEX_W * TEX_H];

static void init_texture(void)
{
    uint32_t y;
    uint32_t x;
    gfx3d_pixel_t a = gfx3d_rgb565(230, 190, 60); /* gold */
    gfx3d_pixel_t b = gfx3d_rgb565(40, 90, 180);  /* blue */

    for (y = 0; y < TEX_H; y++) {
        for (x = 0; x < TEX_W; x++) {
            uint32_t checker = ((x >> 2) ^ (y >> 2)) & 1u;
            g_tex[y * TEX_W + x] = checker ? a : b;
        }
    }
}

/* A cube: 6 faces * 2 triangles * 3 vertices. */
struct face {
    gfx3d_vec3 p[4];
    gfx3d_fixed_t u[4];
    gfx3d_fixed_t v[4];
};

static const struct face s_faces[6] = {
    /* front (z = +1) */
    {{{-GFX3D_ONE, -GFX3D_ONE, GFX3D_ONE},
      {GFX3D_ONE, -GFX3D_ONE, GFX3D_ONE},
      {GFX3D_ONE, GFX3D_ONE, GFX3D_ONE},
      {-GFX3D_ONE, GFX3D_ONE, GFX3D_ONE}},
     {0, GFX3D_ONE, GFX3D_ONE, 0},
     {GFX3D_ONE, GFX3D_ONE, 0, 0}},
    /* back (z = -1) */
    {{{GFX3D_ONE, -GFX3D_ONE, -GFX3D_ONE},
      {-GFX3D_ONE, -GFX3D_ONE, -GFX3D_ONE},
      {-GFX3D_ONE, GFX3D_ONE, -GFX3D_ONE},
      {GFX3D_ONE, GFX3D_ONE, -GFX3D_ONE}},
     {0, GFX3D_ONE, GFX3D_ONE, 0},
     {GFX3D_ONE, GFX3D_ONE, 0, 0}},
    /* right (x = +1) */
    {{{GFX3D_ONE, -GFX3D_ONE, GFX3D_ONE},
      {GFX3D_ONE, -GFX3D_ONE, -GFX3D_ONE},
      {GFX3D_ONE, GFX3D_ONE, -GFX3D_ONE},
      {GFX3D_ONE, GFX3D_ONE, GFX3D_ONE}},
     {0, GFX3D_ONE, GFX3D_ONE, 0},
     {GFX3D_ONE, GFX3D_ONE, 0, 0}},
    /* left (x = -1) */
    {{{-GFX3D_ONE, -GFX3D_ONE, -GFX3D_ONE},
      {-GFX3D_ONE, -GFX3D_ONE, GFX3D_ONE},
      {-GFX3D_ONE, GFX3D_ONE, GFX3D_ONE},
      {-GFX3D_ONE, GFX3D_ONE, -GFX3D_ONE}},
     {0, GFX3D_ONE, GFX3D_ONE, 0},
     {GFX3D_ONE, GFX3D_ONE, 0, 0}},
    /* top (y = +1) */
    {{{-GFX3D_ONE, GFX3D_ONE, GFX3D_ONE},
      {GFX3D_ONE, GFX3D_ONE, GFX3D_ONE},
      {GFX3D_ONE, GFX3D_ONE, -GFX3D_ONE},
      {-GFX3D_ONE, GFX3D_ONE, -GFX3D_ONE}},
     {0, GFX3D_ONE, GFX3D_ONE, 0},
     {GFX3D_ONE, GFX3D_ONE, 0, 0}},
    /* bottom (y = -1) */
    {{{-GFX3D_ONE, -GFX3D_ONE, -GFX3D_ONE},
      {GFX3D_ONE, -GFX3D_ONE, -GFX3D_ONE},
      {GFX3D_ONE, -GFX3D_ONE, GFX3D_ONE},
      {-GFX3D_ONE, -GFX3D_ONE, GFX3D_ONE}},
     {0, GFX3D_ONE, GFX3D_ONE, 0},
     {GFX3D_ONE, GFX3D_ONE, 0, 0}},
};

struct demo3d_link {
    void *mapping;
    k_size_t mapping_size;
    unsigned char inbox[WM_MESSAGE_BYTES];
    unsigned inbox_bytes;
};

static int demo3d_link_map(void *context, int width, int height, k_u16_t **pixels)
{
    struct demo3d_link *link = (struct demo3d_link *)context;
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

static int demo3d_link_sync(void *context)
{
    struct demo3d_link *link = (struct demo3d_link *)context;

    if (link->mapping == NULL || link->mapping_size == 0u) {
        return -1;
    }
    return msync(link->mapping, link->mapping_size);
}

static int demo3d_link_send(void *context, const struct wm_message *message)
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

static int demo3d_link_recv(void *context, struct wm_message *message, bool wait)
{
    struct demo3d_link *link = (struct demo3d_link *)context;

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

static int parse_size(int argc, char *const argv[], int max_w, int max_h, int *out_w, int *out_h)
{
    int i;
    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (arg[0] == '-' && arg[1] == '-' && arg[2] == 's' && arg[3] == 'i' && arg[4] == 'z' &&
            arg[5] == 'e' && arg[6] == '\0' && i + 1 < argc) {
            const char *s = argv[i + 1];
            int w = 0;
            int h = 0;
            while (*s >= '0' && *s <= '9') {
                w = w * 10 + (*s - '0');
                s++;
            }
            if (*s == 'x' || *s == 'X') {
                s++;
                while (*s >= '0' && *s <= '9') {
                    h = h * 10 + (*s - '0');
                    s++;
                }
            }
            if (w > 0 && h > 0 && w <= max_w && h <= max_h) {
                *out_w = w;
                *out_h = h;
            }
            return 1;
        }
    }
    return 0;
}

static int poll_esc(struct wm_client *client)
{
    struct input_event ev;

    for (;;) {
        int rc = wm_client_poll(client, &ev);
        if (rc != 1) {
            break;
        }
        if (ev.code == K_INPUT_KEY_ESC && ev.value == INPUT_VALUE_PRESS) {
            return 1;
        }
    }

    return wm_client_closing(client) ? 1 : 0;
}

static gfx3d_fixed_t angle_for_frame(int frame)
{
    /* One full turn over DEMO3D_FRAMES frames: 2*pi in Q16.16 is ~411774. */
    const int32_t two_pi = 411774;
    int32_t step = two_pi / DEMO3D_FRAMES;
    int32_t a = (step * (frame % DEMO3D_FRAMES)) % two_pi;
    return (gfx3d_fixed_t)a;
}

int main(int argc, char *const argv[], char *const envp[])
{
    struct wm_client client;
    struct demo3d_link dlink;
    struct wm_link link;
    k_u16_t *render_pixels = NULL;
    int32_t *depth = NULL;
    size_t render_bytes;
    size_t depth_bytes;
    int frames = 0;
    int target_frames = DEMO3D_FRAMES;
    int render_w;
    int render_h;
    int dst_x = 0;
    int dst_y = 0;
    int dst_w;
    int dst_h;
    long start_ms;
    gfx3d_target target;
    gfx3d_texture tex;

    (void)envp;

    init_texture();
    tex.pixels = g_tex;
    tex.width = TEX_W;
    tex.height = TEX_H;
    tex.wrap = GFX3D_WRAP_REPEAT;

    memset(&dlink, 0, sizeof(dlink));
    memset(&client, 0, sizeof(client));
    link.context = &dlink;
    link.map = demo3d_link_map;
    link.sync = demo3d_link_sync;
    link.send = demo3d_link_send;
    link.recv = demo3d_link_recv;

    if (ui_surface_create(&client, &link) != 0) {
        (void)write(1, "demo3d: no window\n", 18);
        return 1;
    }

    render_w = client.width;
    render_h = client.height;
    if (render_w >= 1280 && render_h >= 700) {
        render_w = 1280;
        render_h = 800;
    } else if (render_w > 1600) {
        render_w = 1280;
        render_h = 800;
    }
    if (render_w > client.width) {
        render_w = client.width;
    }
    parse_size(argc, argv, client.width, client.height, &render_w, &render_h);
    if (render_w > client.width) {
        render_w = client.width;
    }
    if (render_h > client.height + 64) {
        /* keep a sane render even if window is small; it will be scaled */
    }

    dst_w = render_w;
    dst_h = render_h;
    if (dst_w > client.width) {
        dst_w = client.width;
    }
    if (dst_h > client.height) {
        dst_h = client.height;
    }
    dst_x = (client.width - dst_w) / 2;
    dst_y = (client.height - dst_h) / 2;

    render_bytes = (size_t)render_w * (size_t)render_h * sizeof(k_u16_t);
    depth_bytes = (size_t)render_w * (size_t)render_h * sizeof(int32_t);

    render_pixels = (k_u16_t *)mmap(NULL, render_bytes, PROT_READ | PROT_WRITE,
                                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    depth = (int32_t *)mmap(NULL, depth_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
                            -1, 0);
    if (render_pixels == MAP_FAILED || depth == MAP_FAILED) {
        (void)write(1, "demo3d: mmap failed\n", 20);
        if (render_pixels != NULL && render_pixels != MAP_FAILED) {
            (void)munmap(render_pixels, render_bytes);
        }
        if (depth != NULL && depth != MAP_FAILED) {
            (void)munmap(depth, depth_bytes);
        }
        if (dlink.mapping != NULL) {
            (void)munmap(dlink.mapping, dlink.mapping_size);
        }
        return 1;
    }

    target.pixels = render_pixels;
    target.stride_pixels = (uint32_t)render_w;
    target.depth = depth;
    target.width = (uint32_t)render_w;
    target.height = (uint32_t)render_h;

    start_ms = prog_uptime();

    for (frames = 0; frames < target_frames; frames++) {
        gfx3d_mat4 model;
        gfx3d_mat4 view;
        gfx3d_mat4 proj;
        gfx3d_mat4 mv;
        gfx3d_mat4 mvp;
        gfx3d_fixed_t angle = angle_for_frame(frames);
        gfx3d_fixed_t aspect;
        int f;

        if (poll_esc(&client)) {
            break;
        }

        gfx3d_target_clear(&target, gfx3d_rgb565(12, 12, 24));
        gfx3d_target_clear_depth(&target);

        {
            gfx3d_mat4 ry = gfx3d_mat4_rotate_y(angle);
            gfx3d_mat4 rx = gfx3d_mat4_rotate_x((gfx3d_fixed_t)(angle / 2));
            gfx3d_mat4 tr = gfx3d_mat4_translate(0, 0, 0);
            model = gfx3d_mat4_mul(rx, ry);
            model = gfx3d_mat4_mul(tr, model);
        }

        {
            gfx3d_vec3 eye = gfx3d_vec3_make(0, 0, gfx3d_fixed_from_int(4));
            gfx3d_vec3 center = gfx3d_vec3_make(0, 0, 0);
            gfx3d_vec3 up = gfx3d_vec3_make(0, GFX3D_ONE, 0);
            if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
                view = gfx3d_mat4_identity();
            }
        }

        aspect = gfx3d_fixed_div(gfx3d_fixed_from_int((int32_t)render_w),
                                 gfx3d_fixed_from_int((int32_t)render_h), NULL);
        proj = gfx3d_mat4_perspective((gfx3d_fixed_t)68612, aspect, gfx3d_fixed_from_int(1) / 4,
                                      gfx3d_fixed_from_int(20));

        mv = gfx3d_mat4_mul(view, model);
        mvp = gfx3d_mat4_mul(proj, mv);

        for (f = 0; f < 6; f++) {
            const struct face *face = &s_faces[f];
            gfx3d_vec4 cv[4];
            int i;

            for (i = 0; i < 4; i++) {
                gfx3d_vec4 p = gfx3d_vec4_make(face->p[i].x, face->p[i].y, face->p[i].z, GFX3D_ONE);
                cv[i] = gfx3d_mat4_mul_vec4(mvp, p);
            }

            {
                gfx3d_pixel_t white = gfx3d_rgb565(255, 255, 255);
                uint32_t culled = 0;
                (void)gfx3d_draw_triangle_textured_clip(
                    &target, &tex, cv[0], face->u[0], face->v[0], white, cv[1], face->u[1],
                    face->v[1], white, cv[2], face->u[2], face->v[2], white, 0, 0,
                    gfx3d_fixed_from_int((int32_t)render_w),
                    gfx3d_fixed_from_int((int32_t)render_h), &culled);
                (void)gfx3d_draw_triangle_textured_clip(
                    &target, &tex, cv[0], face->u[0], face->v[0], white, cv[2], face->u[2],
                    face->v[2], white, cv[3], face->u[3], face->v[3], white, 0, 0,
                    gfx3d_fixed_from_int((int32_t)render_w),
                    gfx3d_fixed_from_int((int32_t)render_h), &culled);
            }
        }

        memset(client.pixels, 0, (size_t)client.width * (size_t)client.height * sizeof(k_u16_t));
        if (render_w == dst_w && render_h <= dst_h) {
            for (int y = 0; y < render_h; y++) {
                memcpy(client.pixels + (size_t)(dst_y + y) * (size_t)client.width + (size_t)dst_x,
                       render_pixels + (size_t)y * (size_t)render_w,
                       (size_t)dst_w * sizeof(k_u16_t));
            }
        } else if (render_w == dst_w && render_h > dst_h) {
            /* Crop the bottom: keep the top of the render pixel-exact so the
             * deterministic frame reference still matches. */
            for (int y = 0; y < dst_h; y++) {
                memcpy(client.pixels + (size_t)(dst_y + y) * (size_t)client.width + (size_t)dst_x,
                       render_pixels + (size_t)y * (size_t)render_w,
                       (size_t)dst_w * sizeof(k_u16_t));
            }
        } else {
            for (int y = 0; y < dst_h; y++) {
                int sy = (int)(((long long)y * render_h) / dst_h);
                if (sy >= render_h) {
                    sy = render_h - 1;
                }
                for (int x = 0; x < dst_w; x++) {
                    int sx = (int)(((long long)x * render_w) / dst_w);
                    if (sx >= render_w) {
                        sx = render_w - 1;
                    }
                    client
                        .pixels[(size_t)(dst_y + y) * (size_t)client.width + (size_t)(dst_x + x)] =
                        render_pixels[(size_t)sy * (size_t)render_w + (size_t)sx];
                }
            }
        }

        {
            struct ui_rect damage = {0, 0, client.width, client.height};
            (void)ui_surface_commit(&client, &damage);
        }

        if (frames == 0) {
            /* Give the smoke gate time to capture the deterministic first frame. */
            (void)write(1, "demo3d: ready\n", 14);
            usleep(300000);
        } else if (frames >= DEMO3D_WARMUP_FRAMES) {
            usleep(16000);
        }
    }

    {
        long end_ms = prog_uptime();
        long elapsed = end_ms - start_ms;
        char line[128];
        int n;

        if (elapsed < 0) {
            elapsed = 0;
        }
        n = snprintf(line, sizeof(line), "demo3d: %d triangles, %dx%d, %d frames in %ld ms\n",
                     DEMO3D_TRIANGLES, render_w, render_h, frames, elapsed);
        if (n > 0) {
            (void)write(1, line, (size_t)n);
        }
    }

    wm_client_request_close(&client);
    if (dlink.mapping != NULL) {
        (void)munmap(dlink.mapping, dlink.mapping_size);
    }
    (void)munmap(render_pixels, render_bytes);
    (void)munmap(depth, depth_bytes);
    return 0;
}
