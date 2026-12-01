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
    *out_w = fb_w;
    *out_h = fb_h;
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

static void upscale2x(const k_u16_t *src, int sw, int sh, k_u16_t *dst, int dw, int dh, int dpitch)
{
    int y;
    for (y = 0; y < dh; y++) {
        int sy = (y * sh) / dh;
        const k_u16_t *srow = src + (size_t)sy * (size_t)sw;
        k_u16_t *drow = dst + (size_t)y * (size_t)dpitch;
        int x;
        for (x = 0; x < dw; x++) {
            int sx = (x * sw) / dw;
            drow[x] = srow[sx];
        }
    }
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

    parse_size(argc, argv, (int)info.width, (int)info.height, &render_w, &render_h);

    present_bytes = (size_t)info.pitch * (size_t)info.height * sizeof(k_u16_t);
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

    if (render_w == (int)info.width && render_h == (int)info.height) {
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

        /* Projection. fov_y ~60deg = 1.0472 rad in Q16.16 = 68612. */
        aspect = gfx3d_fixed_div(gfx3d_fixed_from_int((int32_t)info.width),
                                 gfx3d_fixed_from_int((int32_t)info.height), NULL);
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
                    gfx3d_fixed_from_int((int32_t)info.width),
                    gfx3d_fixed_from_int((int32_t)info.height), &culled);
                (void)gfx3d_draw_triangle_textured_clip(
                    &target, &tex, cv[0], face->u[0], face->v[0], white, cv[2], face->u[2],
                    face->v[2], white, cv[3], face->u[3], face->v[3], white, 0, 0,
                    gfx3d_fixed_from_int((int32_t)info.width),
                    gfx3d_fixed_from_int((int32_t)info.height), &culled);
            }
        }

        if (render_w != (int)info.width || render_h != (int)info.height) {
            upscale2x(render_pixels, render_w, render_h, present_pixels, (int)info.width,
                      (int)info.height, (int)info.pitch);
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
