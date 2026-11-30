/*
 * Micro OS — software rasterizer gate (plan-gpu, lane G3).
 *
 * The three golden scenes are rendered in 320x200 RGB565 and compared with
 * the PPM files in tests/corpus/gfx3d/. The golden files were generated once
 * by this same rasterizer and committed; the test compares byte for byte and
 * reports the number of differing pixels, which must be zero. A difference
 * means the rasterizer changed its output, and the answer is to find the
 * first differing row and the reason, not to replace the golden file.
 *
 * The behavior checks below the scenes pin the rules the lane requires:
 * a pixel outside the buffer is never written, a back face is culled and
 * counted, the near plane clips a triangle, and a nearer fragment wins the
 * depth test over a farther one.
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

static void check_u32(const char *name, int line, uint32_t got, uint32_t expected)
{
    ktest_checks++;
    g_checked++;
    if (got != expected) {
        ktest_fail(__FILE__, line, "%s: got %u expected %u", name, (unsigned)got,
                   (unsigned)expected);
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

/* --- PPM (P6) ------------------------------------------------------------ */

typedef struct ppm_image {
    uint32_t width;
    uint32_t height;
    uint8_t *rgb; /* width * height * 3 */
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

    /* Skip whitespace and comment lines. PPM comments start with '#' and run
     * to the end of the line; they may appear before width, height or maxval. */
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
    /* Consume the single whitespace byte that separates maxval from raster. */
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

    /* Expand to 8 bits by replicating the high bits into the low bits, which
     * maps the full range exactly at both ends: 0 -> 0 and max -> 255. */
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

    /*
     * The golden file is committed. To regenerate it during development, set
     * GFX3D_WRITE_GOLDEN=1 and run the test once; the file is written to the
     * corpus directory and the comparison still runs against it.
     */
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

static inline gfx3d_fixed_t fx(int32_t n, int32_t d)
{
    /* Q16.16 from a rational n/d, rounded to nearest. */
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

typedef struct scene_tri {
    gfx3d_vec3 p[3];
    gfx3d_pixel_t color[3]; /* per-vertex for Gouraud; same for flat */
} scene_tri;

static void render_scene(gfx3d_target *t, gfx3d_mat4 mvp, const scene_tri *tris, size_t count,
                         uint32_t *culled)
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

        gfx3d_draw_triangle_clip(t, c0, tris[i].color[0], c1, tris[i].color[1], c2,
                                 tris[i].color[2], vx, vy, vw, vh, culled);
    }
}

static void scene_cube(gfx3d_target *t, uint32_t *culled)
{
    /* A unit cube centered at the origin. Each face has its own flat color.
     * Vertices are ordered so that the outward face is front-facing in the
     * screen coordinate system after the y-flipping viewport transform. */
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
    /* Faces: front(+z), back(-z), right(+x), left(-x), top(+y), bottom(-y). */
    static const int faces[6][4] = {
        {4, 5, 6, 7}, {1, 0, 3, 2}, {5, 1, 2, 6}, {0, 4, 7, 3}, {7, 6, 2, 3}, {0, 1, 5, 4},
    };
    static const gfx3d_pixel_t colors[6] = {
        0xF800, /* red */
        0x07E0, /* green */
        0x001F, /* blue */
        0xFFE0, /* yellow */
        0xF81F, /* magenta */
        0x07FF, /* cyan */
    };
    scene_tri tris[12];
    size_t n = 0;
    int i;
    gfx3d_mat4 model;
    gfx3d_mat4 view;
    gfx3d_mat4 proj;
    gfx3d_mat4 mvp;
    gfx3d_vec3 eye = {0, 0, (gfx3d_fixed_t)(5 * 65536)};
    gfx3d_vec3 center = {0, 0, 0};
    gfx3d_vec3 up = {0, (gfx3d_fixed_t)(1 * 65536), 0};

    for (i = 0; i < 6; i++) {
        int a = faces[i][0];
        int b = faces[i][1];
        int c = faces[i][2];
        int d = faces[i][3];

        tris[n].p[0] = v[a];
        tris[n].p[1] = v[b];
        tris[n].p[2] = v[c];
        tris[n].color[0] = colors[i];
        tris[n].color[1] = colors[i];
        tris[n].color[2] = colors[i];
        n++;
        tris[n].p[0] = v[a];
        tris[n].p[1] = v[c];
        tris[n].p[2] = v[d];
        tris[n].color[0] = colors[i];
        tris[n].color[1] = colors[i];
        tris[n].color[2] = colors[i];
        n++;
    }

    /* Model: rotate around Y then X to show three faces. Angles are in
     * Q16.16 radians: pi is 205887 in Q16.16. */
    {
        gfx3d_fixed_t pi = (gfx3d_fixed_t)205887;
        gfx3d_fixed_t ay = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * 30) / 180);
        gfx3d_fixed_t ax = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * 20) / 180);

        model = gfx3d_mat4_mul(gfx3d_mat4_rotate_x(ax), gfx3d_mat4_rotate_y(ay));
    }

    if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
        view = gfx3d_mat4_identity();
    }
    proj = gfx3d_mat4_perspective((gfx3d_fixed_t)(((gfx3d_wide_t)205887 * 60) / 180), fx(320, 200),
                                  gfx3d_fixed_from_int(1), gfx3d_fixed_from_int(20));
    mvp = gfx3d_mat4_mul(proj, gfx3d_mat4_mul(view, model));

    render_scene(t, mvp, tris, n, culled);
}

