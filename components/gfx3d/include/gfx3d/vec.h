/*
 * Micro OS — 3D fixed-point vectors.
 *
 * The numbers are Q16.16 in int32_t: one unit is 65536, and the arithmetic
 * of a frame is integer arithmetic, the same on a host, in QEMU and on a
 * board that has no floating-point unit. No formula in this island uses a
 * floating-point type and no formula calls libm (plan-gpu, lane G2).
 */
#ifndef MICRO_OS_GFX3D_VEC_H
#define MICRO_OS_GFX3D_VEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One unit in Q16.16. */
#define GFX3D_ONE ((gfx3d_fixed_t)0x00010000)

/* A half in Q16.16, used when rounding a product back to Q16.16. */
#define GFX3D_HALF ((gfx3d_fixed_t)0x00008000)

/* A fixed-point number: Q16.16, signed, one unit is 65536. */
typedef int32_t gfx3d_fixed_t;

/* A 64-bit intermediate, wide enough for a Q16.16 product before the shift. */
typedef int64_t gfx3d_wide_t;

typedef struct gfx3d_vec3 {
    gfx3d_fixed_t x;
    gfx3d_fixed_t y;
    gfx3d_fixed_t z;
} gfx3d_vec3;

typedef struct gfx3d_vec4 {
    gfx3d_fixed_t x;
    gfx3d_fixed_t y;
    gfx3d_fixed_t z;
    gfx3d_fixed_t w;
} gfx3d_vec4;

/* Convert an integer to Q16.16. */
static inline gfx3d_fixed_t gfx3d_fixed_from_int(int32_t value)
{
    /* A multiply and not a shift: a negative value shifted left is not defined
     * by the language, and the sanitizer of the suite says so. */
    return (gfx3d_fixed_t)((gfx3d_wide_t)value * 65536);
}

/* Convert Q16.16 to an integer by truncating toward zero. */
static inline int32_t gfx3d_fixed_to_int(gfx3d_fixed_t value)
{
    return (int32_t)(value / (gfx3d_fixed_t)GFX3D_ONE);
}

/*
 * Multiply two Q16.16 numbers and return Q16.16.
 *
 * The product of two Q16.16 values is Q32.32 in 64 bits; shifting it right
 * by 16 gives Q16.16 again. We add half a unit before the shift so the
 * answer is the nearest representable value, not the floor: the gate corpus
 * compares against hand-computed numbers with that same rounding.
 */
static inline gfx3d_fixed_t gfx3d_fixed_mul(gfx3d_fixed_t a, gfx3d_fixed_t b)
{
    gfx3d_wide_t product = (gfx3d_wide_t)a * (gfx3d_wide_t)b;

    if (product >= 0) {
        product += GFX3D_HALF;
    } else {
        product -= GFX3D_HALF;
    }

    return (gfx3d_fixed_t)(product >> 16);
}

/*
 * Divide a Q16.16 number by another and return Q16.16.
 *
 * The numerator is widened to Q32.32 before the division so the quotient
 * keeps the fractional bits. Division by zero returns 0 and is reported
 * through the optional ok flag, because a frame must not fault on a bad
 * input.
 */
static inline gfx3d_fixed_t gfx3d_fixed_div(gfx3d_fixed_t a, gfx3d_fixed_t b, bool *ok)
{
    if (b == 0) {
        if (ok != NULL) {
            *ok = false;
        }
        return 0;
    }

    if (ok != NULL) {
        *ok = true;
    }

    {
        gfx3d_wide_t numerator = ((gfx3d_wide_t)a * 65536);
        gfx3d_wide_t quotient;

        /* Round to nearest, away from zero, before truncating the quotient. */
        if ((numerator >= 0) == (b >= 0)) {
            numerator += (gfx3d_wide_t)(b < 0 ? -b : b) / 2;
        } else {
            numerator -= (gfx3d_wide_t)(b < 0 ? -b : b) / 2;
        }

        quotient = numerator / (gfx3d_wide_t)b;
        return (gfx3d_fixed_t)quotient;
    }
}

/*
 * Integer square root of a non-negative Q32.32 value, returned as Q16.16.
 *
 * The input is the kind of value a dot product produces: a sum of Q16.16
 * products, which lives in 64 bits as Q32.32. Its square root is Q16.16, so
 * the answer is the length of a vector without any floating-point type and
 * without libm. The algorithm is the bit-by-bit integer square root: it
 * tries one bit at a time from high to low and keeps the bit when the
 * square stays below the value. A negative input has no real square root and
 * returns 0.
 */
