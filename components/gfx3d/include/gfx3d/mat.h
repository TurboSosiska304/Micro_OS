/*
 * Micro OS — 3D fixed-point 4x4 matrices.
 *
 * The storage is row-major: element (row, col) lives at m[row * 4 + col].
 * A vector is a column and a transform is M * v, so out[row] is the dot
 * product of row `row` of M and the input vector. Row-major was chosen
 * because it matches the C layout a person reads and writes on paper, keeps
 * the tests readable as four rows of four numbers, and makes the row access
 * in M*v a straight walk through contiguous memory. The alternative,
 * column-major, is convenient for APIs that pass matrices to OpenGL, but
 * this island has no such API and the readability of the corpus matters more.
 */
#ifndef MICRO_OS_GFX3D_MAT_H
#define MICRO_OS_GFX3D_MAT_H

#include <stdbool.h>

#include "gfx3d/vec.h"

typedef struct gfx3d_mat4 {
    gfx3d_fixed_t m[16];
} gfx3d_mat4;

/* Return the identity matrix. */
gfx3d_mat4 gfx3d_mat4_identity(void);

/* Multiply two matrices and return A * B. */
gfx3d_mat4 gfx3d_mat4_mul(gfx3d_mat4 a, gfx3d_mat4 b);

/* Multiply a matrix by a column vec4 and return M * v. */
gfx3d_vec4 gfx3d_mat4_mul_vec4(gfx3d_mat4 m, gfx3d_vec4 v);

/* Build a translation matrix. */
gfx3d_mat4 gfx3d_mat4_translate(gfx3d_fixed_t x, gfx3d_fixed_t y, gfx3d_fixed_t z);

/* Build a non-uniform scale matrix. */
gfx3d_mat4 gfx3d_mat4_scale(gfx3d_fixed_t x, gfx3d_fixed_t y, gfx3d_fixed_t z);

/*
 * Build a rotation matrix around the X axis.
 *
 * The angle is in Q16.16 radians. The sine and cosine are computed by an
 * integer CORDIC, so the formula never uses a floating-point type and never
 * calls libm.
 */
gfx3d_mat4 gfx3d_mat4_rotate_x(gfx3d_fixed_t angle_rad);

/* Build a rotation matrix around the Y axis. Angle is Q16.16 radians. */
gfx3d_mat4 gfx3d_mat4_rotate_y(gfx3d_fixed_t angle_rad);

/* Build a rotation matrix around the Z axis. Angle is Q16.16 radians. */
gfx3d_mat4 gfx3d_mat4_rotate_z(gfx3d_fixed_t angle_rad);

/*
 * Build a perspective projection matrix.
 *
 * fov_y_rad is the vertical field of view in Q16.16 radians, aspect is
 * width/height in Q16.16, and near/far are the positive distances to the
 * near and far planes in Q16.16. The matrix maps view-space points into
 * clip space with the convention used by the clip stage: a point is inside
 * the canonical volume when -w <= x,y,z <= w and the near plane is w > 0.
 */
gfx3d_mat4 gfx3d_mat4_perspective(gfx3d_fixed_t fov_y_rad, gfx3d_fixed_t aspect, gfx3d_fixed_t near,
                                  gfx3d_fixed_t far);

/*
 * Build a view matrix that looks from eye toward center with up as the
 * approximate vertical direction.
 *
 * Returns false when the forward or side vector degenerates to zero, because
 * a camera with no direction cannot produce a frame.
 */
bool gfx3d_mat4_look_at(gfx3d_vec3 eye, gfx3d_vec3 center, gfx3d_vec3 up, gfx3d_mat4 *out);

/*
 * Invert a 4x4 matrix by algebraic complements (the adjugate divided by the
 * determinant).
 *
 * Returns false when the matrix is singular, i.e. its determinant is zero
 * in Q16.16 and no inverse exists. The out matrix is left as identity in
 * that case so a caller never reads an undefined transform.
 */
bool gfx3d_mat4_inverse(gfx3d_mat4 m, gfx3d_mat4 *out);

#endif /* MICRO_OS_GFX3D_MAT_H */
