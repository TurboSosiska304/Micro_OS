/*
 * Micro OS — textured rasterizer gate (plan-gpu, lane G4).
 *
 * The golden scenes are rendered in 320x200 RGB565 and compared with the PPM
 * files in tests/corpus/gfx3d/. The comparison is byte for byte and reports
 * the number of differing pixels, which must be zero.
 *
 * The perspective check renders a long quad with a horizontal texture stripe
 * and measures the maximum deviation of the stripe center from a straight
 * line in pixels. Perspective-correct interpolation keeps the stripe straight;
 * affine interpolation bends it.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx3d/clip.h"
#include "gfx3d/mat.h"
#include "gfx3d/raster.h"
#include "gfx3d/vec.h"

#ifndef KTEST_GFX3D_RASTER_DIR
#define KTEST_GFX3D_RASTER_DIR "tests/corpus/gfx3d"
#endif

#define SCENE_W 320u
#define SCENE_H 200u

static int g_checked;

static void check_int(const char *name, int line, int32_t got, int32_t expected)
{
    ktest_checks++;
    g_checked++;
    if (got != expected) {
        ktest_fail(__FILE__, line, "%s: got %d expected %d", name, (int)got, (int)expected);
    }
}

static void check_bool(const char *name, int line, bool got, bool expected)
{
    ktest_checks++;
    g_checked++;
    if (got != expected) {
        ktest_fail(__FILE__, line, "%s: got %s expected %s", name, got ? "true" : "false",
                   expected ? "true" : "false");
    }
}

typedef struct ppm_image {
    uint32_t width;
    uint32_t height;
    uint8_t *rgb;
} ppm_image;

static void ppm_free(ppm_image *img)
{
    if (img == NULL) {
        return;
    }
    free(img->rgb);
    img->rgb = NULL;
    img->width = 0;
    img->height = 0;
}

static int ppm_read(const char *path, ppm_image *out)
{
    FILE *f = fopen(path, "rb");
    char magic[3];
    int c;
    unsigned w = 0;
    unsigned h = 0;
    unsigned maxv = 0;
    size_t n;
    size_t need;

    if (f == NULL || out == NULL) {
        if (f != NULL) {
            fclose(f);
        }
        return 0;
    }
    out->rgb = NULL;
    out->width = 0;
    out->height = 0;

    if (fgets(magic, sizeof(magic), f) == NULL || magic[0] != 'P' || magic[1] != '6') {
        fclose(f);
        return 0;
    }

    c = fgetc(f);
    for (;;) {
        while (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            c = fgetc(f);
        }
        if (c != '#') {
            break;
        }
        while (c != '\n' && c != EOF) {
            c = fgetc(f);
        }
    }
    ungetc(c, f);

    if (fscanf(f, "%u %u", &w, &h) != 2) {
        fclose(f);
        return 0;
    }
    if (fscanf(f, "%u", &maxv) != 1 || maxv != 255) {
        fclose(f);
        return 0;
    }
    c = fgetc(f);
    if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
        ungetc(c, f);
    }

    need = (size_t)w * (size_t)h * 3u;
    out->rgb = (uint8_t *)malloc(need);
    if (out->rgb == NULL) {
        fclose(f);
        return 0;
    }
    n = fread(out->rgb, 1, need, f);
    fclose(f);
    if (n != need) {
        ppm_free(out);
        return 0;
    }
    out->width = (uint32_t)w;
    out->height = (uint32_t)h;
    return 1;
}

static int ppm_write(const char *path, uint32_t w, uint32_t h, const uint8_t *rgb,
                     const char *comment)
{
    FILE *f = fopen(path, "wb");

    if (f == NULL) {
        return 0;
    }
    if (fprintf(f, "P6\n# %s\n%u %u\n255\n", comment, (unsigned)w, (unsigned)h) < 0) {
        fclose(f);
        return 0;
    }
    if (fwrite(rgb, 1, (size_t)w * (size_t)h * 3u, f) != (size_t)w * (size_t)h * 3u) {
        fclose(f);
        return 0;
    }
    fclose(f);
    return 1;
}

static void rgb565_to_rgb888(gfx3d_pixel_t p, uint8_t *r, uint8_t *g, uint8_t *b)
{
    uint32_t rr = (uint32_t)((p >> 11) & 0x1Fu);
    uint32_t gg = (uint32_t)((p >> 5) & 0x3Fu);
    uint32_t bb = (uint32_t)(p & 0x1Fu);

    *r = (uint8_t)((rr << 3) | (rr >> 2));
    *g = (uint8_t)((gg << 2) | (gg >> 4));
    *b = (uint8_t)((bb << 3) | (bb >> 2));
}

static uint8_t *frame_to_rgb888(const gfx3d_target *t)
{
    size_t need = (size_t)t->width * (size_t)t->height * 3u;
    uint8_t *rgb = (uint8_t *)malloc(need);
    uint32_t y;
    uint32_t x;

    if (rgb == NULL) {
        return NULL;
    }
    for (y = 0; y < t->height; y++) {
        for (x = 0; x < t->width; x++) {
            gfx3d_pixel_t p = t->pixels[(size_t)y * t->stride_pixels + x];
            size_t off = ((size_t)y * t->width + x) * 3u;

            rgb565_to_rgb888(p, &rgb[off], &rgb[off + 1], &rgb[off + 2]);
        }
    }
    return rgb;
}

static void path_join(char *out, size_t cap, const char *dir, const char *name)
{
    snprintf(out, cap, "%s/%s", dir, name);
}

static uint32_t compare_frame(const gfx3d_target *t, const ppm_image *golden, int *first_bad_row)
{
    uint32_t diff = 0;
    uint32_t y;
    uint32_t x;

    *first_bad_row = -1;
    if (golden->width != t->width || golden->height != t->height) {
        *first_bad_row = 0;
        return t->width * t->height;
    }

    for (y = 0; y < t->height; y++) {
        for (x = 0; x < t->width; x++) {
            gfx3d_pixel_t p = t->pixels[(size_t)y * t->stride_pixels + x];
            size_t off = ((size_t)y * t->width + x) * 3u;
            uint8_t r;
            uint8_t g;
            uint8_t b;

            rgb565_to_rgb888(p, &r, &g, &b);
            if (r != golden->rgb[off] || g != golden->rgb[off + 1] || b != golden->rgb[off + 2]) {
                if (*first_bad_row < 0) {
                    *first_bad_row = (int)y;
                }
                diff++;
            }
        }
    }
    return diff;
}

static void check_scene(const char *name, int line, const gfx3d_target *t, const char *golden_name,
                        const char *comment)
{
    char path[512];
    ppm_image golden;
    uint8_t *rgb;
    int first_bad = -1;
    uint32_t diff;

    path_join(path, sizeof(path), KTEST_GFX3D_RASTER_DIR, golden_name);

    rgb = frame_to_rgb888(t);
    if (rgb == NULL) {
        ktest_fail(__FILE__, line, "%s: out of memory", name);
        return;
    }
    if (getenv("GFX3D_WRITE_GOLDEN") != NULL) {
        if (!ppm_write(path, t->width, t->height, rgb, comment)) {
            ktest_fail(__FILE__, line, "%s: cannot write %s", name, path);
            free(rgb);
            return;
        }
    }
    free(rgb);

    if (!ppm_read(path, &golden)) {
        ktest_fail(__FILE__, line, "%s: cannot read golden %s", name, path);
        return;
    }

    diff = compare_frame(t, &golden, &first_bad);
    printf("  %s: %u differing pixels\n", name, (unsigned)diff);

    ktest_checks++;
    g_checked++;
    if (diff != 0) {
        ktest_fail(__FILE__, line, "%s: %u differing pixels, first bad row %d", name,
                   (unsigned)diff, first_bad);
    }
    ppm_free(&golden);
}

#define TEX_W 16u
#define TEX_H 16u

static gfx3d_pixel_t g_tex_pixels[TEX_W * TEX_H];

static void build_checker_texture(void)
{
    uint32_t y;
    uint32_t x;

    for (y = 0; y < TEX_H; y++) {
        for (x = 0; x < TEX_W; x++) {
            bool white = (((x / 4u) ^ (y / 4u)) & 1u) == 0u;
            /* High-contrast checkerboard: white and dark blue. */
            g_tex_pixels[y * TEX_W + x] =
                white ? gfx3d_rgb565(240, 240, 240) : gfx3d_rgb565(30, 60, 180);
        }
    }
}