static void sincos_from_rotate_y(gfx3d_fixed_t angle, gfx3d_fixed_t *s, gfx3d_fixed_t *c)
{
    gfx3d_mat4 m = gfx3d_mat4_rotate_y(angle);

    *c = m.m[0];
    *s = m.m[2];
}

static void sincos_from_rotate_x(gfx3d_fixed_t angle, gfx3d_fixed_t *s, gfx3d_fixed_t *c)
{
    gfx3d_mat4 m = gfx3d_mat4_rotate_x(angle);

    *c = m.m[5];
    *s = m.m[6];
}

static gfx3d_pixel_t color_from_normal(gfx3d_fixed_t nx, gfx3d_fixed_t ny, gfx3d_fixed_t nz)
{
    /* Map normal components from [-1,1] to [0,255] as 8-bit channels, then
     * pack to RGB565. This gives a smooth color variation over the sphere and
     * makes the Gouraud interpolation visible in the golden image. */
    int32_t r = (int32_t)(((gfx3d_wide_t)nx + GFX3D_ONE) * 255 / (2 * GFX3D_ONE));
    int32_t g = (int32_t)(((gfx3d_wide_t)ny + GFX3D_ONE) * 255 / (2 * GFX3D_ONE));
    int32_t b = (int32_t)(((gfx3d_wide_t)nz + GFX3D_ONE) * 255 / (2 * GFX3D_ONE));

    if (r < 0) {
        r = 0;
    }
    if (g < 0) {
        g = 0;
    }
    if (b < 0) {
        b = 0;
    }
    if (r > 255) {
        r = 255;
    }
    if (g > 255) {
        g = 255;
    }
    if (b > 255) {
        b = 255;
    }
    return gfx3d_rgb565((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

static void scene_sphere(gfx3d_target *t, uint32_t *culled, uint32_t *out_tris)
{
    enum { STACKS = 16, SLICES = 30 };
    /* (STACKS+1)*(SLICES+1) vertices, STACKS*SLICES*2 triangles. */
    gfx3d_vec3 verts[(STACKS + 1) * (SLICES + 1)];
    gfx3d_pixel_t vcol[(STACKS + 1) * (SLICES + 1)];
    scene_tri tris[STACKS * SLICES * 2];
    size_t nverts = 0;
    size_t ntris = 0;
    int i;
    int j;
    gfx3d_mat4 model;
    gfx3d_mat4 view;
    gfx3d_mat4 proj;
    gfx3d_mat4 mvp;
    gfx3d_vec3 eye = {0, 0, (gfx3d_fixed_t)(3 * 65536)};
    gfx3d_vec3 center = {0, 0, 0};
    gfx3d_vec3 up = {0, (gfx3d_fixed_t)(1 * 65536), 0};
    gfx3d_fixed_t pi = (gfx3d_fixed_t)205887;

    for (i = 0; i <= STACKS; i++) {
        gfx3d_fixed_t phi = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * i) / STACKS);
        gfx3d_fixed_t sp;
        gfx3d_fixed_t cp;

        sincos_from_rotate_x(phi, &sp, &cp);
        for (j = 0; j <= SLICES; j++) {
            gfx3d_fixed_t theta = (gfx3d_fixed_t)(((gfx3d_wide_t)2 * pi * j) / SLICES);
            gfx3d_fixed_t st;
            gfx3d_fixed_t ct;
            gfx3d_vec3 p;

            sincos_from_rotate_y(theta, &st, &ct);
            p.x = gfx3d_fixed_mul(sp, ct);
            p.y = cp;
            p.z = gfx3d_fixed_mul(sp, st);
            verts[nverts] = p;
            vcol[nverts] = color_from_normal(p.x, p.y, p.z);
            nverts++;
        }
    }

    for (i = 0; i < STACKS; i++) {
        for (j = 0; j < SLICES; j++) {
            int a = i * (SLICES + 1) + j;
            int b = a + SLICES + 1;
            int c = b + 1;
            int d = a + 1;

            tris[ntris].p[0] = verts[a];
            tris[ntris].p[1] = verts[b];
            tris[ntris].p[2] = verts[d];
            tris[ntris].color[0] = vcol[a];
            tris[ntris].color[1] = vcol[b];
            tris[ntris].color[2] = vcol[d];
            ntris++;
            tris[ntris].p[0] = verts[d];
            tris[ntris].p[1] = verts[b];
            tris[ntris].p[2] = verts[c];
            tris[ntris].color[0] = vcol[d];
            tris[ntris].color[1] = vcol[b];
            tris[ntris].color[2] = vcol[c];
            ntris++;
        }
    }

    {
        gfx3d_fixed_t ax = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * 25) / 180);
        gfx3d_fixed_t ay = (gfx3d_fixed_t)(((gfx3d_wide_t)pi * 35) / 180);

        model = gfx3d_mat4_mul(gfx3d_mat4_rotate_x(ax), gfx3d_mat4_rotate_y(ay));
    }
    if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
        view = gfx3d_mat4_identity();
    }
    proj = gfx3d_mat4_perspective((gfx3d_fixed_t)(((gfx3d_wide_t)pi * 60) / 180), fx(320, 200),
                                  gfx3d_fixed_from_int(1), gfx3d_fixed_from_int(20));
    mvp = gfx3d_mat4_mul(proj, gfx3d_mat4_mul(view, model));
    render_scene(t, mvp, tris, ntris, culled);
    if (out_tris != NULL) {
        *out_tris = (uint32_t)ntris;
    }
}

