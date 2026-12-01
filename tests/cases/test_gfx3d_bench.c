/*
 * Micro OS — the rasterizer bench (plan-gpu, the speed of the pixel).
 *
 * The scene is the textured cube of the G4 gate: 12 triangles, the 16x16
 * checker texture, the same three angles. The numbers are printed, not hidden
 * behind an assertion: a regression is a smaller fps than the one the commit
 * that changed the rasterizer recorded, and the generous threshold below only
 * catches a run that stopped making sense.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gfx3d/mat.h"
#include "gfx3d/raster.h"
#include "gfx3d/vec.h"

#define TEX_W 16u
#define TEX_H 16u

static gfx3d_pixel_t g_tex[TEX_W * TEX_H];

static void build_tex(void)
{
    uint32_t y;
    uint32_t x;

    for (y = 0; y < TEX_H; y++) {
        for (x = 0; x < TEX_W; x++) {
            bool white = (((x / 4u) ^ (y / 4u)) & 1u) == 0u;
            g_tex[y * TEX_W + x] = white ? gfx3d_rgb565(240, 240, 240) : gfx3d_rgb565(30, 60, 180);
        }
    }
}

typedef struct bench_tri {
    gfx3d_vec3 p[3];
    gfx3d_fixed_t u[3];
    gfx3d_fixed_t v[3];
    gfx3d_pixel_t color;
} bench_tri;

static gfx3d_vec4 transform_point(gfx3d_mat4 mvp, gfx3d_vec3 p)
{
    gfx3d_vec4 v = gfx3d_vec4_make(p.x, p.y, p.z, GFX3D_ONE);
    return gfx3d_mat4_mul_vec4(mvp, v);
}

static void render_cube(gfx3d_target *t, gfx3d_mat4 model, const gfx3d_texture *tex)
{
    static const gfx3d_vec3 v[8] = {
        {(gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(-1 * 65536)},
        {(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(-1 * 65536)},
        {(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(-1 * 65536)},
        {(gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(-1 * 65536)},
        {(gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(1 * 65536)},
        {(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(1 * 65536)},
        {(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(1 * 65536)},
        {(gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(1 * 65536)},
    };
    static const int faces[6][4] = {
        {4, 5, 6, 7}, {1, 0, 3, 2}, {5, 1, 2, 6}, {0, 4, 7, 3}, {7, 6, 2, 3}, {0, 1, 5, 4},
    };
    bench_tri tris[12];
    size_t n = 0;
    int i;
    gfx3d_mat4 view;
    gfx3d_mat4 proj;
    gfx3d_mat4 mvp;
    gfx3d_vec3 eye = {0, 0, (gfx3d_fixed_t)(5 * 65536)};
    gfx3d_vec3 center = {0, 0, 0};
    gfx3d_vec3 up = {0, (gfx3d_fixed_t)(1 * 65536), 0};
    gfx3d_fixed_t vx = 0;
    gfx3d_fixed_t vy = 0;
    gfx3d_fixed_t vw = (gfx3d_fixed_t)(t->width << 16);
    gfx3d_fixed_t vh = (gfx3d_fixed_t)(t->height << 16);

    for (i = 0; i < 6; i++) {
        int a = faces[i][0];
        int b = faces[i][1];
        int c = faces[i][2];
        int d = faces[i][3];

        tris[n].p[0] = v[a];
        tris[n].p[1] = v[b];
        tris[n].p[2] = v[c];
        tris[n].u[0] = 0;
        tris[n].v[0] = 0;
        tris[n].u[1] = GFX3D_ONE;
        tris[n].v[1] = 0;
        tris[n].u[2] = GFX3D_ONE;
        tris[n].v[2] = GFX3D_ONE;
        tris[n].color = 0xFFFF;
        n++;
        tris[n].p[0] = v[a];
        tris[n].p[1] = v[c];
        tris[n].p[2] = v[d];
        tris[n].u[0] = 0;
        tris[n].v[0] = 0;
        tris[n].u[1] = GFX3D_ONE;
        tris[n].v[1] = GFX3D_ONE;
        tris[n].u[2] = 0;
        tris[n].v[2] = GFX3D_ONE;
        tris[n].color = 0xFFFF;
        n++;
    }

    if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
        view = gfx3d_mat4_identity();
    }
    {
        gfx3d_fixed_t pi = (gfx3d_fixed_t)205887;
        gfx3d_fixed_t fov = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * 60) / 180);
        gfx3d_fixed_t aspect =
            (gfx3d_fixed_t)(((gfx3d_wide_t)(int32_t)t->width * GFX3D_ONE) / (int32_t)t->height);
        proj =
            gfx3d_mat4_perspective(fov, aspect, gfx3d_fixed_from_int(1), gfx3d_fixed_from_int(20));
    }
    mvp = gfx3d_mat4_mul(proj, gfx3d_mat4_mul(view, model));

    for (i = 0; i < (int)n; i++) {
        gfx3d_vec4 c0 = transform_point(mvp, tris[i].p[0]);
        gfx3d_vec4 c1 = transform_point(mvp, tris[i].p[1]);
        gfx3d_vec4 c2 = transform_point(mvp, tris[i].p[2]);
        gfx3d_draw_triangle_textured_clip(
            t, tex, c0, tris[i].u[0], tris[i].v[0], tris[i].color, c1, tris[i].u[1], tris[i].v[1],
            tris[i].color, c2, tris[i].u[2], tris[i].v[2], tris[i].color, vx, vy, vw, vh, NULL);
    }
}

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void bench_size(uint32_t w, uint32_t h, int frames)
{
    gfx3d_pixel_t *pixels;
    int32_t *depth;
    gfx3d_target t;
    gfx3d_texture tex;
    gfx3d_fixed_t pi = (gfx3d_fixed_t)205887;
    int i;
    double t0;
    double t1;
    double ms;
    double fps;
    volatile gfx3d_pixel_t sink = 0;

    pixels = (gfx3d_pixel_t *)malloc((size_t)w * h * sizeof(*pixels));
    depth = (int32_t *)malloc((size_t)w * h * sizeof(*depth));
    if (pixels == NULL || depth == NULL) {
        printf("  bench %ux%u: out of memory\n", (unsigned)w, (unsigned)h);
        free(pixels);
        free(depth);
        ktest_checks++;
        ktest_failures++;
        return;
    }

    t.pixels = pixels;
    t.depth = depth;
    t.width = w;
    t.height = h;
    t.stride_pixels = w;
    tex.pixels = g_tex;
    tex.width = TEX_W;
    tex.height = TEX_H;
    tex.wrap = GFX3D_WRAP_REPEAT;

    /* Warm the caches and the branch predictor before the clock starts. */
    for (i = 0; i < 2; i++) {
        gfx3d_fixed_t ax = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * 20) / 180);
        gfx3d_fixed_t ay = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * 30) / 180);
        gfx3d_mat4 model = gfx3d_mat4_mul(gfx3d_mat4_rotate_x(ax), gfx3d_mat4_rotate_y(ay));
        gfx3d_target_clear(&t, 0x0000);
        gfx3d_target_clear_depth(&t);
        render_cube(&t, model, &tex);
        sink = pixels[w * h / 2];
    }

    t0 = now_ms();
    for (i = 0; i < frames; i++) {
        /* Three angles, like the golden gate, so the work is the same scene. */
        static const int angles[3][2] = {{20, 30}, {-25, 45}, {35, -40}};
        int ai = i % 3;
        gfx3d_fixed_t ax = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * angles[ai][0]) / 180);
        gfx3d_fixed_t ay = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * angles[ai][1]) / 180);
        gfx3d_mat4 model = gfx3d_mat4_mul(gfx3d_mat4_rotate_x(ax), gfx3d_mat4_rotate_y(ay));

        gfx3d_target_clear(&t, 0x0000);
        gfx3d_target_clear_depth(&t);
        render_cube(&t, model, &tex);
        sink = pixels[w * h / 2];
    }
    t1 = now_ms();

    ms = t1 - t0;
    fps = (ms > 0.0) ? ((double)frames * 1000.0 / ms) : 0.0;
    printf("  bench %ux%u: %d frames, %.2f ms total, %.3f ms/frame, %.2f fps, %u pixels/frame\n",
           (unsigned)w, (unsigned)h, frames, ms, ms / (double)frames, fps, (unsigned)(w * h));
    (void)sink;

    /* A generous floor: the bench is a number, not a gate of the millisecond.
     * It fails only when the rasterizer stopped producing frames at all. */
    ktest_checks++;
    if (fps <= 0.0) {
        ktest_fail(__FILE__, __LINE__, "bench %ux%u produced no frames", (unsigned)w, (unsigned)h);
    }

    free(depth);
    free(pixels);
}

void test_gfx3d_bench(void)
{
    ktest_begin("gfx3d bench");
    build_tex();
    bench_size(640, 400, 20);
    bench_size(1280, 800, 6);
    printf("gfx3d bench: done\n");
}
