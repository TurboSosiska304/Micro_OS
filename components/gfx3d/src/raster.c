/*
 * Micro OS — software rasterizer (plan-gpu, lane G3).
 *
 * The rasterizer fills triangles by evaluating the three edge functions at
 * every pixel center inside the triangle bounding box. The edge function is
 * the 2D cross product of two edge vectors; its sign tells which side of the
 * edge a point lies on, and its value at the three vertices gives the
 * barycentric weights used for depth and color interpolation.
 *
 * All coordinates on this path are integers. Screen positions arrive as
 * Q16.16 fixed-point values, the edge functions are computed as 64-bit
 * products of those values (Q32.32), and the inside test is a sign check on
 * those 64-bit values. No floating-point type is used and no libm function
 * is called, so the same input produces the same pixels on every port.
 */
#include "gfx3d/raster.h"

#include <limits.h>
#include <stddef.h>

#include "gfx3d/clip.h"

/*
 * The edge function E(a, b, p) = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) *
 * (p.x - a.x). The operands are Q16.16 coordinates, so the result is
 * Q32.32 in 64 bits. The sign is the side of the directed edge a->b: for
 * the winding used by this rasterizer, a positive value means the point is
 * inside the triangle when all three edges agree.
 */
static inline gfx3d_wide_t edge_fn(gfx3d_fixed_t ax, gfx3d_fixed_t ay, gfx3d_fixed_t bx,
                                   gfx3d_fixed_t by, gfx3d_fixed_t px, gfx3d_fixed_t py)
{
    /*
     * The differences are taken in 64 bits: a Q16.16 coordinate may be as
     * large as the clipped plane allows, and the difference of two of them
     * does not fit in 32 bits - the overflow is what the sanitizer of the
     * suite found here first.
     */
    return ((gfx3d_wide_t)bx - ax) * ((gfx3d_wide_t)py - ay) -
           ((gfx3d_wide_t)by - ay) * ((gfx3d_wide_t)px - ax);
}

/*
 * The barycentric sum: (w0*v0 + w1*v1 + w2*v2) / area, where the weights are
 * Q32.32 and the values are Q16.16. A single product may be as large as
 * 2^62 * 2^16, which does not fit in 64 bits; the sum and the division are
 * done in 128 bits. The sanitizer of the suite found the overflow in the
 * colour interpolation first, and a wrapped product is a wrong pixel, not a
 * slower one.
 */
static inline gfx3d_wide_t bary(gfx3d_wide_t w0, gfx3d_wide_t w1, gfx3d_wide_t w2, gfx3d_fixed_t v0,
                                gfx3d_fixed_t v1, gfx3d_fixed_t v2, gfx3d_wide_t area)
{
#if defined(__SIZEOF_INT128__)
    __int128 sum = (__int128)w0 * v0 + (__int128)w1 * v1 + (__int128)w2 * v2;

    return (gfx3d_wide_t)(sum / (__int128)area);
#else
    /* A machine without 128-bit arithmetic is the board, and the board has no
     * 3D (plan-gpu): the build stops here rather than lie about a pixel. */
#error "the rasterizer needs 128-bit arithmetic for the barycentric weights"
#endif
}

void gfx3d_target_clear(gfx3d_target *target, gfx3d_pixel_t pixel)
{
    uint32_t y;
    uint32_t x;

    if (target == NULL || target->pixels == NULL) {
        return;
    }

    for (y = 0; y < target->height; y++) {
        gfx3d_pixel_t *row = target->pixels + (size_t)y * target->stride_pixels;

        for (x = 0; x < target->width; x++) {
            row[x] = pixel;
        }
    }
}

void gfx3d_target_clear_depth(gfx3d_target *target)
{
    uint32_t y;
    uint32_t x;

    if (target == NULL || target->depth == NULL) {
        return;
    }

    for (y = 0; y < target->height; y++) {
        int32_t *row = target->depth + (size_t)y * target->stride_pixels;

        for (x = 0; x < target->width; x++) {
            row[x] = INT32_MAX;
        }
    }
}

