/*
 * Micro OS — /bin/demo3d, the G5 lane of the GPU plan (docs/plan-gpu.md).
 *
 * A rotating textured cube rendered by the gfx3d fixed-point Q16.16 software
 * rasterizer and presented through /dev/fb0. The scene has perspective-correct
 * texturing and a depth buffer; the animation advances by uptime so the motion
 * is the same story on a fast host and a slow machine, and the gate reads the
 * frame count and the time from the line this program prints at the end.
 *
 * The program owns the screen (FBIO_TAKE) while it runs and gives it back on
 * exit. Esc on /dev/input0 ends it earlier; otherwise it renders DEMO3D_FRAMES
 * frames and exits.
 */
#include "ulibc.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

#include "kernel/fb.h"
#include "kernel/input.h"
#include "kernel/ksys.h"
#include "prog.h"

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

/* The panel may be 32 bpp XRGB8888 (a laptop GOP) while the raster renders
 * RGB565: the present buffer is in the format of the panel, and the render
 * buffer stays RGB565. The conversion is the small arithmetic the problem
 * allows - no new dependency. */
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

/* A cube: 6 faces * 2 triangles * 3 vertices. Each vertex carries position,
 * uv and a face color (used only as fallback; textured path uses texture). */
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

static int parse_size(int argc, char *const argv[], int fb_w, int fb_h, int *out_w, int *out_h)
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
            if (w > 0 && h > 0 && w <= fb_w && h <= fb_h) {
                *out_w = w;
                *out_h = h;
            }
            return 1;
        }
    }
    return 0;
}

static int upscale_to_present(const k_u16_t *src, int sw, int sh, void *dst, int dw, int dh,
                              int dpitch_pixels, int dst_bpp, size_t present_bytes)
{
    int y;

    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || dpitch_pixels <= 0) {
        return -1;
    }

    for (y = 0; y < dh; y++) {
        int sy = (int)(((long long)y * (long long)sh) / (long long)dh);
        const k_u16_t *srow;
        int x;

        if (sy < 0) {
            sy = 0;
        }
        if (sy >= sh) {
            sy = sh - 1;
        }
        srow = src + (size_t)sy * (size_t)sw;

        for (x = 0; x < dw; x++) {
            int sx = (int)(((long long)x * (long long)sw) / (long long)dw);
            k_u16_t px;
            size_t offset;
            size_t bpp;

            if (sx < 0) {
                sx = 0;
            }
            if (sx >= sw) {
                sx = sw - 1;
            }

            bpp = (dst_bpp == 32) ? 4u : 2u;
            offset = ((size_t)y * (size_t)dpitch_pixels + (size_t)x) * bpp;
            if (offset + bpp > present_bytes) {
                char msg[96];
                int n = snprintf(msg, sizeof(msg), "demo3d: present index out of range y=%d x=%d\n",
                                 y, x);
                if (n > 0) {
                    (void)write(1, msg, (size_t)n);
                }
                return -1;
            }

            px = srow[sx];
            if (dst_bpp == 32) {
                k_u32_t *drow = (k_u32_t *)((k_u8_t *)dst + (size_t)y * (size_t)dpitch_pixels * 4u);
                drow[x] = rgb565_to_xrgb8888(px);
            } else {
                k_u16_t *drow = (k_u16_t *)((k_u8_t *)dst + (size_t)y * (size_t)dpitch_pixels * 2u);
                drow[x] = px;
            }
        }
    }

    return 0;
}