gfx3d_fixed_t gfx3d_fixed_sqrt(gfx3d_wide_t value);

/* --- vec3 ---------------------------------------------------------------- */

static inline gfx3d_vec3 gfx3d_vec3_make(gfx3d_fixed_t x, gfx3d_fixed_t y, gfx3d_fixed_t z)
{
    gfx3d_vec3 v;

    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}

static inline gfx3d_vec3 gfx3d_vec3_add(gfx3d_vec3 a, gfx3d_vec3 b)
{
    return gfx3d_vec3_make((gfx3d_fixed_t)(a.x + b.x), (gfx3d_fixed_t)(a.y + b.y),
                           (gfx3d_fixed_t)(a.z + b.z));
}

static inline gfx3d_vec3 gfx3d_vec3_sub(gfx3d_vec3 a, gfx3d_vec3 b)
{
    return gfx3d_vec3_make((gfx3d_fixed_t)(a.x - b.x), (gfx3d_fixed_t)(a.y - b.y),
                           (gfx3d_fixed_t)(a.z - b.z));
}

/*
 * Dot product of two vec3 values, returned as Q16.16.
 *
 * Each component product is Q32.32; the sum of three of them still fits in
 * 64 bits, and the final shift brings it back to Q16.16 with the same
 * nearest rounding as gfx3d_fixed_mul.
 */
gfx3d_fixed_t gfx3d_vec3_dot(gfx3d_vec3 a, gfx3d_vec3 b);

/* Cross product of two vec3 values, returned as a vec3 in Q16.16. */
gfx3d_vec3 gfx3d_vec3_cross(gfx3d_vec3 a, gfx3d_vec3 b);

/* Length of a vec3 in Q16.16. */
gfx3d_fixed_t gfx3d_vec3_length(gfx3d_vec3 v);

/*
 * Normalize a vec3 into out.
 *
 * Returns false when the vector has zero length, because there is no
 * direction to keep; out is then set to the zero vector so a caller never
 * reads an undefined direction.
 */
bool gfx3d_vec3_normalize(gfx3d_vec3 v, gfx3d_vec3 *out);

/* --- vec4 ---------------------------------------------------------------- */

static inline gfx3d_vec4 gfx3d_vec4_make(gfx3d_fixed_t x, gfx3d_fixed_t y, gfx3d_fixed_t z,
                                         gfx3d_fixed_t w)
{
    gfx3d_vec4 v;

    v.x = x;
    v.y = y;
    v.z = z;
    v.w = w;
    return v;
}

static inline gfx3d_vec4 gfx3d_vec4_add(gfx3d_vec4 a, gfx3d_vec4 b)
{
    return gfx3d_vec4_make((gfx3d_fixed_t)(a.x + b.x), (gfx3d_fixed_t)(a.y + b.y),
                           (gfx3d_fixed_t)(a.z + b.z), (gfx3d_fixed_t)(a.w + b.w));
}

static inline gfx3d_vec4 gfx3d_vec4_sub(gfx3d_vec4 a, gfx3d_vec4 b)
{
    return gfx3d_vec4_make((gfx3d_fixed_t)(a.x - b.x), (gfx3d_fixed_t)(a.y - b.y),
                           (gfx3d_fixed_t)(a.z - b.z), (gfx3d_fixed_t)(a.w - b.w));
}

/* Dot product of two vec4 values, returned as Q16.16. */
gfx3d_fixed_t gfx3d_vec4_dot(gfx3d_vec4 a, gfx3d_vec4 b);

/*
 * Cross product of the xyz part of two vec4 values.
 *
 * The w component of the result is set to 0: the cross product is a vector
 * of the three-dimensional subspace, and a homogeneous point has no place
 * in it.
 */
gfx3d_vec4 gfx3d_vec4_cross(gfx3d_vec4 a, gfx3d_vec4 b);

/* Length of the xyz part of a vec4 in Q16.16. */
gfx3d_fixed_t gfx3d_vec4_length(gfx3d_vec4 v);

/*
 * Normalize the xyz part of a vec4 into out.
 *
 * w is preserved as 0 in the result because the operation is geometric, not
 * homogeneous. Returns false and writes the zero vector when the xyz length
 * is zero.
 */
bool gfx3d_vec4_normalize(gfx3d_vec4 v, gfx3d_vec4 *out);

#endif /* MICRO_OS_GFX3D_VEC_H */