static void ensure_tex_ppm(void)
{
    char path[512];
    uint8_t rgb[TEX_W * TEX_H * 3u];
    uint32_t y;
    uint32_t x;

    build_checker_texture();
    for (y = 0; y < TEX_H; y++) {
        for (x = 0; x < TEX_W; x++) {
            size_t off = ((size_t)y * TEX_W + x) * 3u;
            rgb565_to_rgb888(g_tex_pixels[y * TEX_W + x], &rgb[off], &rgb[off + 1], &rgb[off + 2]);
        }
    }

    path_join(path, sizeof(path), KTEST_GFX3D_RASTER_DIR, "tex.ppm");
    if (getenv("GFX3D_WRITE_GOLDEN") != NULL) {
        (void)ppm_write(path, TEX_W, TEX_H, rgb, "gfx3d lane G4: checker texture 16x16 RGB565");
    } else {
        FILE *f = fopen(path, "rb");
        if (f == NULL) {
            (void)ppm_write(path, TEX_W, TEX_H, rgb, "gfx3d lane G4: checker texture 16x16 RGB565");
        } else {
            fclose(f);
        }
    }
}

static inline gfx3d_fixed_t fx(int32_t n, int32_t d)
{
    gfx3d_wide_t num = (gfx3d_wide_t)n * 65536;
    gfx3d_wide_t den = (gfx3d_wide_t)d;

    if (den == 0) {
        return 0;
    }
    if ((num >= 0) == (den >= 0)) {
        num += (den < 0 ? -den : den) / 2;
    } else {
        num -= (den < 0 ? -den : den) / 2;
    }
    return (gfx3d_fixed_t)(num / den);
}

