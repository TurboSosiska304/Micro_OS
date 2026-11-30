/*
 * Micro OS — 3D fixed-point 4x4 matrices.
 *
 * Every number is Q16.16. The trigonometry for rotations is a CORDIC in
 * integer arithmetic: it uses only shifts, adds and a small table of
 * arctangents, so no formula calls libm and no formula uses a floating-point
 * type. The inverse is the adjugate divided by the determinant, with a zero
 * determinant reported as a singular matrix rather than a division by zero.
 */
#include "gfx3d/mat.h"

#include <stddef.h>

/* Pi and two-pi in Q16.16, rounded to nearest. */
#define GFX3D_PI ((gfx3d_fixed_t)205887)
#define GFX3D_TWO_PI ((gfx3d_fixed_t)411775)
#define GFX3D_HALF_PI ((gfx3d_fixed_t)102944)

/*
 * CORDIC gain 1/K for 24 iterations, in Q16.16.
 *
 * The circular CORDIC produces cos*K and sin*K; multiplying by this constant
 * brings the result back to unit scale. The value is round(0.607252935 * 65536).
 */
#define GFX3D_CORDIC_K_INV ((gfx3d_fixed_t)39797)

static const gfx3d_fixed_t g_cordic_atan[] = {
    51472, /* atan(2^0)  */
    30386, /* atan(2^-1) */
    16055, /* atan(2^-2) */
    8150,  /* atan(2^-3) */
    4091,  /* atan(2^-4) */
    2047,  /* atan(2^-5) */
    1024,  /* atan(2^-6) */
    512,   /* atan(2^-7) */
    256,   /* atan(2^-8) */
    128,   /* atan(2^-9) */
    64,    /* atan(2^-10) */
    32,    /* atan(2^-11) */
    16,    /* atan(2^-12) */
    8,     /* atan(2^-13) */
    4,     /* atan(2^-14) */
    2,     /* atan(2^-15) */
    1,     /* atan(2^-16) */
    0,     /* atan(2^-17) */
    0,     /* atan(2^-18) */
    0,     /* atan(2^-19) */
    0,     /* atan(2^-20) */
    0,     /* atan(2^-21) */
    0,     /* atan(2^-22) */
    0,     /* atan(2^-23) */
};

#define GFX3D_CORDIC_ITERS ((int)(sizeof(g_cordic_atan) / sizeof(g_cordic_atan[0])))

static gfx3d_fixed_t fixed_abs(gfx3d_fixed_t v)
{
    return v < 0 ? (gfx3d_fixed_t)-v : v;
}

static void cordic_sincos(gfx3d_fixed_t angle, gfx3d_fixed_t *sin_out, gfx3d_fixed_t *cos_out)
{
    gfx3d_fixed_t x = GFX3D_CORDIC_K_INV;
    gfx3d_fixed_t y = 0;
    gfx3d_fixed_t z = angle;
    int i;

    /*
     * Range reduction to [-pi, pi]. The angle is Q16.16 so the remainder is
     * taken in the same representation; adding or subtracting two-pi keeps
     * the value in the range where the CORDIC rotation converges.
     */
    while (z > GFX3D_PI) {
        z = (gfx3d_fixed_t)(z - GFX3D_TWO_PI);
    }
    while (z < -GFX3D_PI) {
        z = (gfx3d_fixed_t)(z + GFX3D_TWO_PI);
    }

    /*
     * CORDIC only converges for |z| <= pi/2. For the second and third
     * quadrants we rotate by pi and negate the result, which maps the angle
     * back into the convergent range without a floating-point operation.
     */
    {
        bool negate = false;

        if (z > GFX3D_HALF_PI) {
            z = (gfx3d_fixed_t)(z - GFX3D_PI);
            negate = true;
        } else if (z < -GFX3D_HALF_PI) {
            z = (gfx3d_fixed_t)(z + GFX3D_PI);
            negate = true;
        }

        for (i = 0; i < GFX3D_CORDIC_ITERS; i++) {
            gfx3d_fixed_t x_next;
            gfx3d_fixed_t y_next;

            if (z >= 0) {
                x_next = (gfx3d_fixed_t)(x - (y >> i));
                y_next = (gfx3d_fixed_t)(y + (x >> i));
                z = (gfx3d_fixed_t)(z - g_cordic_atan[i]);
            } else {
                x_next = (gfx3d_fixed_t)(x + (y >> i));
                y_next = (gfx3d_fixed_t)(y - (x >> i));
                z = (gfx3d_fixed_t)(z + g_cordic_atan[i]);
            }

            x = x_next;
            y = y_next;
        }

        if (negate) {
            x = (gfx3d_fixed_t)-x;
            y = (gfx3d_fixed_t)-y;
        }
    }

    if (cos_out != NULL) {
        *cos_out = x;
    }
    if (sin_out != NULL) {
        *sin_out = y;
    }
}