static void scene_plane(gfx3d_target *t, uint32_t *culled)
{
    /* A plane made of two triangles with two different flat colors. The plane
     * is tilted toward the camera so both triangles are visible and the depth
     * buffer has a gradient across it. */
    scene_tri tris[2];
    gfx3d_mat4 model;
    gfx3d_mat4 view;
    gfx3d_mat4 proj;
    gfx3d_mat4 mvp;
    gfx3d_vec3 eye = {0, (gfx3d_fixed_t)(2 * 65536), (gfx3d_fixed_t)(4 * 65536)};
    gfx3d_vec3 center = {0, 0, 0};
    gfx3d_vec3 up = {0, (gfx3d_fixed_t)(1 * 65536), 0};
    gfx3d_fixed_t pi = (gfx3d_fixed_t)205887;
    gfx3d_pixel_t c0 = gfx3d_rgb565(220, 80, 60);
    gfx3d_pixel_t c1 = gfx3d_rgb565(60, 140, 220);

    /* A quad on y=0 in model space, split into two triangles of different
     * colors. The winding gives a +y normal so the camera above the plane sees
     * the front faces. */
    tris[0].p[0] = (gfx3d_vec3){(gfx3d_fixed_t)(-2 * 65536), 0, (gfx3d_fixed_t)(-2 * 65536)};
    tris[0].p[1] = (gfx3d_vec3){(gfx3d_fixed_t)(2 * 65536), 0, (gfx3d_fixed_t)(2 * 65536)};
    tris[0].p[2] = (gfx3d_vec3){(gfx3d_fixed_t)(2 * 65536), 0, (gfx3d_fixed_t)(-2 * 65536)};
    tris[0].color[0] = c0;
    tris[0].color[1] = c0;
    tris[0].color[2] = c0;

    tris[1].p[0] = (gfx3d_vec3){(gfx3d_fixed_t)(-2 * 65536), 0, (gfx3d_fixed_t)(-2 * 65536)};
    tris[1].p[1] = (gfx3d_vec3){(gfx3d_fixed_t)(-2 * 65536), 0, (gfx3d_fixed_t)(2 * 65536)};
    tris[1].p[2] = (gfx3d_vec3){(gfx3d_fixed_t)(2 * 65536), 0, (gfx3d_fixed_t)(2 * 65536)};
    tris[1].color[0] = c1;
    tris[1].color[1] = c1;
    tris[1].color[2] = c1;

    model = gfx3d_mat4_identity();
    if (!gfx3d_mat4_look_at(eye, center, up, &view)) {
        view = gfx3d_mat4_identity();
    }
    proj = gfx3d_mat4_perspective((gfx3d_fixed_t)(((gfx3d_wide_t)pi * 60) / 180), fx(320, 200),
                                  gfx3d_fixed_from_int(1), gfx3d_fixed_from_int(20));
    mvp = gfx3d_mat4_mul(proj, gfx3d_mat4_mul(view, model));
    render_scene(t, mvp, tris, 2, culled);
}