static gfx3d_vec4 transform_point(gfx3d_mat4 mvp, gfx3d_vec3 p)
{
    gfx3d_vec4 v = gfx3d_vec4_make(p.x, p.y, p.z, GFX3D_ONE);

    return gfx3d_mat4_mul_vec4(mvp, v);
}

typedef struct tex_tri {
    gfx3d_vec3 p[3];
    gfx3d_fixed_t u[3];
    gfx3d_fixed_t v[3];
    gfx3d_pixel_t color;
} tex_tri;

static void render_tex_scene(gfx3d_target *t, gfx3d_mat4 mvp, const gfx3d_texture *tex,
                             const tex_tri *tris, size_t count, uint32_t *culled)
{
    size_t i;
    gfx3d_fixed_t vx = 0;
    gfx3d_fixed_t vy = 0;
    gfx3d_fixed_t vw = (gfx3d_fixed_t)(t->width << 16);
    gfx3d_fixed_t vh = (gfx3d_fixed_t)(t->height << 16);

    for (i = 0; i < count; i++) {
        gfx3d_vec4 c0 = transform_point(mvp, tris[i].p[0]);
        gfx3d_vec4 c1 = transform_point(mvp, tris[i].p[1]);
        gfx3d_vec4 c2 = transform_point(mvp, tris[i].p[2]);

        gfx3d_draw_triangle_textured_clip(
            t, tex, c0, tris[i].u[0], tris[i].v[0], tris[i].color, c1, tris[i].u[1], tris[i].v[1],
            tris[i].color, c2, tris[i].u[2], tris[i].v[2], tris[i].color, vx, vy, vw, vh, culled);
    }
}