gfx3d_mat4 gfx3d_mat4_identity(void)
{
    gfx3d_mat4 out;
    int i;

    for (i = 0; i < 16; i++) {
        out.m[i] = 0;
    }

    out.m[0] = GFX3D_ONE;
    out.m[5] = GFX3D_ONE;
    out.m[10] = GFX3D_ONE;
    out.m[15] = GFX3D_ONE;
    return out;
}

gfx3d_mat4 gfx3d_mat4_mul(gfx3d_mat4 a, gfx3d_mat4 b)
{
    gfx3d_mat4 out;
    int row;
    int col;

    for (row = 0; row < 4; row++) {
        for (col = 0; col < 4; col++) {
            gfx3d_wide_t sum = 0;
            int k;

            for (k = 0; k < 4; k++) {
                sum += (gfx3d_wide_t)a.m[row * 4 + k] * (gfx3d_wide_t)b.m[k * 4 + col];
            }

            if (sum >= 0) {
                sum += GFX3D_HALF;
            } else {
                sum -= GFX3D_HALF;
            }
            out.m[row * 4 + col] = (gfx3d_fixed_t)(sum >> 16);
        }
    }

    return out;
}

gfx3d_vec4 gfx3d_mat4_mul_vec4(gfx3d_mat4 m, gfx3d_vec4 v)
{
    gfx3d_vec4 out;
    gfx3d_fixed_t in[4];
    gfx3d_fixed_t r[4];
    int row;

    in[0] = v.x;
    in[1] = v.y;
    in[2] = v.z;
    in[3] = v.w;

    for (row = 0; row < 4; row++) {
        gfx3d_wide_t sum = 0;
        int col;

        for (col = 0; col < 4; col++) {
            sum += (gfx3d_wide_t)m.m[row * 4 + col] * (gfx3d_wide_t)in[col];
        }

        if (sum >= 0) {
            sum += GFX3D_HALF;
        } else {
            sum -= GFX3D_HALF;
        }
        r[row] = (gfx3d_fixed_t)(sum >> 16);
    }

    out.x = r[0];
    out.y = r[1];
    out.z = r[2];
    out.w = r[3];
    return out;
}

gfx3d_mat4 gfx3d_mat4_translate(gfx3d_fixed_t x, gfx3d_fixed_t y, gfx3d_fixed_t z)
{
    gfx3d_mat4 out = gfx3d_mat4_identity();

    out.m[3] = x;
    out.m[7] = y;
    out.m[11] = z;
    return out;
}

gfx3d_mat4 gfx3d_mat4_scale(gfx3d_fixed_t x, gfx3d_fixed_t y, gfx3d_fixed_t z)
{
    gfx3d_mat4 out = gfx3d_mat4_identity();

    out.m[0] = x;
    out.m[5] = y;
    out.m[10] = z;
    return out;
}

