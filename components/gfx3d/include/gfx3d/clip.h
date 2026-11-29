/*
 * Micro OS — homogeneous clipping helpers.
 *
 * A point that comes out of a projection matrix is in clip space: it is
 * still homogeneous, and the perspective divide by w has not happened yet.
 * The near plane is the boundary where w becomes zero; clipping at w > epsilon
 * keeps the point on the side where the divide is safe (plan-gpu, lane G2).
 */
#ifndef MICRO_OS_GFX3D_CLIP_H
#define MICRO_OS_GFX3D_CLIP_H

#include <stdbool.h>

#include "gfx3d/vec.h"

/*
 * A homogeneous point is a vec4 in clip space. w carries the perspective
 * scale; the Cartesian point is (x/w, y/w, z/w) after the divide.
 */
typedef gfx3d_vec4 gfx3d_hpoint;

/*
 * The near-plane epsilon in Q16.16.
 *
 * A point with w <= epsilon is on or behind the near plane and cannot be
 * divided safely. One LSB (1/65536) is enough to reject the singularity
 * while keeping every representable positive w that a real projection
 * produces.
 */
#define GFX3D_CLIP_EPSILON ((gfx3d_fixed_t)1)

/* Return true when the point is on the visible side of the near plane. */
static inline bool gfx3d_clip_near(gfx3d_hpoint p)
{
    return p.w > GFX3D_CLIP_EPSILON;
}

/*
 * Return true when the point is inside the canonical view volume.
 *
 * The canonical volume in clip space is -w <= x <= w, -w <= y <= w,
 * -w <= z <= w. The test assumes the point has passed the near-plane check:
 * a point with non-positive w is outside by definition, and the caller
 * should reject it with gfx3d_clip_near first.
 */
static inline bool gfx3d_clip_inside_canonical(gfx3d_hpoint p)
{
    if (p.w <= GFX3D_CLIP_EPSILON) {
        return false;
    }

    return p.x >= -p.w && p.x <= p.w && p.y >= -p.w && p.y <= p.w && p.z >= -p.w && p.z <= p.w;
}

#endif /* MICRO_OS_GFX3D_CLIP_H */