static void scene_tex_cube(gfx3d_target *t, gfx3d_mat4 model, uint32_t *culled)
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
    tex_tri tris[12];
    size_t n = 0;
    int i;
    gfx3d_mat4 view;
    gfx3d_mat4 proj;
    gfx3d_mat4 mvp;
    gfx3d_vec3 eye = {0, 0, (gfx3d_fixed_t)(5 * 65536)};
    gfx3d_vec3 center = {0, 0, 0};
    gfx3d_vec3 up = {0, (gfx3d_fixed_t)(1 * 65536), 0};
    gfx3d_texture tex;

    tex.pixels = g_tex_pixels;
    tex.width = TEX_W;
    tex.height = TEX_H;
    tex.wrap = GFX3D_WRAP_REPEAT;

    for (i = 0; i < 6; i++) {
        int a = faces[i][0];
        int b = faces[i][1];
        int c = faces[i][2];
        int d = faces[i][3];
        gfx3d_fixed_t u0 = 0;
        gfx3d_fixed_t u1 = GFX3D_ONE;
        gfx3d_fixed_t v0 = 0;
        gfx3d_fixed_t v1 = GFX3D_ONE;

        tris[n].p[0] = v[a];
        tris[n].p[1] = v[b];
        tris[n].p[2] = v[c];
        tris[n].u[0] = u0;
        tris[n].v[0] = v0;
        tris[n].u[1] = u1;
        tris[n].v[1] = v0;
        tris[n].u[2] = u1;
        tris[n].v[2] = v1;
        tris[n].color = 0xFFFF;
        n++;
        tris[n].p[0] = v[a];
        tris[n].p[1] = v[c];
        tris[n].p[2] = v[d];
        tris[n].u[0] = u0;
        tris[n].v[0] = v0;
        tris[n].u[1] = u1;
        tris[n].v[1] = v1;
        tris[n].u[2] = u0;
        tris[n].v[2] = v1;
        tris[n].color = 0xFFFF;
        n++;
    }

    if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
        view = gfx3d_mat4_identity();
    }
    proj = gfx3d_mat4_perspective((gfx3d_fixed_t)(((gfx3d_wide_t)205887 * 60) / 180), fx(320, 200),
                                  gfx3d_fixed_from_int(1), gfx3d_fixed_from_int(20));
    mvp = gfx3d_mat4_mul(proj, gfx3d_mat4_mul(view, model));

    render_tex_scene(t, mvp, &tex, tris, n, culled);
}

static void test_tex_cube_angle(int idx, gfx3d_fixed_t ax_deg_scaled, gfx3d_fixed_t ay_deg_scaled,
                                const char *golden, const char *comment)
{
    static gfx3d_pixel_t pixels[SCENE_W * SCENE_H];
    static int32_t depth[SCENE_W * SCENE_H];
    gfx3d_target t;
    uint32_t culled = 0;
    gfx3d_fixed_t pi = (gfx3d_fixed_t)205887;
    gfx3d_fixed_t ax = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * ax_deg_scaled) / 180);
    gfx3d_fixed_t ay = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * ay_deg_scaled) / 180);
    gfx3d_mat4 model = gfx3d_mat4_mul(gfx3d_mat4_rotate_x(ax), gfx3d_mat4_rotate_y(ay));
    char name[64];

    snprintf(name, sizeof(name), "gfx3d tex cube %d", idx);
    ktest_begin(name);

    t.pixels = pixels;
    t.depth = depth;
    t.width = SCENE_W;
    t.height = SCENE_H;
    t.stride_pixels = SCENE_W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    scene_tex_cube(&t, model, &culled);
    printf("  tex_cube_%d: 12 triangles, %u culled\n", idx, (unsigned)culled);
    check_scene(name, __LINE__, &t, golden, comment);
}

#define STRIPE_TEX_W 32u
#define STRIPE_TEX_H 32u

static gfx3d_pixel_t g_stripe_tex[STRIPE_TEX_W * STRIPE_TEX_H];
static const gfx3d_pixel_t STRIPE_BG = 0x2104; /* dark gray */
static const gfx3d_pixel_t STRIPE_FG = 0x07E0; /* bright green */

static void build_stripe_texture(void)
{
    uint32_t y;
    uint32_t x;

    for (y = 0; y < STRIPE_TEX_H; y++) {
        for (x = 0; x < STRIPE_TEX_W; x++) {
            bool stripe = (y >= 14u && y <= 17u);
            g_stripe_tex[y * STRIPE_TEX_W + x] = stripe ? STRIPE_FG : STRIPE_BG;
        }
    }
}