/* --- Behavior checks ----------------------------------------------------- */

static void test_raster_bounds(void)
{
    enum { W = 4, H = 4, STRIDE = 8 };
    gfx3d_pixel_t pixels[H * STRIDE];
    int32_t depth[H * STRIDE];
    gfx3d_target t;
    gfx3d_pixel_t sentinel = 0xBEEF;
    uint32_t y;
    uint32_t x;
    bool guard_ok = true;

    ktest_begin("gfx3d raster: bounds");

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

    /* A large triangle that extends far outside the 4x4 target. */
    gfx3d_draw_triangle(&t,
                        (gfx3d_vertex){(gfx3d_fixed_t)(-10 * 65536), (gfx3d_fixed_t)(-10 * 65536),
                                       0, 0xFFFF, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(20 * 65536), (gfx3d_fixed_t)(-10 * 65536), 0,
                                       0xFFFF, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(-10 * 65536), (gfx3d_fixed_t)(20 * 65536), 0,
                                       0xFFFF, 0, 0, 0},
                        NULL);

    /* Guard pixels outside the target width but inside the stride must remain
     * untouched, proving the rasterizer never writes past width. */
    for (y = 0; y < H; y++) {
        for (x = W; x < STRIDE; x++) {
            if (pixels[y * STRIDE + x] != sentinel || depth[y * STRIDE + x] != 12345) {
                guard_ok = false;
            }
        }
    }
    check_bool("guard pixels untouched", __LINE__, guard_ok, true);
}

static void test_raster_backface(void)
{
    enum { W = 8, H = 8 };
    gfx3d_pixel_t pixels[W * H];
    int32_t depth[W * H];
    gfx3d_target t;
    uint32_t culled = 0;
    uint32_t y;
    uint32_t x;
    bool any_written = false;

    ktest_begin("gfx3d raster: back-face culling");

    t.pixels = pixels;
    t.depth = depth;
    t.width = W;
    t.height = H;
    t.stride_pixels = W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    /* This winding produces a negative signed area in screen coordinates, so
     * the triangle is a back face and must be culled. */
    gfx3d_draw_triangle(&t,
                        (gfx3d_vertex){(gfx3d_fixed_t)(1 * 65536 + 32768),
                                       (gfx3d_fixed_t)(1 * 65536 + 32768), 0, 0xF800, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(2 * 65536 + 32768),
                                       (gfx3d_fixed_t)(6 * 65536 + 32768), 0, 0xF800, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(6 * 65536 + 32768),
                                       (gfx3d_fixed_t)(2 * 65536 + 32768), 0, 0xF800, 0, 0, 0},
                        &culled);

    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            if (pixels[y * W + x] != 0x0000) {
                any_written = true;
            }
        }
    }

    check_u32("culled count", __LINE__, culled, 1);
    check_bool("no pixels written", __LINE__, any_written, false);
}

