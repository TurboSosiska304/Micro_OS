/*
 * Micro OS — software rasterizer for the G3 lane (plan-gpu.md).
 *
 * The rasterizer draws into a caller-owned RGB565 buffer with a depth
 * buffer. Every number on the hot path is an integer: screen coordinates
 * are Q16.16 fixed-point, edge functions are evaluated as 64-bit integer
 * cross products, and the depth test is a signed integer comparison. No
 * formula uses a floating-point type and no formula calls libm, so the
 * same scene produces the same pixels on the host, in QEMU and on a board
 * that has no floating-point unit.
 */
#ifndef MICRO_OS_GFX3D_RASTER_H
#define MICRO_OS_GFX3D_RASTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gfx3d/vec.h"

/*
 * RGB565 pixel: bits 15..11 red, 10..5 green, 4..0 blue. This is the
 * format of the framebuffer contract in kernel/fb_ops.h, so a frame drawn
 * here can be presented without conversion.
 */
typedef uint16_t gfx3d_pixel_t;

/*
 * A screen-space vertex.
 *
 * x and y are screen coordinates in Q16.16, where the integer part names
 * a pixel column or row and the fraction places the sample inside it.
 * Q16.16 is used instead of an integer sub-pixel format because the rest
 * of the gfx3d island already speaks Q16.16: projection and viewport math
 * produce it naturally, and the edge function can consume the raw fixed
 * values as 64-bit integers without a format conversion.
 *
 * z is depth in Q16.16 with the rule "smaller is closer". The depth buffer
 * stores the same representation, so the depth test is a single signed
 * comparison with no conversion and no floating-point range surprise.
 *
 * color is the vertex color in RGB565. Flat shading passes the same color
 * on every vertex; Gouraud shading passes different colors and the
 * rasterizer interpolates the red, green and blue channels by barycentric
 * weight in integer arithmetic.
 *
 * u and v are texture coordinates in Q16.16. inv_w is the perspective
 * denominator 1/w in Q16.16, carried so the textured rasterizer can
 * interpolate 1/w, u/w and v/w in screen space and recover perspective-
 * correct coordinates per pixel. The flat/Gouraud path does not read these
 * fields.
 */
typedef struct gfx3d_vertex {
    gfx3d_fixed_t x;
    gfx3d_fixed_t y;
    gfx3d_fixed_t z;
    gfx3d_pixel_t color;
    gfx3d_fixed_t u;
    gfx3d_fixed_t v;
    gfx3d_fixed_t inv_w;
} gfx3d_vertex;

/* Texture wrap mode: how u/v outside [0, 1) are mapped to a texel. */
typedef enum gfx3d_wrap { GFX3D_WRAP_REPEAT = 0, GFX3D_WRAP_CLAMP = 1 } gfx3d_wrap;

/*
 * An RGB565 texture. pixels is a row-major array of width * height pixels,
 * indexed as y * width + x. width and height must be greater than zero for
 * sampling; a zero-dimension texture is never read.
 */
typedef struct gfx3d_texture {
    const gfx3d_pixel_t *pixels;
    uint32_t width;
    uint32_t height;
    gfx3d_wrap wrap;
} gfx3d_texture;

/*
 * A render target: an RGB565 color buffer and a depth buffer of the same
 * width x height.
 *
 * stride_pixels is the distance, in pixels, from the start of one row to
 * the start of the next. It may be larger than width when the target is a
 * sub-rectangle of a larger framebuffer.
 *
 * depth is an array of width*height (indexed as y*stride_pixels + x) Q16.16
 * values. int32_t is chosen over uint32_t because depth comes from the
 * fixed-point transform pipeline as a signed Q16.16 value; keeping the
 * same signed representation means the near-plane clip, the depth write
 * and the depth test all agree on ordering without a bias conversion. The
 * clear value is INT32_MAX, which is farther than any representable
 * Q16.16 depth a visible point produces.
 */
typedef struct gfx3d_target {
    gfx3d_pixel_t *pixels;
    int32_t *depth;
    uint32_t width;
    uint32_t height;
    uint32_t stride_pixels;
} gfx3d_target;

/* Return a pixel in RGB565 from 8-bit red, green and blue channels. */
static inline gfx3d_pixel_t gfx3d_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (gfx3d_pixel_t)(((uint16_t)(r >> 3) << 11) | ((uint16_t)(g >> 2) << 5) |
                           (uint16_t)(b >> 3));
}

/* Extract the 5-bit red channel from an RGB565 pixel. */
static inline uint32_t gfx3d_rgb565_r(gfx3d_pixel_t p)
{
    return (uint32_t)((p >> 11) & 0x1Fu);
}

/* Extract the 6-bit green channel from an RGB565 pixel. */
static inline uint32_t gfx3d_rgb565_g(gfx3d_pixel_t p)
{
    return (uint32_t)((p >> 5) & 0x3Fu);
}

/* Extract the 5-bit blue channel from an RGB565 pixel. */
static inline uint32_t gfx3d_rgb565_b(gfx3d_pixel_t p)
{
    return (uint32_t)(p & 0x1Fu);
}