static double measure_stripe_deviation(const gfx3d_target *t, gfx3d_pixel_t stripe_color)
{
    int32_t min_x = -1;
    int32_t max_x = -1;
    double sum_y[SCENE_W];
    int32_t count_y[SCENE_W];
    uint32_t x;
    uint32_t y;
    double x0, y0, x1, y1, dx, dy, len, max_dev;

    for (x = 0; x < SCENE_W; x++) {
        sum_y[x] = 0.0;
        count_y[x] = 0;
    }

    for (y = 0; y < t->height; y++) {
        for (x = 0; x < t->width; x++) {
            gfx3d_pixel_t p = t->pixels[(size_t)y * t->stride_pixels + x];
            if (p == stripe_color) {
                sum_y[x] += (double)y;
                count_y[x]++;
                if (min_x < 0 || (int32_t)x < min_x) {
                    min_x = (int32_t)x;
                }
                if ((int32_t)x > max_x) {
                    max_x = (int32_t)x;
                }
            }
        }
    }

    if (min_x < 0 || max_x <= min_x) {
        return 1000.0;
    }

    x0 = (double)min_x;
    y0 = sum_y[min_x] / (double)count_y[min_x];
    x1 = (double)max_x;
    y1 = sum_y[max_x] / (double)count_y[max_x];
    dx = x1 - x0;
    dy = y1 - y0;
    len = dx * dx + dy * dy;
    if (len <= 0.0) {
        return 1000.0;
    }
    len = 1.0; /* we use line through endpoints: y = y0 + dy/dx*(x-x0) */

    {
        int32_t max_count = 0;
        for (x = (uint32_t)min_x; x <= (uint32_t)max_x; x++) {
            if (count_y[x] > max_count) {
                max_count = count_y[x];
            }
        }
        /* Ignore columns where the stripe band is clipped by the quad edge;
         * they bias the center toward the visible edge. */
        min_x = -1;
        max_x = -1;
        for (x = 0; x < SCENE_W; x++) {
            if (count_y[x] >= max_count && max_count > 0) {
                if (min_x < 0)
                    min_x = (int32_t)x;
                max_x = (int32_t)x;
            }
        }
        if (min_x >= 0 && max_x > min_x) {
            x0 = (double)min_x;
            y0 = sum_y[min_x] / (double)count_y[min_x];
            x1 = (double)max_x;
            y1 = sum_y[max_x] / (double)count_y[max_x];
            dx = x1 - x0;
            dy = y1 - y0;
        }
    }

    max_dev = 0.0;
    for (x = (uint32_t)min_x; x <= (uint32_t)max_x; x++) {
        if (count_y[x] > 0 && min_x >= 0 && (double)count_y[x] >= 1.0) {
            int32_t max_count2 = 0;
            uint32_t xx;
            for (xx = (uint32_t)min_x; xx <= (uint32_t)max_x; xx++) {
                if (count_y[xx] > max_count2)
                    max_count2 = count_y[xx];
            }
            if (count_y[x] < max_count2)
                continue;
            {
                double cy = sum_y[x] / (double)count_y[x];
                double ly = y0 + dy * ((double)x - x0) / dx;
                double dev = cy - ly;
                if (dev < 0.0) {
                    dev = -dev;
                }
                if (dev > max_dev) {
                    max_dev = dev;
                }
            }
        }
    }
    (void)len;
    return max_dev;
}