static void test_raster_near_clip(void)
{
    enum { W = 16, H = 16 };
    gfx3d_pixel_t pixels[W * H];
    int32_t depth[W * H];
    gfx3d_target t;
    uint32_t drawn;
    uint32_t culled = 0;
    bool any_written = false;
    uint32_t y;
    uint32_t x;
    gfx3d_fixed_t vw = (gfx3d_fixed_t)(W << 16);
    gfx3d_fixed_t vh = (gfx3d_fixed_t)(H << 16);

    ktest_begin("gfx3d raster: near-plane clip");

    t.pixels = pixels;
    t.depth = depth;
    t.width = W;
    t.height = H;
    t.stride_pixels = W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    /* Fully behind the near plane: w <= epsilon, so nothing is drawn. */
    drawn = gfx3d_draw_triangle_clip(
        &t, gfx3d_vec4_make(0, 0, 0, 0), 0xFFFF, gfx3d_vec4_make(GFX3D_ONE, 0, 0, 0), 0xFFFF,
        gfx3d_vec4_make(0, GFX3D_ONE, 0, 0), 0xFFFF, 0, 0, vw, vh, &culled);
    check_u32("behind near draws 0", __LINE__, drawn, 0);

    /* A triangle crossing the near plane: one vertex behind, two in front.
     * It must be clipped into a visible polygon and rasterized. */
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);
    culled = 0;
    drawn = gfx3d_draw_triangle_clip(
        &t, gfx3d_vec4_make(0, 0, (gfx3d_fixed_t)(-32768), (gfx3d_fixed_t)(-32768)), 0x07E0,
        gfx3d_vec4_make((gfx3d_fixed_t)(-32768), (gfx3d_fixed_t)(-32768), GFX3D_ONE, GFX3D_ONE),
        0x07E0,
        gfx3d_vec4_make((gfx3d_fixed_t)(32768), (gfx3d_fixed_t)(-32768), GFX3D_ONE, GFX3D_ONE),
        0x07E0, 0, 0, vw, vh, &culled);
    check_bool("crossing near draws > 0", __LINE__, drawn > 0, true);

    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            if (pixels[y * W + x] != 0x0000) {
                any_written = true;
            }
        }
    }
    check_bool("clipped triangle wrote pixels", __LINE__, any_written, true);
}

