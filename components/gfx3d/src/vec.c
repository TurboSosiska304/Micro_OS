/*
 * Micro OS — 3D fixed-point vectors.
 *
 * The arithmetic is integer and the rounding is to nearest: a product is a
 * Q32.32 intermediate rounded back to Q16.16, so the result matches the hand
 * numbers in tests/corpus/gfx3d/math.txt within the ±1 LSB tolerance the
 * gate declares.
 */
#include "gfx3d/vec.h"

#include <stddef.h>

gfx3d_fixed_t gfx3d_fixed_sqrt(gfx3d_wide_t value)
{
    uint64_t n;
    uint64_t bit;
    uint64_t result;

    if (value <= 0) {
        return 0;
    }

    n = (uint64_t)value;

    /*
     * Bit-by-bit integer square root. The bit starts at the highest power of
     * four not above n and walks down by two bits per step; keeping a bit is
     * cheap and the loop runs at most 32 times for a 64-bit input. The input
     * is Q32.32 so the result is Q16.16, which is exactly the length of a
     * vector whose components are Q16.16.
     */
    bit = (uint64_t)1 << 62;
    while (bit > n) {
        bit >>= 2;
    }

    result = 0;
    while (bit != 0) {
        if (n >= result + bit) {
            n -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }

    if (result > (uint64_t)INT32_MAX) {
        return INT32_MAX;
    }

    return (gfx3d_fixed_t)result;
}

static gfx3d_fixed_t dot3_q16(gfx3d_fixed_t ax, gfx3d_fixed_t ay, gfx3d_fixed_t az,
                              gfx3d_fixed_t bx, gfx3d_fixed_t by, gfx3d_fixed_t bz)
{
    gfx3d_wide_t sum = (gfx3d_wide_t)ax * (gfx3d_wide_t)bx + (gfx3d_wide_t)ay * (gfx3d_wide_t)by +
                       (gfx3d_wide_t)az * (gfx3d_wide_t)bz;

    if (sum >= 0) {
        sum += GFX3D_HALF;
    } else {
        sum -= GFX3D_HALF;
    }

    return (gfx3d_fixed_t)(sum >> 16);
}

gfx3d_fixed_t gfx3d_vec3_dot(gfx3d_vec3 a, gfx3d_vec3 b)
{
    return dot3_q16(a.x, a.y, a.z, b.x, b.y, b.z);
}

gfx3d_vec3 gfx3d_vec3_cross(gfx3d_vec3 a, gfx3d_vec3 b)
{
    gfx3d_vec3 out;

    out.x = gfx3d_fixed_mul(a.y, b.z) - gfx3d_fixed_mul(a.z, b.y);
    out.y = gfx3d_fixed_mul(a.z, b.x) - gfx3d_fixed_mul(a.x, b.z);
    out.z = gfx3d_fixed_mul(a.x, b.y) - gfx3d_fixed_mul(a.y, b.x);
    return out;
}

gfx3d_fixed_t gfx3d_vec3_length(gfx3d_vec3 v)
{
    gfx3d_wide_t sum = (gfx3d_wide_t)v.x * (gfx3d_wide_t)v.x +
                       (gfx3d_wide_t)v.y * (gfx3d_wide_t)v.y +
                       (gfx3d_wide_t)v.z * (gfx3d_wide_t)v.z;

    return gfx3d_fixed_sqrt(sum);
}

bool gfx3d_vec3_normalize(gfx3d_vec3 v, gfx3d_vec3 *out)
{
    gfx3d_fixed_t len;

    if (out == NULL) {
        return false;
    }

    len = gfx3d_vec3_length(v);
    if (len == 0) {
        *out = gfx3d_vec3_make(0, 0, 0);
        return false;
    }

    out->x = gfx3d_fixed_div(v.x, len, NULL);
    out->y = gfx3d_fixed_div(v.y, len, NULL);
    out->z = gfx3d_fixed_div(v.z, len, NULL);
    return true;
}

gfx3d_fixed_t gfx3d_vec4_dot(gfx3d_vec4 a, gfx3d_vec4 b)
{
    gfx3d_wide_t sum =
        (gfx3d_wide_t)a.x * (gfx3d_wide_t)b.x + (gfx3d_wide_t)a.y * (gfx3d_wide_t)b.y +
        (gfx3d_wide_t)a.z * (gfx3d_wide_t)b.z + (gfx3d_wide_t)a.w * (gfx3d_wide_t)b.w;

    if (sum >= 0) {
        sum += GFX3D_HALF;
    } else {
        sum -= GFX3D_HALF;
    }

    return (gfx3d_fixed_t)(sum >> 16);
}

gfx3d_vec4 gfx3d_vec4_cross(gfx3d_vec4 a, gfx3d_vec4 b)
{
    gfx3d_vec4 out;

    out.x = gfx3d_fixed_mul(a.y, b.z) - gfx3d_fixed_mul(a.z, b.y);
    out.y = gfx3d_fixed_mul(a.z, b.x) - gfx3d_fixed_mul(a.x, b.z);
    out.z = gfx3d_fixed_mul(a.x, b.y) - gfx3d_fixed_mul(a.y, b.x);
    out.w = 0;
    return out;
}

gfx3d_fixed_t gfx3d_vec4_length(gfx3d_vec4 v)
{
    gfx3d_wide_t sum = (gfx3d_wide_t)v.x * (gfx3d_wide_t)v.x +
                       (gfx3d_wide_t)v.y * (gfx3d_wide_t)v.y +
                       (gfx3d_wide_t)v.z * (gfx3d_wide_t)v.z;

    return gfx3d_fixed_sqrt(sum);
}

bool gfx3d_vec4_normalize(gfx3d_vec4 v, gfx3d_vec4 *out)
{
    gfx3d_fixed_t len;

    if (out == NULL) {
        return false;
    }

    len = gfx3d_vec4_length(v);
    if (len == 0) {
        *out = gfx3d_vec4_make(0, 0, 0, 0);
        return false;
    }

    out->x = gfx3d_fixed_div(v.x, len, NULL);
    out->y = gfx3d_fixed_div(v.y, len, NULL);
    out->z = gfx3d_fixed_div(v.z, len, NULL);
    out->w = 0;
    return true;
}