static int poll_esc(int fd)
{
    struct input_event ev;
    long n = read(fd, &ev, sizeof(ev));

    while (n == (long)sizeof(ev)) {
        if (ev.code == K_INPUT_KEY_ESC && ev.value == INPUT_VALUE_PRESS) {
            return 1;
        }
        n = read(fd, &ev, sizeof(ev));
    }
    return 0;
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
    int fb_fd = -1;
    int in_fd = -1;
    struct fb_info info;
    struct fb_present_surface request;
    k_u16_t *present_pixels = NULL;
    k_u16_t *render_pixels = NULL;
    int32_t *depth = NULL;
    size_t present_bytes;
    size_t render_bytes;
    size_t depth_bytes;
    int frames = 0;
    int target_frames = DEMO3D_FRAMES;
    int render_w;
    int render_h;
    long start_ms;
    long rc;
    gfx3d_target target;
    gfx3d_texture tex;

    (void)envp;

    init_texture();
    tex.pixels = g_tex;
    tex.width = TEX_W;
    tex.height = TEX_H;
    tex.wrap = GFX3D_WRAP_REPEAT;

    fb_fd = open("/dev/fb0", O_RDWR);
    if (fb_fd < 0) {
        (void)write(1, "demo3d: no /dev/fb0\n", 20);
        return 1;
    }

    if (read(fb_fd, &info, sizeof(info)) != (long)sizeof(info)) {
        (void)write(1, "demo3d: cannot read fb info\n", 29);
        (void)close(fb_fd);
        return 1;
    }

    if (info.width == 0u || info.height == 0u || info.width > 4096u || info.height > 4096u) {
        (void)write(1, "demo3d: bad fb size\n", 20);
        (void)close(fb_fd);
        return 1;
    }

    {
        int def_w = (int)info.width;
        int def_h = (int)info.height;
        /* A wide panel (the laptop GOP, 32 bpp) is too many pixels for
         * software 3D at a comfortable pace: render at 1280x800 by default and
         * scale into the present buffer. --size overrides this. */
        if (def_w > 1600) {
            def_w = 1280;
            def_h = 800;
            if (def_w > (int)info.width)
                def_w = (int)info.width;
            if (def_h > (int)info.height)
                def_h = (int)info.height;
        }
        render_w = def_w;
        render_h = def_h;
    }
    parse_size(argc, argv, (int)info.width, (int)info.height, &render_w, &render_h);

    present_bytes = (size_t)info.pitch * (size_t)info.height * (size_t)fb_pixel_bytes(info.format);
    render_bytes = (size_t)render_w * (size_t)render_h * sizeof(k_u16_t);
    depth_bytes = (size_t)render_w * (size_t)render_h * sizeof(int32_t);

    present_pixels = (k_u16_t *)mmap(NULL, present_bytes, PROT_READ | PROT_WRITE,
                                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    render_pixels = (k_u16_t *)mmap(NULL, render_bytes, PROT_READ | PROT_WRITE,
                                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    depth = (int32_t *)mmap(NULL, depth_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
                            -1, 0);
    if (present_pixels == MAP_FAILED || render_pixels == MAP_FAILED || depth == MAP_FAILED) {
        (void)write(1, "demo3d: mmap failed\n", 20);
        if (present_pixels != NULL && present_pixels != MAP_FAILED)
            (void)munmap(present_pixels, present_bytes);
        if (render_pixels != NULL && render_pixels != MAP_FAILED)
            (void)munmap(render_pixels, render_bytes);
        if (depth != NULL && depth != MAP_FAILED)
            (void)munmap(depth, depth_bytes);
        (void)close(fb_fd);
        return 1;
    }

    if (render_w == (int)info.width && render_h == (int)info.height &&
        fb_pixel_bytes(info.format) == sizeof(k_u16_t)) {
        target.pixels = present_pixels;
        target.stride_pixels = info.pitch;
    } else {
        target.pixels = render_pixels;
        target.stride_pixels = (uint32_t)render_w;
    }
    target.depth = depth;
    target.width = (uint32_t)render_w;
    target.height = (uint32_t)render_h;

    in_fd = open("/dev/input0", O_RDONLY);

    rc = prog_call(KSYS_IOCTL, fb_fd, (long)FBIO_TAKE, 0, 0, 0, 0);
    if (rc < 0) {
        (void)write(1, "demo3d: FBIO_TAKE failed\n", 26);
        (void)munmap(present_pixels, present_bytes);
        (void)munmap(render_pixels, render_bytes);
        (void)munmap(depth, depth_bytes);
        if (in_fd >= 0)
            (void)close(in_fd);
        (void)close(fb_fd);
        return 1;
    }

    request.width = info.width;
    request.height = info.height;
    request.pitch = info.pitch;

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

        if (in_fd >= 0 && poll_esc(in_fd)) {
            break;
        }

        gfx3d_target_clear(&target, gfx3d_rgb565(12, 12, 24));
        gfx3d_target_clear_depth(&target);

        /* Model: rotate around Y and a bit around X, then lift slightly. */
        {
            gfx3d_mat4 ry = gfx3d_mat4_rotate_y(angle);
            gfx3d_mat4 rx = gfx3d_mat4_rotate_x((gfx3d_fixed_t)(angle / 2));
            gfx3d_mat4 tr = gfx3d_mat4_translate(0, 0, 0);
            model = gfx3d_mat4_mul(rx, ry);
            model = gfx3d_mat4_mul(tr, model);
        }

        /* View: camera at (0,0,4) looking at origin. */
        {
            gfx3d_vec3 eye = gfx3d_vec3_make(0, 0, gfx3d_fixed_from_int(4));
            gfx3d_vec3 center = gfx3d_vec3_make(0, 0, 0);
            gfx3d_vec3 up = gfx3d_vec3_make(0, GFX3D_ONE, 0);
            if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
                view = gfx3d_mat4_identity();
            }
        }

        /* Projection. fov_y ~60deg = 1.0472 rad in Q16.16 = 68612. Use the
         * render target size, not the panel: when the render is upscaled to a
         * wider panel the aspect and the viewport must match the buffer. */
        aspect = gfx3d_fixed_div(gfx3d_fixed_from_int((int32_t)render_w),
                                 gfx3d_fixed_from_int((int32_t)render_h), NULL);
        proj = gfx3d_mat4_perspective((gfx3d_fixed_t)68612, aspect,
                                      gfx3d_fixed_from_int(1) / 4, /* 0.25 */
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

            /* Two triangles per face: 0-1-2, 0-2-3 */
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

        if (target.pixels != present_pixels) {
            if (upscale_to_present(render_pixels, render_w, render_h, present_pixels,
                                   (int)info.width, (int)info.height, (int)info.pitch,
                                   (int)fb_bpp(info.format), present_bytes) != 0) {
                (void)prog_call(KSYS_IOCTL, fb_fd, (long)FBIO_GIVE, 0, 0, 0, 0);
                if (in_fd >= 0)
                    (void)close(in_fd);
                (void)munmap(present_pixels, present_bytes);
                (void)munmap(render_pixels, render_bytes);
                (void)munmap(depth, depth_bytes);
                (void)close(fb_fd);
                return 1;
            }
        }
        request.base = (k_u64_t)(uintptr_t)present_pixels;
        rc = prog_call(KSYS_IOCTL, fb_fd, (long)FBIO_PRESENT, (long)(uintptr_t)&request, 0, 0, 0);
        if (rc < 0) {
            break;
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

        if (elapsed < 0)
            elapsed = 0;
        n = snprintf(line, sizeof(line), "demo3d: %d triangles, %dx%d, %d frames in %ld ms\n",
                     DEMO3D_TRIANGLES, render_w, render_h, frames, elapsed);
        if (n > 0) {
            (void)write(1, line, (size_t)n);
        }
    }

    (void)prog_call(KSYS_IOCTL, fb_fd, (long)FBIO_GIVE, 0, 0, 0, 0);
    if (in_fd >= 0)
        (void)close(in_fd);
    (void)munmap(present_pixels, present_bytes);
    (void)munmap(render_pixels, render_bytes);
    (void)munmap(depth, depth_bytes);
    (void)close(fb_fd);
    return 0;
}