static void test_texture_perspective(void)
{
    static gfx3d_pixel_t pixels[SCENE_W * SCENE_H];
    static int32_t depth[SCENE_W * SCENE_H];
    gfx3d_target t;
    gfx3d_texture tex;
    uint32_t culled = 0;
    double dev;
    /* A receding quad: near edge wide, far edge narrow. */
    tex_tri tris[2];
    gfx3d_mat4 proj;
    gfx3d_mat4 view;
    gfx3d_mat4 mvp;
    gfx3d_vec3 eye = {0, (gfx3d_fixed_t)(2 * 65536), (gfx3d_fixed_t)(1 * 65536)};
    gfx3d_vec3 center = {0, 0, (gfx3d_fixed_t)(-6 * 65536)};
    gfx3d_vec3 up = {0, (gfx3d_fixed_t)(1 * 65536), 0};
    gfx3d_fixed_t pi = (gfx3d_fixed_t)205887;

    ktest_begin("gfx3d texture: perspective");

    build_stripe_texture();
    tex.pixels = g_stripe_tex;
    tex.width = STRIPE_TEX_W;
    tex.height = STRIPE_TEX_H;
    tex.wrap = GFX3D_WRAP_CLAMP;

    t.pixels = pixels;
    t.depth = depth;
    t.width = SCENE_W;
    t.height = SCENE_H;
    t.stride_pixels = SCENE_W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    /* Quad in view/world space: a floor rectangle receding in -Z. */
    /* near-left, near-right, far-right, far-left */
    {
        gfx3d_vec3 p0 = {(gfx3d_fixed_t)(-2 * 65536), (gfx3d_fixed_t)(-1 * 65536),
                         (gfx3d_fixed_t)(-2 * 65536)};
        gfx3d_vec3 p1 = {(gfx3d_fixed_t)(2 * 65536), (gfx3d_fixed_t)(-1 * 65536),
                         (gfx3d_fixed_t)(-2 * 65536)};
        gfx3d_vec3 p2 = {(gfx3d_fixed_t)(0.5 * 65536), (gfx3d_fixed_t)(-1 * 65536),
                         (gfx3d_fixed_t)(-12 * 65536)};
        gfx3d_vec3 p3 = {(gfx3d_fixed_t)(-0.5 * 65536), (gfx3d_fixed_t)(-1 * 65536),
                         (gfx3d_fixed_t)(-12 * 65536)};

        tris[0].p[0] = p0;
        tris[0].p[1] = p2;
        tris[0].p[2] = p1;
        tris[0].u[0] = 0;
        tris[0].v[0] = 0;
        tris[0].u[1] = GFX3D_ONE;
        tris[0].v[1] = GFX3D_ONE;
        tris[0].u[2] = GFX3D_ONE;
        tris[0].v[2] = 0;
        tris[0].color = 0xFFFF;

        tris[1].p[0] = p0;
        tris[1].p[1] = p3;
        tris[1].p[2] = p2;
        tris[1].u[0] = 0;
        tris[1].v[0] = 0;
        tris[1].u[1] = 0;
        tris[1].v[1] = GFX3D_ONE;
        tris[1].u[2] = GFX3D_ONE;
        tris[1].v[2] = GFX3D_ONE;
        tris[1].color = 0xFFFF;
    }

    if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
        view = gfx3d_mat4_identity();
    }
    proj = gfx3d_mat4_perspective((gfx3d_fixed_t)(((gfx3d_wide_t)pi * 60) / 180), fx(320, 200),
                                  gfx3d_fixed_from_int(1), gfx3d_fixed_from_int(30));
    mvp = gfx3d_mat4_mul(proj, view);

    render_tex_scene(&t, mvp, &tex, tris, 2, &culled);
    dev = measure_stripe_deviation(&t, STRIPE_FG);
    printf("  perspective max deviation: %.4f px\n", dev);
    ktest_checks++;
    g_checked++;
    if (dev >= 1.0) {
        ktest_fail(__FILE__, __LINE__, "perspective deviation %.4f >= 1.0 px", dev);
    }
}