static void test_raster_depth(void)
{
    enum { W = 8, H = 8 };
    gfx3d_pixel_t pixels[W * H];
    int32_t depth[W * H];
    gfx3d_target t;
    gfx3d_pixel_t near_color = 0xF800; /* red */
    gfx3d_pixel_t far_color = 0x001F;  /* blue */
    int cx = 2;
    int cy = 2;
    gfx3d_pixel_t center;

    ktest_begin("gfx3d raster: depth test");

    t.pixels = pixels;
    t.depth = depth;
    t.width = W;
    t.height = H;
    t.stride_pixels = W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    /* Far triangle first, then nearer triangle over the same area. The nearer
     * fragment has smaller depth and must win. Pixel (2,2) is inside the
     * triangle (1,1),(7,1),(1,7). */
    gfx3d_draw_triangle(&t,
                        (gfx3d_vertex){(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(1 * 65536),
                                       (gfx3d_fixed_t)(2 * 65536), far_color, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(7 * 65536), (gfx3d_fixed_t)(1 * 65536),
                                       (gfx3d_fixed_t)(2 * 65536), far_color, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(7 * 65536),
                                       (gfx3d_fixed_t)(2 * 65536), far_color, 0, 0, 0},
                        NULL);
    gfx3d_draw_triangle(&t,
                        (gfx3d_vertex){(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(1 * 65536),
                                       (gfx3d_fixed_t)(1 * 65536), near_color, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(7 * 65536), (gfx3d_fixed_t)(1 * 65536),
                                       (gfx3d_fixed_t)(1 * 65536), near_color, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(7 * 65536),
                                       (gfx3d_fixed_t)(1 * 65536), near_color, 0, 0, 0},
                        NULL);

    center = pixels[cy * W + cx];
    check_int("nearer color wins", __LINE__, (int32_t)center, (int32_t)near_color);

    /* Draw far over near: far must not replace near. */
    gfx3d_draw_triangle(&t,
                        (gfx3d_vertex){(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(1 * 65536),
                                       (gfx3d_fixed_t)(3 * 65536), far_color, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(7 * 65536), (gfx3d_fixed_t)(1 * 65536),
                                       (gfx3d_fixed_t)(3 * 65536), far_color, 0, 0, 0},
                        (gfx3d_vertex){(gfx3d_fixed_t)(1 * 65536), (gfx3d_fixed_t)(7 * 65536),
                                       (gfx3d_fixed_t)(3 * 65536), far_color, 0, 0, 0},
                        NULL);
    center = pixels[cy * W + cx];
    check_int("farther does not replace", __LINE__, (int32_t)center, (int32_t)near_color);
}

/* --- Scene gate ---------------------------------------------------------- */

static void test_raster_scene_cube(void)
{
    static gfx3d_pixel_t pixels[SCENE_W * SCENE_H];
    static int32_t depth[SCENE_W * SCENE_H];
    gfx3d_target t;
    uint32_t culled = 0;

    ktest_begin("gfx3d raster: cube scene");

    t.pixels = pixels;
    t.depth = depth;
    t.width = SCENE_W;
    t.height = SCENE_H;
    t.stride_pixels = SCENE_W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    scene_cube(&t, &culled);
    printf("  cube: 12 triangles, %u culled\n", (unsigned)culled);
    check_scene("cube", __LINE__, &t, "cube.ppm",
                "gfx3d lane G3: cube, 12 triangles, flat shading, 320x200 RGB565");
}

static void test_raster_scene_sphere(void)
{
    static gfx3d_pixel_t pixels[SCENE_W * SCENE_H];
    static int32_t depth[SCENE_W * SCENE_H];
    gfx3d_target t;
    uint32_t culled = 0;
    uint32_t tris = 0;

    ktest_begin("gfx3d raster: sphere scene");

    t.pixels = pixels;
    t.depth = depth;
    t.width = SCENE_W;
    t.height = SCENE_H;
    t.stride_pixels = SCENE_W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    scene_sphere(&t, &culled, &tris);
    printf("  sphere: %u triangles, %u culled\n", (unsigned)tris, (unsigned)culled);
    check_u32("sphere triangle count", __LINE__, tris, 960);
    check_scene("sphere", __LINE__, &t, "sphere.ppm",
                "gfx3d lane G3: sphere, 960 triangles, Gouraud shading, 320x200 RGB565");
}

static void test_raster_scene_plane(void)
{
    static gfx3d_pixel_t pixels[SCENE_W * SCENE_H];
    static int32_t depth[SCENE_W * SCENE_H];
    gfx3d_target t;
    uint32_t culled = 0;

    ktest_begin("gfx3d raster: plane scene");

    t.pixels = pixels;
    t.depth = depth;
    t.width = SCENE_W;
    t.height = SCENE_H;
    t.stride_pixels = SCENE_W;
    gfx3d_target_clear(&t, 0x0000);
    gfx3d_target_clear_depth(&t);

    scene_plane(&t, &culled);
    printf("  plane: 2 triangles, %u culled\n", (unsigned)culled);
    check_scene("plane", __LINE__, &t, "plane.ppm",
                "gfx3d lane G3: plane, 2 triangles, two flat colors, 320x200 RGB565");
}

void test_gfx3d_raster(void)
{
    g_checked = 0;
    test_raster_bounds();
    test_raster_backface();
    test_raster_near_clip();
    test_raster_depth();
    test_raster_scene_cube();
    test_raster_scene_sphere();
    test_raster_scene_plane();
    printf("gfx3d raster: %d checks\n", g_checked);
}