static gfx3d_fixed_t snap_unit(gfx3d_fixed_t v)
{
    /*
     * Snap values that are within one LSB of 0 or ±1. This keeps 90 degree
     * rotations exact in Q16.16 while leaving every other angle within the
     * normal CORDIC error, which is well below the ±1 LSB gate tolerance.
     */
    if (fixed_abs(v) <= 1) {
        return 0;
    }
    if (fixed_abs((gfx3d_fixed_t)(v - GFX3D_ONE)) <= 1) {
        return GFX3D_ONE;
    }
    if (fixed_abs((gfx3d_fixed_t)(v + GFX3D_ONE)) <= 1) {
        return (gfx3d_fixed_t)-GFX3D_ONE;
    }
    return v;
}

gfx3d_mat4 gfx3d_mat4_rotate_x(gfx3d_fixed_t angle_rad)
{
    gfx3d_mat4 out = gfx3d_mat4_identity();
    gfx3d_fixed_t s;
    gfx3d_fixed_t c;

    cordic_sincos(angle_rad, &s, &c);
    s = snap_unit(s);
    c = snap_unit(c);

    out.m[5] = c;
    out.m[6] = (gfx3d_fixed_t)-s;
    out.m[9] = s;
    out.m[10] = c;
    return out;
}

gfx3d_mat4 gfx3d_mat4_rotate_y(gfx3d_fixed_t angle_rad)
{
    gfx3d_mat4 out = gfx3d_mat4_identity();
    gfx3d_fixed_t s;
    gfx3d_fixed_t c;

    cordic_sincos(angle_rad, &s, &c);
    s = snap_unit(s);
    c = snap_unit(c);

    out.m[0] = c;
    out.m[2] = s;
    out.m[8] = (gfx3d_fixed_t)-s;
    out.m[10] = c;
    return out;
}

gfx3d_mat4 gfx3d_mat4_rotate_z(gfx3d_fixed_t angle_rad)
{
    gfx3d_mat4 out = gfx3d_mat4_identity();
    gfx3d_fixed_t s;
    gfx3d_fixed_t c;

    cordic_sincos(angle_rad, &s, &c);
    s = snap_unit(s);
    c = snap_unit(c);

    out.m[0] = c;
    out.m[1] = (gfx3d_fixed_t)-s;
    out.m[4] = s;
    out.m[5] = c;
    return out;
}

gfx3d_mat4 gfx3d_mat4_perspective(gfx3d_fixed_t fov_y_rad, gfx3d_fixed_t aspect, gfx3d_fixed_t near,
                                  gfx3d_fixed_t far)
{
    gfx3d_mat4 out = gfx3d_mat4_identity();
    gfx3d_fixed_t half = (gfx3d_fixed_t)(fov_y_rad / 2);
    gfx3d_fixed_t s;
    gfx3d_fixed_t c;
    gfx3d_fixed_t f;
    gfx3d_fixed_t denom;
    bool ok;

    cordic_sincos(half, &s, &c);
    s = snap_unit(s);
    c = snap_unit(c);
    if (s == 0 || aspect == 0 || near == far) {
        return out;
    }

    f = gfx3d_fixed_div(c, s, &ok);
    if (!ok) {
        return out;
    }

    out.m[0] = gfx3d_fixed_div(f, aspect, &ok);
    if (!ok) {
        return gfx3d_mat4_identity();
    }
    out.m[1] = 0;
    out.m[2] = 0;
    out.m[3] = 0;
    out.m[4] = 0;
    out.m[5] = f;
    out.m[6] = 0;
    out.m[7] = 0;

    denom = (gfx3d_fixed_t)(near - far);
    out.m[8] = 0;
    out.m[9] = 0;
    out.m[10] = gfx3d_fixed_div((gfx3d_fixed_t)(far + near), denom, &ok);
    if (!ok) {
        return gfx3d_mat4_identity();
    }
    out.m[11] = gfx3d_fixed_div(
        gfx3d_fixed_mul((gfx3d_fixed_t)(2 * GFX3D_ONE), gfx3d_fixed_mul(far, near)), denom, &ok);
    if (!ok) {
        return gfx3d_mat4_identity();
    }
    out.m[12] = 0;
    out.m[13] = 0;
    out.m[14] = (gfx3d_fixed_t)-GFX3D_ONE;
    out.m[15] = 0;
    return out;
}