/* Fill every color pixel with pixel. */
void gfx3d_target_clear(gfx3d_target *target, gfx3d_pixel_t pixel);

/* Fill every depth sample with the farthest representable value. */
void gfx3d_target_clear_depth(gfx3d_target *target);

/*
 * Rasterize a triangle into the target.
 *
 * The vertices are in screen space. The triangle is filled by edge
 * functions evaluated at pixel centers: a pixel whose center is inside or
 * on every edge of the triangle is drawn. Edge functions are 64-bit
 * integer cross products of Q16.16 coordinates, so the inside test has no
 * rounding error from floating-point arithmetic.
 *
 * Back-face culling discards a triangle whose signed screen area is <= 0
 * in the edge-function orientation used by the rasterizer. The counter at
 * *culled, when not NULL, is incremented for every triangle discarded by
 * this rule; it is not incremented for triangles rejected by other tests.
 *
 * The depth test writes a pixel only when its interpolated depth is less
 * than the depth already in the buffer ("smaller is closer"). The color
 * is interpolated by barycentric weights over the three vertex colors,
 * which produces Gouraud shading when the vertices carry different colors
 * and flat shading when they carry the same color.
 *
 * Pixels outside the target bounds are never written.
 */
void gfx3d_draw_triangle(gfx3d_target *target, gfx3d_vertex v0, gfx3d_vertex v1, gfx3d_vertex v2,
                         uint32_t *culled);

/*
 * Clip a clip-space triangle against the near plane and rasterize the
 * result.
 *
 * The input vertices are homogeneous clip-space points (x, y, z, w) with a
 * color. The near plane is w > GFX3D_CLIP_EPSILON, the same test clip.h
 * provides; this function uses gfx3d_clip_near so the clip stage and the
 * rasterizer agree on the boundary.
 *
 * A triangle entirely behind the near plane produces no pixels. A triangle
 * that crosses the near plane is split into one or two triangles with
 * attributes interpolated along the clipped edge in integer arithmetic.
 * The surviving vertices are projected by the perspective divide, mapped
 * to screen coordinates through viewport (viewport_x/y in pixels, Q16.16,
 * and viewport_w/h in pixels, Q16.16), and drawn with gfx3d_draw_triangle.
 *
 * Returns the number of triangles actually rasterized after clipping: 0,
 * 1 or 2. Back-face culling is applied by gfx3d_draw_triangle to each
 * resulting triangle.
 */
uint32_t gfx3d_draw_triangle_clip(gfx3d_target *target, gfx3d_vec4 c0, gfx3d_pixel_t color0,
                                  gfx3d_vec4 c1, gfx3d_pixel_t color1, gfx3d_vec4 c2,
                                  gfx3d_pixel_t color2, gfx3d_fixed_t viewport_x,
                                  gfx3d_fixed_t viewport_y, gfx3d_fixed_t viewport_w,
                                  gfx3d_fixed_t viewport_h, uint32_t *culled);

/*
 * Rasterize a textured triangle with perspective-correct interpolation.
 *
 * The vertex u, v (Q16.16) and inv_w (1/w, Q16.16) are interpolated as
 * 1/w, u/w and v/w in screen space by barycentric weight, and u, v are
 * recovered per pixel by dividing by the interpolated 1/w. This keeps
 * texture coordinates correct under perspective; affine interpolation of u,v
 * would slide the texture across a surface that recedes from the camera.
 *
 * The depth test, back-face culling and bounds rule are identical to
 * gfx3d_draw_triangle. The vertex color is ignored; the color comes from
 * the texture sample.
 */
void gfx3d_draw_triangle_textured(gfx3d_target *target, const gfx3d_texture *tex, gfx3d_vertex v0,
                                  gfx3d_vertex v1, gfx3d_vertex v2, uint32_t *culled);

/*
 * Clip a textured clip-space triangle against the near plane and rasterize
 * the result. u, v and inv_w are interpolated along clipped edges and the
 * surviving vertices are drawn with gfx3d_draw_triangle_textured.
 *
 * Returns the number of triangles rasterized after clipping: 0, 1 or 2.
 */
uint32_t gfx3d_draw_triangle_textured_clip(gfx3d_target *target, const gfx3d_texture *tex,
                                           gfx3d_vec4 c0, gfx3d_fixed_t u0, gfx3d_fixed_t v0,
                                           gfx3d_pixel_t color0, gfx3d_vec4 c1, gfx3d_fixed_t u1,
                                           gfx3d_fixed_t v1, gfx3d_pixel_t color1, gfx3d_vec4 c2,
                                           gfx3d_fixed_t u2, gfx3d_fixed_t v2, gfx3d_pixel_t color2,
                                           gfx3d_fixed_t viewport_x, gfx3d_fixed_t viewport_y,
                                           gfx3d_fixed_t viewport_w, gfx3d_fixed_t viewport_h,
                                           uint32_t *culled);

#endif /* MICRO_OS_GFX3D_RASTER_H */