static inline int32_t clamp_i32(gfx3d_wide_t v, int32_t lo, int32_t hi)
{
    if (v < (gfx3d_wide_t)lo) {
        return lo;
    }
    if (v > (gfx3d_wide_t)hi) {
        return hi;
    }
    return (int32_t)v;
}

static inline int32_t fixed_floor_to_int(gfx3d_fixed_t v)
{
    /* Arithmetic right shift of a negative Q16.16 value floors toward
     * negative infinity, which is the correct bound for a bounding box. */
    return (int32_t)(v >> 16);
}

static inline int32_t fixed_ceil_to_int(gfx3d_fixed_t v)
{
    gfx3d_fixed_t one = (gfx3d_fixed_t)GFX3D_ONE;
    gfx3d_wide_t sum = (gfx3d_wide_t)v + (gfx3d_wide_t)one - 1;

    return (int32_t)(sum >> 16);
}

static inline uint32_t min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

static inline uint32_t max_u32(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

static inline gfx3d_fixed_t min_fixed(gfx3d_fixed_t a, gfx3d_fixed_t b)
{
    return a < b ? a : b;
}

static inline gfx3d_fixed_t max_fixed(gfx3d_fixed_t a, gfx3d_fixed_t b)
{
    return a > b ? a : b;
}

void gfx3d_draw_triangle(gfx3d_target *target, gfx3d_vertex v0, gfx3d_vertex v1, gfx3d_vertex v2,
                         uint32_t *culled)
{
    gfx3d_wide_t area;
    int32_t min_x;
    int32_t max_x;
    int32_t min_y;
    int32_t max_y;
    int32_t y;
    uint32_t r0;
    uint32_t g0;
    uint32_t b0;
    uint32_t r1;
    uint32_t g1;
    uint32_t b1;
    uint32_t r2;
    uint32_t g2;
    uint32_t b2;

    if (target == NULL || target->pixels == NULL || target->depth == NULL) {
        return;
    }
    if (target->width == 0 || target->height == 0) {
        return;
    }

    /*
     * The signed area is twice the triangle area in Q32.32 units. A positive
     * area means the vertices are in counter-clockwise order in this
     * coordinate system (x to the right, y to the bottom, the same
     * convention as the framebuffer rows). A negative or zero area is a
     * back face or a degenerate triangle and is culled: it cannot cover any
     * pixel center with a stable inside test.
     */
    area = edge_fn(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
    if (area <= 0) {
        if (culled != NULL) {
            (*culled)++;
        }
        return;
    }

    {
        gfx3d_fixed_t min_fx = min_fixed(v0.x, min_fixed(v1.x, v2.x));
        gfx3d_fixed_t max_fx = max_fixed(v0.x, max_fixed(v1.x, v2.x));
        gfx3d_fixed_t min_fy = min_fixed(v0.y, min_fixed(v1.y, v2.y));
        gfx3d_fixed_t max_fy = max_fixed(v0.y, max_fixed(v1.y, v2.y));

        min_x = fixed_floor_to_int(min_fx);
        max_x = fixed_ceil_to_int(max_fx);
        min_y = fixed_floor_to_int(min_fy);
        max_y = fixed_ceil_to_int(max_fy);
    }

    if (min_x < 0) {
        min_x = 0;
    }
    if (min_y < 0) {
        min_y = 0;
    }
    if (max_x >= (int32_t)target->width) {
        max_x = (int32_t)target->width - 1;
    }
    if (max_y >= (int32_t)target->height) {
        max_y = (int32_t)target->height - 1;
    }
    if (min_x > max_x || min_y > max_y) {
        return;
    }

    r0 = gfx3d_rgb565_r(v0.color);
    g0 = gfx3d_rgb565_g(v0.color);
    b0 = gfx3d_rgb565_b(v0.color);
    r1 = gfx3d_rgb565_r(v1.color);
    g1 = gfx3d_rgb565_g(v1.color);
    b1 = gfx3d_rgb565_b(v1.color);
    r2 = gfx3d_rgb565_r(v2.color);
    g2 = gfx3d_rgb565_g(v2.color);
    b2 = gfx3d_rgb565_b(v2.color);

    for (y = min_y; y <= max_y; y++) {
        int32_t x;
        gfx3d_fixed_t py = ((gfx3d_fixed_t)y << 16) + GFX3D_HALF;
        gfx3d_pixel_t *row_px = target->pixels + (size_t)y * target->stride_pixels;
        int32_t *row_z = target->depth + (size_t)y * target->stride_pixels;

        for (x = min_x; x <= max_x; x++) {
            gfx3d_fixed_t px = ((gfx3d_fixed_t)x << 16) + GFX3D_HALF;
            gfx3d_wide_t w0;
            gfx3d_wide_t w1;
            gfx3d_wide_t w2;
            int32_t z;

            /*
             * Barycentric weights are the edge functions of the opposite
             * edges. The winding is counter-clockwise for a front face, so
             * a point inside the triangle has all three weights >= 0. We
             * include the edge (>= 0) so adjacent triangles that share an
             * edge cover it exactly once when their shared vertices have the
             * same coordinates; the depth test breaks ties in draw order,
             * which is the stable rule for the shared edge.
             */
            w0 = edge_fn(v1.x, v1.y, v2.x, v2.y, px, py);
            w1 = edge_fn(v2.x, v2.y, v0.x, v0.y, px, py);
            w2 = edge_fn(v0.x, v0.y, v1.x, v1.y, px, py);

            if (w0 < 0 || w1 < 0 || w2 < 0) {
                continue;
            }

            /*
             * Depth is interpolated in Q16.16: z = (w0*z0 + w1*z1 + w2*z2)
             * / area. The weights sum to area, so the result stays in the
             * range of the input depths. The division is integer with
             * truncation toward zero; because area > 0 and the numerator is
             * a sum of signed products, truncation is the same as floor for
             * the non-negative numerator produced by inside points.
             */
            z = (int32_t)bary(w0, w1, w2, v0.z, v1.z, v2.z, area);

            if (z >= row_z[x]) {
                continue;
            }

            {
                uint32_t r = (uint32_t)bary(w0, w1, w2, r0, r1, r2, area);
                uint32_t g = (uint32_t)bary(w0, w1, w2, g0, g1, g2, area);
                uint32_t b = (uint32_t)bary(w0, w1, w2, b0, b1, b2, area);

                row_px[x] = (gfx3d_pixel_t)((r << 11) | (g << 5) | b);
            }
            row_z[x] = z;
        }
    }
}

typedef struct clip_vert {
    gfx3d_vec4 p;
    gfx3d_pixel_t color;
} clip_vert;

static gfx3d_fixed_t lerp_fixed(gfx3d_fixed_t a, gfx3d_fixed_t b, gfx3d_fixed_t t)
{
    /* a + t * (b - a), all Q16.16, rounded to nearest. */
    return (gfx3d_fixed_t)(a + gfx3d_fixed_mul(t, (gfx3d_fixed_t)(b - a)));
}

static clip_vert clip_lerp(clip_vert a, clip_vert b, gfx3d_fixed_t t)
{
    clip_vert out;
    int32_t ar = (int32_t)gfx3d_rgb565_r(a.color);
    int32_t ag = (int32_t)gfx3d_rgb565_g(a.color);
    int32_t ab = (int32_t)gfx3d_rgb565_b(a.color);
    int32_t br = (int32_t)gfx3d_rgb565_r(b.color);
    int32_t bg = (int32_t)gfx3d_rgb565_g(b.color);
    int32_t bb = (int32_t)gfx3d_rgb565_b(b.color);
    int32_t rr = ar + (int32_t)(((gfx3d_wide_t)t * (gfx3d_wide_t)(br - ar) + GFX3D_HALF) >> 16);
    int32_t rg = ag + (int32_t)(((gfx3d_wide_t)t * (gfx3d_wide_t)(bg - ag) + GFX3D_HALF) >> 16);
    int32_t rb = ab + (int32_t)(((gfx3d_wide_t)t * (gfx3d_wide_t)(bb - ab) + GFX3D_HALF) >> 16);

    if (rr < 0) {
        rr = 0;
    }
    if (rg < 0) {
        rg = 0;
    }
    if (rb < 0) {
        rb = 0;
    }
    if (rr > 31) {
        rr = 31;
    }
    if (rg > 63) {
        rg = 63;
    }
    if (rb > 31) {
        rb = 31;
    }

    out.p.x = lerp_fixed(a.p.x, b.p.x, t);
    out.p.y = lerp_fixed(a.p.y, b.p.y, t);
    out.p.z = lerp_fixed(a.p.z, b.p.z, t);
    out.p.w = lerp_fixed(a.p.w, b.p.w, t);
    out.color = (gfx3d_pixel_t)(((uint32_t)rr << 11) | ((uint32_t)rg << 5) | (uint32_t)rb);
    return out;
}

static gfx3d_vertex project_vertex(clip_vert v, gfx3d_fixed_t vx, gfx3d_fixed_t vy,
                                   gfx3d_fixed_t vw, gfx3d_fixed_t vh)
{
    gfx3d_vertex out;
    gfx3d_fixed_t ndc_x = gfx3d_fixed_div(v.p.x, v.p.w, NULL);
    gfx3d_fixed_t ndc_y = gfx3d_fixed_div(v.p.y, v.p.w, NULL);
    gfx3d_fixed_t ndc_z = gfx3d_fixed_div(v.p.z, v.p.w, NULL);

    /*
     * Viewport transform: ndc [-1, 1] maps to [vx, vx+vw] and [vy, vy+vh].
     * The y axis is flipped so that ndc +1, which is up in clip space, maps
     * to the top row of the framebuffer. The arithmetic stays in Q16.16.
     */
    out.x = (gfx3d_fixed_t)(vx + gfx3d_fixed_mul(gfx3d_fixed_mul((gfx3d_fixed_t)(ndc_x + GFX3D_ONE),
                                                                 (gfx3d_fixed_t)(GFX3D_ONE / 2)),
                                                 vw));
    out.y = (gfx3d_fixed_t)(vy + gfx3d_fixed_mul(gfx3d_fixed_mul((gfx3d_fixed_t)(GFX3D_ONE - ndc_y),
                                                                 (gfx3d_fixed_t)(GFX3D_ONE / 2)),
                                                 vh));
    out.z = ndc_z;
    out.color = v.color;
    return out;
}

uint32_t gfx3d_draw_triangle_clip(gfx3d_target *target, gfx3d_vec4 c0, gfx3d_pixel_t color0,
                                  gfx3d_vec4 c1, gfx3d_pixel_t color1, gfx3d_vec4 c2,
                                  gfx3d_pixel_t color2, gfx3d_fixed_t viewport_x,
                                  gfx3d_fixed_t viewport_y, gfx3d_fixed_t viewport_w,
                                  gfx3d_fixed_t viewport_h, uint32_t *culled)
{
    clip_vert in[3];
    clip_vert out[4];
    uint32_t in_count = 3;
    uint32_t out_count = 0;
    uint32_t i;
    uint32_t drawn = 0;

    in[0].p = c0;
    in[0].color = color0;
    in[1].p = c1;
    in[1].color = color1;
    in[2].p = c2;
    in[2].color = color2;

    /*
     * Sutherland-Hodgman against the near plane only. The plane is the same
     * boundary gfx3d_clip_near uses: w > GFX3D_CLIP_EPSILON. Clipping before
     * the perspective divide keeps the divide safe and produces a triangle
     * that lies entirely on the visible side of the camera.
     */
    for (i = 0; i < in_count; i++) {
        clip_vert cur = in[i];
        clip_vert prev = in[(i + in_count - 1) % in_count];
        bool cur_in = gfx3d_clip_near(cur.p);
        bool prev_in = gfx3d_clip_near(prev.p);

        if (cur_in) {
            if (!prev_in) {
                gfx3d_fixed_t denom = (gfx3d_fixed_t)(cur.p.w - prev.p.w);
                gfx3d_fixed_t t =
                    gfx3d_fixed_div((gfx3d_fixed_t)(GFX3D_CLIP_EPSILON - prev.p.w), denom, NULL);
                if (out_count < 4) {
                    out[out_count++] = clip_lerp(prev, cur, t);
                }
            }
            if (out_count < 4) {
                out[out_count++] = cur;
            }
        } else if (prev_in) {
            gfx3d_fixed_t denom = (gfx3d_fixed_t)(prev.p.w - cur.p.w);
            gfx3d_fixed_t t =
                gfx3d_fixed_div((gfx3d_fixed_t)(GFX3D_CLIP_EPSILON - cur.p.w), denom, NULL);
            if (out_count < 4) {
                out[out_count++] = clip_lerp(cur, prev, t);
            }
        }
    }

    if (out_count < 3) {
        return 0;
    }

    {
        gfx3d_vertex v0 = project_vertex(out[0], viewport_x, viewport_y, viewport_w, viewport_h);
        gfx3d_vertex v1 = project_vertex(out[1], viewport_x, viewport_y, viewport_w, viewport_h);
        gfx3d_vertex v2 = project_vertex(out[2], viewport_x, viewport_y, viewport_w, viewport_h);

        gfx3d_draw_triangle(target, v0, v1, v2, culled);
        drawn = 1;
        if (out_count == 4) {
            gfx3d_vertex v3 =
                project_vertex(out[3], viewport_x, viewport_y, viewport_w, viewport_h);
            gfx3d_draw_triangle(target, v0, v2, v3, culled);
            drawn = 2;
        }
    }

    return drawn;
}

/* Round-half-up multiply for perspective attribute scaling. */
static inline gfx3d_fixed_t persp_mul(gfx3d_fixed_t a, gfx3d_fixed_t b)
{
    gfx3d_wide_t product = (gfx3d_wide_t)a * (gfx3d_wide_t)b;

    product += GFX3D_HALF;
    return (gfx3d_fixed_t)(product >> 16);
}

static gfx3d_pixel_t sample_texture(const gfx3d_texture *tex, gfx3d_fixed_t u, gfx3d_fixed_t v)
{
    int32_t iw;
    int32_t ih;
    int32_t tx;
    int32_t ty;

    if (tex == NULL || tex->pixels == NULL || tex->width == 0 || tex->height == 0) {
        return 0;
    }

    iw = (int32_t)tex->width;
    ih = (int32_t)tex->height;
    tx = (int32_t)(((gfx3d_wide_t)u * iw) >> 16);
    ty = (int32_t)(((gfx3d_wide_t)v * ih) >> 16);

    if (tex->wrap == GFX3D_WRAP_CLAMP) {
        if (tx < 0) {
            tx = 0;
        }
        if (tx >= iw) {
            tx = iw - 1;
        }
        if (ty < 0) {
            ty = 0;
        }
        if (ty >= ih) {
            ty = ih - 1;
        }
    } else {
        tx %= iw;
        ty %= ih;
        if (tx < 0) {
            tx += iw;
        }
        if (ty < 0) {
            ty += ih;
        }
    }

    return tex->pixels[(size_t)ty * tex->width + (size_t)tx];
}

void gfx3d_draw_triangle_textured(gfx3d_target *target, const gfx3d_texture *tex, gfx3d_vertex v0,
                                  gfx3d_vertex v1, gfx3d_vertex v2, uint32_t *culled)
{
    gfx3d_wide_t area;
    int32_t min_x;
    int32_t max_x;
    int32_t min_y;
    int32_t max_y;
    int32_t y;

    if (target == NULL || target->pixels == NULL || target->depth == NULL || tex == NULL ||
        tex->pixels == NULL || tex->width == 0 || tex->height == 0) {
        return;
    }
    if (target->width == 0 || target->height == 0) {
        return;
    }

    area = edge_fn(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
    if (area <= 0) {
        if (culled != NULL) {
            (*culled)++;
        }
        return;
    }

    {
        gfx3d_fixed_t min_fx = min_fixed(v0.x, min_fixed(v1.x, v2.x));
        gfx3d_fixed_t max_fx = max_fixed(v0.x, max_fixed(v1.x, v2.x));
        gfx3d_fixed_t min_fy = min_fixed(v0.y, min_fixed(v1.y, v2.y));
        gfx3d_fixed_t max_fy = max_fixed(v0.y, max_fixed(v1.y, v2.y));

        min_x = fixed_floor_to_int(min_fx);
        max_x = fixed_ceil_to_int(max_fx);
        min_y = fixed_floor_to_int(min_fy);
        max_y = fixed_ceil_to_int(max_fy);
    }

    if (min_x < 0) {
        min_x = 0;
    }
    if (min_y < 0) {
        min_y = 0;
    }
    if (max_x >= (int32_t)target->width) {
        max_x = (int32_t)target->width - 1;
    }
    if (max_y >= (int32_t)target->height) {
        max_y = (int32_t)target->height - 1;
    }
    if (min_x > max_x || min_y > max_y) {
        return;
    }

    for (y = min_y; y <= max_y; y++) {
        int32_t x;
        gfx3d_fixed_t py = ((gfx3d_fixed_t)y << 16) + GFX3D_HALF;
        gfx3d_pixel_t *row_px = target->pixels + (size_t)y * target->stride_pixels;
        int32_t *row_z = target->depth + (size_t)y * target->stride_pixels;

        for (x = min_x; x <= max_x; x++) {
            gfx3d_fixed_t px = ((gfx3d_fixed_t)x << 16) + GFX3D_HALF;
            gfx3d_wide_t w0;
            gfx3d_wide_t w1;
            gfx3d_wide_t w2;
            int32_t z;
            gfx3d_wide_t inv_w;
            gfx3d_fixed_t u;
            gfx3d_fixed_t v;

            w0 = edge_fn(v1.x, v1.y, v2.x, v2.y, px, py);
            w1 = edge_fn(v2.x, v2.y, v0.x, v0.y, px, py);
            w2 = edge_fn(v0.x, v0.y, v1.x, v1.y, px, py);

            if (w0 < 0 || w1 < 0 || w2 < 0) {
                continue;
            }

            z = (int32_t)bary(w0, w1, w2, v0.z, v1.z, v2.z, area);
            if (z >= row_z[x]) {
                continue;
            }

            inv_w = bary(w0, w1, w2, v0.inv_w, v1.inv_w, v2.inv_w, area);
            if (inv_w <= 0) {
                inv_w = 1;
            }

            {
                gfx3d_wide_t uow = bary(w0, w1, w2, persp_mul(v0.u, v0.inv_w),
                                        persp_mul(v1.u, v1.inv_w), persp_mul(v2.u, v2.inv_w), area);
                gfx3d_wide_t vow = bary(w0, w1, w2, persp_mul(v0.v, v0.inv_w),
                                        persp_mul(v1.v, v1.inv_w), persp_mul(v2.v, v2.inv_w), area);

                /* Recover u,v from (u/w)/(1/w). Both are Q16.16, result Q16.16. */
                u = (gfx3d_fixed_t)(((gfx3d_wide_t)uow * GFX3D_ONE) / inv_w);
                v = (gfx3d_fixed_t)(((gfx3d_wide_t)vow * GFX3D_ONE) / inv_w);
            }

            row_px[x] = sample_texture(tex, u, v);
            row_z[x] = z;
        }
    }
}

typedef struct clip_vert_tex {
    gfx3d_vec4 p;
    gfx3d_fixed_t uow;   /* u / w, Q16.16 */
    gfx3d_fixed_t vow;   /* v / w, Q16.16 */
    gfx3d_fixed_t inv_w; /* 1 / w, Q16.16 */
    gfx3d_pixel_t color;
} clip_vert_tex;

static clip_vert_tex clip_lerp_tex(clip_vert_tex a, clip_vert_tex b, gfx3d_fixed_t t)
{
    clip_vert_tex out;
    int32_t ar = (int32_t)gfx3d_rgb565_r(a.color);
    int32_t ag = (int32_t)gfx3d_rgb565_g(a.color);
    int32_t ab = (int32_t)gfx3d_rgb565_b(a.color);
    int32_t br = (int32_t)gfx3d_rgb565_r(b.color);
    int32_t bg = (int32_t)gfx3d_rgb565_g(b.color);
    int32_t bb = (int32_t)gfx3d_rgb565_b(b.color);
    int32_t rr = ar + (int32_t)(((gfx3d_wide_t)t * (gfx3d_wide_t)(br - ar) + GFX3D_HALF) >> 16);
    int32_t rg = ag + (int32_t)(((gfx3d_wide_t)t * (gfx3d_wide_t)(bg - ag) + GFX3D_HALF) >> 16);
    int32_t rb = ab + (int32_t)(((gfx3d_wide_t)t * (gfx3d_wide_t)(bb - ab) + GFX3D_HALF) >> 16);

    if (rr < 0) {
        rr = 0;
    }
    if (rg < 0) {
        rg = 0;
    }
    if (rb < 0) {
        rb = 0;
    }
    if (rr > 31) {
        rr = 31;
    }
    if (rg > 63) {
        rg = 63;
    }
    if (rb > 31) {
        rb = 31;
    }

    out.p.x = lerp_fixed(a.p.x, b.p.x, t);
    out.p.y = lerp_fixed(a.p.y, b.p.y, t);
    out.p.z = lerp_fixed(a.p.z, b.p.z, t);
    out.p.w = lerp_fixed(a.p.w, b.p.w, t);
    /* 1/w, u/w, v/w are linear in clip space and must be interpolated as a
     * group so perspective-correct coordinates survive clipping. */
    out.uow = lerp_fixed(a.uow, b.uow, t);
    out.vow = lerp_fixed(a.vow, b.vow, t);
    out.inv_w = lerp_fixed(a.inv_w, b.inv_w, t);
    out.color = (gfx3d_pixel_t)(((uint32_t)rr << 11) | ((uint32_t)rg << 5) | (uint32_t)rb);
    return out;
}

static gfx3d_vertex project_vertex_tex(clip_vert_tex vtx, gfx3d_fixed_t vx, gfx3d_fixed_t vy,
                                       gfx3d_fixed_t vw, gfx3d_fixed_t vh)
{
    gfx3d_vertex out;
    gfx3d_fixed_t ndc_x = gfx3d_fixed_div(vtx.p.x, vtx.p.w, NULL);
    gfx3d_fixed_t ndc_y = gfx3d_fixed_div(vtx.p.y, vtx.p.w, NULL);
    gfx3d_fixed_t ndc_z = gfx3d_fixed_div(vtx.p.z, vtx.p.w, NULL);
    gfx3d_fixed_t inv_w = vtx.inv_w;

    out.x = (gfx3d_fixed_t)(vx + gfx3d_fixed_mul(gfx3d_fixed_mul((gfx3d_fixed_t)(ndc_x + GFX3D_ONE),
                                                                 (gfx3d_fixed_t)(GFX3D_ONE / 2)),
                                                 vw));
    out.y = (gfx3d_fixed_t)(vy + gfx3d_fixed_mul(gfx3d_fixed_mul((gfx3d_fixed_t)(GFX3D_ONE - ndc_y),
                                                                 (gfx3d_fixed_t)(GFX3D_ONE / 2)),
                                                 vh));
    out.z = ndc_z;
    out.color = vtx.color;
    if (inv_w <= 0) {
        inv_w = gfx3d_fixed_div(GFX3D_ONE, vtx.p.w, NULL);
        if (inv_w <= 0) {
            inv_w = 1;
        }
    }
    out.inv_w = inv_w;
    out.u = (gfx3d_fixed_t)(((gfx3d_wide_t)vtx.uow * GFX3D_ONE) / inv_w);
    out.v = (gfx3d_fixed_t)(((gfx3d_wide_t)vtx.vow * GFX3D_ONE) / inv_w);
    return out;
}

uint32_t gfx3d_draw_triangle_textured_clip(gfx3d_target *target, const gfx3d_texture *tex,
                                           gfx3d_vec4 c0, gfx3d_fixed_t u0, gfx3d_fixed_t v0,
                                           gfx3d_pixel_t color0, gfx3d_vec4 c1, gfx3d_fixed_t u1,
                                           gfx3d_fixed_t v1, gfx3d_pixel_t color1, gfx3d_vec4 c2,
                                           gfx3d_fixed_t u2, gfx3d_fixed_t v2, gfx3d_pixel_t color2,
                                           gfx3d_fixed_t viewport_x, gfx3d_fixed_t viewport_y,
                                           gfx3d_fixed_t viewport_w, gfx3d_fixed_t viewport_h,
                                           uint32_t *culled)
{
    clip_vert_tex in[3];
    clip_vert_tex out[4];
    uint32_t in_count = 3;
    uint32_t out_count = 0;
    uint32_t i;
    uint32_t drawn = 0;

    in[0].p = c0;
    in[0].inv_w = gfx3d_fixed_div(GFX3D_ONE, c0.w, NULL);
    in[0].uow = persp_mul(u0, in[0].inv_w);
    in[0].vow = persp_mul(v0, in[0].inv_w);
    in[0].color = color0;
    in[1].p = c1;
    in[1].inv_w = gfx3d_fixed_div(GFX3D_ONE, c1.w, NULL);
    in[1].uow = persp_mul(u1, in[1].inv_w);
    in[1].vow = persp_mul(v1, in[1].inv_w);
    in[1].color = color1;
    in[2].p = c2;
    in[2].inv_w = gfx3d_fixed_div(GFX3D_ONE, c2.w, NULL);
    in[2].uow = persp_mul(u2, in[2].inv_w);
    in[2].vow = persp_mul(v2, in[2].inv_w);
    in[2].color = color2;

    for (i = 0; i < in_count; i++) {
        clip_vert_tex cur = in[i];
        clip_vert_tex prev = in[(i + in_count - 1) % in_count];
        bool cur_in = gfx3d_clip_near(cur.p);
        bool prev_in = gfx3d_clip_near(prev.p);

        if (cur_in) {
            if (!prev_in) {
                gfx3d_fixed_t denom = (gfx3d_fixed_t)(cur.p.w - prev.p.w);
                gfx3d_fixed_t t = gfx3d_fixed_div((GFX3D_CLIP_EPSILON - prev.p.w), denom, NULL);
                if (out_count < 4) {
                    out[out_count++] = clip_lerp_tex(prev, cur, t);
                }
            }
            if (out_count < 4) {
                out[out_count++] = cur;
            }
        } else if (prev_in) {
            gfx3d_fixed_t denom = (gfx3d_fixed_t)(prev.p.w - cur.p.w);
            gfx3d_fixed_t t = gfx3d_fixed_div((GFX3D_CLIP_EPSILON - cur.p.w), denom, NULL);
            if (out_count < 4) {
                out[out_count++] = clip_lerp_tex(cur, prev, t);
            }
        }
    }

    if (out_count < 3) {
        return 0;
    }

    {
        gfx3d_vertex vtx0 =
            project_vertex_tex(out[0], viewport_x, viewport_y, viewport_w, viewport_h);
        gfx3d_vertex vtx1 =
            project_vertex_tex(out[1], viewport_x, viewport_y, viewport_w, viewport_h);
        gfx3d_vertex vtx2 =
            project_vertex_tex(out[2], viewport_x, viewport_y, viewport_w, viewport_h);

        gfx3d_draw_triangle_textured(target, tex, vtx0, vtx1, vtx2, culled);
        drawn = 1;
        if (out_count == 4) {
            gfx3d_vertex vtx3 =
                project_vertex_tex(out[3], viewport_x, viewport_y, viewport_w, viewport_h);
            gfx3d_draw_triangle_textured(target, tex, vtx0, vtx2, vtx3, culled);
            drawn = 2;
        }
    }

    return drawn;
}