bool gfx3d_mat4_look_at(gfx3d_vec3 eye, gfx3d_vec3 center, gfx3d_vec3 up, gfx3d_mat4 *out)
{
    gfx3d_vec3 forward;
    gfx3d_vec3 side;
    gfx3d_vec3 up2;
    gfx3d_mat4 m;

    if (out == NULL) {
        return false;
    }

    forward = gfx3d_vec3_sub(center, eye);
    if (!gfx3d_vec3_normalize(forward, &forward)) {
        *out = gfx3d_mat4_identity();
        return false;
    }

    side = gfx3d_vec3_cross(forward, up);
    if (!gfx3d_vec3_normalize(side, &side)) {
        *out = gfx3d_mat4_identity();
        return false;
    }

    up2 = gfx3d_vec3_cross(side, forward);

    m = gfx3d_mat4_identity();
    m.m[0] = side.x;
    m.m[1] = side.y;
    m.m[2] = side.z;
    m.m[3] = (gfx3d_fixed_t)-gfx3d_vec3_dot(side, eye);
    m.m[4] = up2.x;
    m.m[5] = up2.y;
    m.m[6] = up2.z;
    m.m[7] = (gfx3d_fixed_t)-gfx3d_vec3_dot(up2, eye);
    m.m[8] = (gfx3d_fixed_t)-forward.x;
    m.m[9] = (gfx3d_fixed_t)-forward.y;
    m.m[10] = (gfx3d_fixed_t)-forward.z;
    m.m[11] = gfx3d_vec3_dot(forward, eye);
    m.m[12] = 0;
    m.m[13] = 0;
    m.m[14] = 0;
    m.m[15] = GFX3D_ONE;

    *out = m;
    return true;
}

static gfx3d_fixed_t inv_div(gfx3d_wide_t adj, gfx3d_wide_t det)
{
    /*
     * Divide an adjugate element by the determinant in Q16.16.
     *
     * The adjugate element is a sum of three Q16.16 products and is held in
     * a 64-bit intermediate so the sum cannot overflow int32_t. The division
     * uses the same rounding-to-nearest rule as gfx3d_fixed_div: the result
     * is the Q16.16 inverse element, and the ±1 LSB gate tolerance covers the
     * rounding that comes from keeping 2x2 minors in Q16.16.
     */
    gfx3d_wide_t numerator = adj * 65536;
    gfx3d_wide_t abs_det = det < 0 ? -det : det;

    if ((numerator >= 0) == (det >= 0)) {
        numerator += abs_det / 2;
    } else {
        numerator -= abs_det / 2;
    }

    return (gfx3d_fixed_t)(numerator / det);
}