static void test_texture_wrap_repeat_clamp(void)
{
    enum { W = 4, H = 4 };
    /* 2x2 texture: (0,0)=red, (1,0)=green, (0,1)=blue, (1,1)=white */
    gfx3d_pixel_t texpx[4] = {
        gfx3d_rgb565(255, 0, 0),
        gfx3d_rgb565(0, 255, 0),
        gfx3d_rgb565(0, 0, 255),
        gfx3d_rgb565(255, 255, 255),
    };
    gfx3d_texture tex;
    gfx3d_pixel_t pixels[W * H];
    int32_t depth[W * H];
    gfx3d_target t;
    gfx3d_vertex v0, v1, v2;

    ktest_begin("gfx3d texture: wrap REPEAT/CLAMP");

    tex.pixels = texpx;
    tex.width = 2;
    tex.height = 2;

    /* Big triangle covering whole 4x4 target. All vertices same UV so every
     * pixel samples the same texel. inv_w = 1.0 for affine/identity. */
    v0 = (gfx3d_vertex){
        (gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(-1 * 65536), 0, 0, 0, 0, GFX3D_ONE};
    v1 = (gfx3d_vertex){
        (gfx3d_fixed_t)(10 * 65536), (gfx3d_fixed_t)(-1 * 65536), 0, 0, 0, 0, GFX3D_ONE};
    v2 = (gfx3d_vertex){
        (gfx3d_fixed_t)(-1 * 65536), (gfx3d_fixed_t)(10 * 65536), 0, 0, 0, 0, GFX3D_ONE};

    /* REPEAT: u=1.5,v=0.25 -> texel (1,0) = green */
    tex.wrap = GFX3D_WRAP_REPEAT;
    t.pixels = pixels;
    t.depth = depth;
    t.width = W;
    t.height = H;
    t.stride_pixels = W;
    gfx3d_target_clear(&t, 0);
    gfx3d_target_clear_depth(&t);
    v0.u = fx(3, 2);
    v0.v = fx(1, 4);
    v1.u = fx(3, 2);
    v1.v = fx(1, 4);
    v2.u = fx(3, 2);
    v2.v = fx(1, 4);
    gfx3d_draw_triangle_textured(&t, &tex, v0, v1, v2, NULL);
    check_int("repeat (1.5,0.25)", __LINE__, (int32_t)pixels[1 * W + 1],
              (int32_t)gfx3d_rgb565(0, 255, 0));

    /* REPEAT: u=-0.5,v=0.75 -> texel (1,1) = white */
    gfx3d_target_clear(&t, 0);
    gfx3d_target_clear_depth(&t);
    v0.u = fx(-1, 2);
    v0.v = fx(3, 4);
    v1.u = fx(-1, 2);
    v1.v = fx(3, 4);
    v2.u = fx(-1, 2);
    v2.v = fx(3, 4);
    gfx3d_draw_triangle_textured(&t, &tex, v0, v1, v2, NULL);
    check_int("repeat (-0.5,0.75)", __LINE__, (int32_t)pixels[1 * W + 1],
              (int32_t)gfx3d_rgb565(255, 255, 255));

    /* CLAMP: u=1.5,v=0.25 -> clamp to (1,0) = green */
    tex.wrap = GFX3D_WRAP_CLAMP;
    gfx3d_target_clear(&t, 0);
    gfx3d_target_clear_depth(&t);
    v0.u = fx(3, 2);
    v0.v = fx(1, 4);
    v1.u = fx(3, 2);
    v1.v = fx(1, 4);
    v2.u = fx(3, 2);
    v2.v = fx(1, 4);
    gfx3d_draw_triangle_textured(&t, &tex, v0, v1, v2, NULL);
    check_int("clamp (1.5,0.25)", __LINE__, (int32_t)pixels[1 * W + 1],
              (int32_t)gfx3d_rgb565(0, 255, 0));

    /* CLAMP: u=-0.5,v=0.75 -> clamp to (0,1) = blue */
    gfx3d_target_clear(&t, 0);
    gfx3d_target_clear_depth(&t);
    v0.u = fx(-1, 2);
    v0.v = fx(3, 4);
    v1.u = fx(-1, 2);
    v1.v = fx(3, 4);
    v2.u = fx(-1, 2);
    v2.v = fx(3, 4);
    gfx3d_draw_triangle_textured(&t, &tex, v0, v1, v2, NULL);
    check_int("clamp (-0.5,0.75)", __LINE__, (int32_t)pixels[1 * W + 1],
              (int32_t)gfx3d_rgb565(0, 0, 255));
}

static void test_texture_clamp_oob(void)
{
    enum { W = 4, H = 4 };
    gfx3d_pixel_t texpx[4] = {
        gfx3d_rgb565(10, 20, 30),
        gfx3d_rgb565(40, 50, 60),
        gfx3d_rgb565(70, 80, 90),
        gfx3d_rgb565(100, 110, 120),
    };
    gfx3d_texture tex = {texpx, 2, 2, GFX3D_WRAP_CLAMP};
    gfx3d_pixel_t pixels[W * H];
    int32_t depth[W * H];
    gfx3d_target t;
    gfx3d_vertex v0, v1, v2;

    ktest_begin("gfx3d texture: clamp OOB");

    t.pixels = pixels;
    t.depth = depth;
    t.width = W;
    t.height = H;
    t.stride_pixels = W;
    gfx3d_target_clear(&t, 0);
    gfx3d_target_clear_depth(&t);

    v0 = (gfx3d_vertex){(gfx3d_fixed_t)(-1 * 65536),
                        (gfx3d_fixed_t)(-1 * 65536),
                        0,
                        0,
                        fx(100, 1),
                        fx(-100, 1),
                        GFX3D_ONE};
    v1 = (gfx3d_vertex){(gfx3d_fixed_t)(10 * 65536),
                        (gfx3d_fixed_t)(-1 * 65536),
                        0,
                        0,
                        fx(100, 1),
                        fx(-100, 1),
                        GFX3D_ONE};
    v2 = (gfx3d_vertex){(gfx3d_fixed_t)(-1 * 65536),
                        (gfx3d_fixed_t)(10 * 65536),
                        0,
                        0,
                        fx(100, 1),
                        fx(-100, 1),
                        GFX3D_ONE};
    gfx3d_draw_triangle_textured(&t, &tex, v0, v1, v2, NULL);

    /* (100, -100) clamped to (1,0) = green-ish texpx[1] */
    check_int("clamp extreme", __LINE__, (int32_t)pixels[2 * W + 2],
              (int32_t)gfx3d_rgb565(40, 50, 60));
}

static void test_texture_guard_pixels(void)
{
    enum { W = 4, H = 4, STRIDE = 8 };
    gfx3d_pixel_t texpx[4] = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    gfx3d_texture tex = {texpx, 2, 2, GFX3D_WRAP_REPEAT};
    gfx3d_pixel_t pixels[H * STRIDE];
    int32_t depth[H * STRIDE];
    gfx3d_target t;
    gfx3d_pixel_t sentinel = 0xBEEF;
    uint32_t y;
    uint32_t x;
    bool guard_ok = true;

    ktest_begin("gfx3d texture: guard pixels");

    for (y = 0; y < H; y++) {
        for (x = 0; x < STRIDE; x++) {
            pixels[y * STRIDE + x] = sentinel;
            depth[y * STRIDE + x] = 12345;
        }
    }

    t.pixels = pixels;
    t.depth = depth;
    t.width = W;
    t.height = H;
    t.stride_pixels = STRIDE;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    gfx3d_draw_triangle_textured(
        &t, &tex,
        (gfx3d_vertex){(gfx3d_fixed_t)(-10 * 65536), (gfx3d_fixed_t)(-10 * 65536), 0, 0, 0, 0,
                       GFX3D_ONE},
        (gfx3d_vertex){(gfx3d_fixed_t)(20 * 65536), (gfx3d_fixed_t)(-10 * 65536), 0, 0, GFX3D_ONE,
                       0, GFX3D_ONE},
        (gfx3d_vertex){(gfx3d_fixed_t)(-10 * 65536), (gfx3d_fixed_t)(20 * 65536), 0, 0, 0,
                       GFX3D_ONE, GFX3D_ONE},
        NULL);

    for (y = 0; y < H; y++) {
        for (x = W; x < STRIDE; x++) {
            if (pixels[y * STRIDE + x] != sentinel || depth[y * STRIDE + x] != 12345) {
                guard_ok = false;
            }
        }
    }
    check_bool("guard pixels untouched", __LINE__, guard_ok, true);
}

void test_gfx3d_texture(void)
{
    g_checked = 0;
    ensure_tex_ppm();

    test_texture_wrap_repeat_clamp();
    test_texture_clamp_oob();
    test_texture_guard_pixels();
    test_texture_perspective();

    test_tex_cube_angle(0, 20, 30, "tex_cube_0.ppm",
                        "gfx3d lane G4: textured cube angle 0, 320x200 RGB565");
    test_tex_cube_angle(1, -25, 45, "tex_cube_1.ppm",
                        "gfx3d lane G4: textured cube angle 1, 320x200 RGB565");
    test_tex_cube_angle(2, 35, -40, "tex_cube_2.ppm",
                        "gfx3d lane G4: textured cube angle 2, 320x200 RGB565");

    printf("gfx3d texture: %d checks\n", g_checked);
}