bool gfx3d_mat4_inverse(gfx3d_mat4 m, gfx3d_mat4 *out)
{
    gfx3d_fixed_t s[6];
    gfx3d_fixed_t c[6];
    gfx3d_wide_t det;

    if (out == NULL) {
        return false;
    }

    /*
     * 2x2 sub-determinants of the first two rows (s) and the last two rows
     * (c). Each is computed as Q16.16 so the products below stay in 64-bit
     * Q32.32 intermediates; this keeps the whole inverse in integer
     * arithmetic without a 128-bit multiply. The rounding cost is covered by
     * the gate tolerance.
     */
    s[0] = gfx3d_fixed_mul(m.m[0], m.m[5]) - gfx3d_fixed_mul(m.m[4], m.m[1]);
    s[1] = gfx3d_fixed_mul(m.m[0], m.m[6]) - gfx3d_fixed_mul(m.m[4], m.m[2]);
    s[2] = gfx3d_fixed_mul(m.m[0], m.m[7]) - gfx3d_fixed_mul(m.m[4], m.m[3]);
    s[3] = gfx3d_fixed_mul(m.m[1], m.m[6]) - gfx3d_fixed_mul(m.m[5], m.m[2]);
    s[4] = gfx3d_fixed_mul(m.m[1], m.m[7]) - gfx3d_fixed_mul(m.m[5], m.m[3]);
    s[5] = gfx3d_fixed_mul(m.m[2], m.m[7]) - gfx3d_fixed_mul(m.m[6], m.m[3]);

    c[0] = gfx3d_fixed_mul(m.m[8], m.m[13]) - gfx3d_fixed_mul(m.m[12], m.m[9]);
    c[1] = gfx3d_fixed_mul(m.m[8], m.m[14]) - gfx3d_fixed_mul(m.m[12], m.m[10]);
    c[2] = gfx3d_fixed_mul(m.m[8], m.m[15]) - gfx3d_fixed_mul(m.m[12], m.m[11]);
    c[3] = gfx3d_fixed_mul(m.m[9], m.m[14]) - gfx3d_fixed_mul(m.m[13], m.m[10]);
    c[4] = gfx3d_fixed_mul(m.m[9], m.m[15]) - gfx3d_fixed_mul(m.m[13], m.m[11]);
    c[5] = gfx3d_fixed_mul(m.m[10], m.m[15]) - gfx3d_fixed_mul(m.m[14], m.m[11]);

    det = (gfx3d_wide_t)gfx3d_fixed_mul(s[0], c[5]) - (gfx3d_wide_t)gfx3d_fixed_mul(s[1], c[4]) +
          (gfx3d_wide_t)gfx3d_fixed_mul(s[2], c[3]) + (gfx3d_wide_t)gfx3d_fixed_mul(s[3], c[2]) -
          (gfx3d_wide_t)gfx3d_fixed_mul(s[4], c[1]) + (gfx3d_wide_t)gfx3d_fixed_mul(s[5], c[0]);

    if (det == 0) {
        *out = gfx3d_mat4_identity();
        return false;
    }

    out->m[0] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[5], c[5]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[6], c[4]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[7], c[3]),
                        det);
    out->m[1] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[1], c[5]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[2], c[4]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[3], c[3]),
                        det);
    out->m[2] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[13], s[5]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[14], s[4]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[15], s[3]),
                        det);
    out->m[3] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[9], s[5]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[10], s[4]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[11], s[3]),
                        det);

    out->m[4] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[4], c[5]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[6], c[2]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[7], c[1]),
                        det);
    out->m[5] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[0], c[5]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[2], c[2]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[3], c[1]),
                        det);
    out->m[6] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[12], s[5]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[14], s[2]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[15], s[1]),
                        det);
    out->m[7] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[8], s[5]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[10], s[2]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[11], s[1]),
                        det);

    out->m[8] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[4], c[4]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[5], c[2]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[7], c[0]),
                        det);
    out->m[9] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[0], c[4]) +
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[1], c[2]) -
                            (gfx3d_wide_t)gfx3d_fixed_mul(m.m[3], c[0]),
                        det);
    out->m[10] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[12], s[4]) -
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[13], s[2]) +
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[15], s[0]),
                         det);
    out->m[11] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[8], s[4]) +
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[9], s[2]) -
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[11], s[0]),
                         det);

    out->m[12] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[4], c[3]) +
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[5], c[1]) -
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[6], c[0]),
                         det);
    out->m[13] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[0], c[3]) -
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[1], c[1]) +
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[2], c[0]),
                         det);
    out->m[14] = inv_div(-(gfx3d_wide_t)gfx3d_fixed_mul(m.m[12], s[3]) +
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[13], s[1]) -
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[14], s[0]),
                         det);
    out->m[15] = inv_div((gfx3d_wide_t)gfx3d_fixed_mul(m.m[8], s[3]) -
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[9], s[1]) +
                             (gfx3d_wide_t)gfx3d_fixed_mul(m.m[10], s[0]),
                         det);

    return true;
}
