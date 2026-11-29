/*
 * Micro OS — the fixed-point 3D math island (plan-gpu, lane G2).
 *
 * The corpus is tests/corpus/gfx3d/math.txt: fixed vectors and matrices with
 * the expected Q16.16 answers, including negative and boundary values. The
 * test checks every value with an explicit tolerance:
 *
 *   - GFX3D_TOL = 1 LSB (1/65536) for products, lengths, normalization,
 *     rotations and clipping-derived comparisons. One LSB is the smallest step
 *     the Q16.16 representation can express; the arithmetic rounds to nearest
 *     at every multiply/divide, so a correct result lands on the same integer
 *     or one step away.
 *   - GFX3D_INV_TOL = 2 LSB for the matrix inverse. The inverse keeps 2x2
 *     minors as Q16.16 and divides adjugate elements by the determinant in a
 *     second rounded step; that sequential rounding can move a value by one
 *     extra LSB compared with an infinitely precise adjugate.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx3d/clip.h"
#include "gfx3d/mat.h"
#include "gfx3d/vec.h"

#ifndef KTEST_GFX3D_CORPUS
#define KTEST_GFX3D_CORPUS "tests/corpus/gfx3d/math.txt"
#endif

#define GFX3D_TOL 1
#define GFX3D_INV_TOL 2

static int g_checked;

static void check_q16(const char *op, int line, int field, int32_t got, int32_t expected, int tol)
{
    int32_t diff = got - expected;

    if (diff < 0) {
        diff = -diff;
    }

    ktest_checks++;
    g_checked++;

    if (diff > tol) {
        ktest_fail(__FILE__, line, "%s field %d: got %d expected %d (tol %d)", op, field, (int)got,
                   (int)expected, tol);
    }
}

static int parse_i32(const char *tok, int32_t *out)
{
    char *end;
    long v;

    if (tok == NULL) {
        return 0;
    }

    errno = 0;
    v = strtol(tok, &end, 10);
    if (errno != 0 || end == tok || *end != '\0') {
        return 0;
    }
    if (v < INT32_MIN || v > INT32_MAX) {
        return 0;
    }

    *out = (int32_t)v;
    return 1;
}

static int read_n(char *save, int n, int32_t *vals)
{
    int i;

    for (i = 0; i < n; i++) {
        char *tok = strtok_r(NULL, " \t\r\n", &save);

        if (!parse_i32(tok, &vals[i])) {
            return 0;
        }
    }

    return 1;
}

static void run_vec3_add(char *save, int line)
{
    int32_t v[9];
    gfx3d_vec3 a;
    gfx3d_vec3 b;
    gfx3d_vec3 r;

    if (!read_n(save, 9, v)) {
        ktest_fail(__FILE__, line, "vec3_add: bad corpus line");
        return;
    }

    a = gfx3d_vec3_make(v[0], v[1], v[2]);
    b = gfx3d_vec3_make(v[3], v[4], v[5]);
    r = gfx3d_vec3_add(a, b);
    check_q16("vec3_add", line, 0, r.x, v[6], GFX3D_TOL);
    check_q16("vec3_add", line, 1, r.y, v[7], GFX3D_TOL);
    check_q16("vec3_add", line, 2, r.z, v[8], GFX3D_TOL);
}

static void run_vec3_sub(char *save, int line)
{
    int32_t v[9];
    gfx3d_vec3 a;
    gfx3d_vec3 b;
    gfx3d_vec3 r;

    if (!read_n(save, 9, v)) {
        ktest_fail(__FILE__, line, "vec3_sub: bad corpus line");
        return;
    }

    a = gfx3d_vec3_make(v[0], v[1], v[2]);
    b = gfx3d_vec3_make(v[3], v[4], v[5]);
    r = gfx3d_vec3_sub(a, b);
    check_q16("vec3_sub", line, 0, r.x, v[6], GFX3D_TOL);
    check_q16("vec3_sub", line, 1, r.y, v[7], GFX3D_TOL);
    check_q16("vec3_sub", line, 2, r.z, v[8], GFX3D_TOL);
}

static void run_vec3_dot(char *save, int line)
{
    int32_t v[7];
    gfx3d_vec3 a;
    gfx3d_vec3 b;

    if (!read_n(save, 7, v)) {
        ktest_fail(__FILE__, line, "vec3_dot: bad corpus line");
        return;
    }

    a = gfx3d_vec3_make(v[0], v[1], v[2]);
    b = gfx3d_vec3_make(v[3], v[4], v[5]);
    check_q16("vec3_dot", line, 0, gfx3d_vec3_dot(a, b), v[6], GFX3D_TOL);
}

static void run_vec3_cross(char *save, int line)
{
    int32_t v[9];
    gfx3d_vec3 a;
    gfx3d_vec3 b;
    gfx3d_vec3 r;

    if (!read_n(save, 9, v)) {
        ktest_fail(__FILE__, line, "vec3_cross: bad corpus line");
        return;
    }

    a = gfx3d_vec3_make(v[0], v[1], v[2]);
    b = gfx3d_vec3_make(v[3], v[4], v[5]);
    r = gfx3d_vec3_cross(a, b);
    check_q16("vec3_cross", line, 0, r.x, v[6], GFX3D_TOL);
    check_q16("vec3_cross", line, 1, r.y, v[7], GFX3D_TOL);
    check_q16("vec3_cross", line, 2, r.z, v[8], GFX3D_TOL);
}

static void run_vec3_length(char *save, int line)
{
    int32_t v[4];
    gfx3d_vec3 a;

    if (!read_n(save, 4, v)) {
        ktest_fail(__FILE__, line, "vec3_length: bad corpus line");
        return;
    }

    a = gfx3d_vec3_make(v[0], v[1], v[2]);
    check_q16("vec3_length", line, 0, gfx3d_vec3_length(a), v[3], GFX3D_TOL);
}

static void run_vec3_normalize(char *save, int line)
{
    int32_t v[7];
    gfx3d_vec3 a;
    gfx3d_vec3 out;
    bool ok;
    bool expected_ok;

    if (!read_n(save, 7, v)) {
        ktest_fail(__FILE__, line, "vec3_normalize: bad corpus line");
        return;
    }

    a = gfx3d_vec3_make(v[0], v[1], v[2]);
    expected_ok = v[3] != 0;
    ok = gfx3d_vec3_normalize(a, &out);
    ktest_checks++;
    g_checked++;
    if (ok != expected_ok) {
        ktest_fail(__FILE__, line, "vec3_normalize: ok %d expected %d", (int)ok, (int)expected_ok);
    }
    check_q16("vec3_normalize", line, 0, out.x, v[4], GFX3D_TOL);
    check_q16("vec3_normalize", line, 1, out.y, v[5], GFX3D_TOL);
    check_q16("vec3_normalize", line, 2, out.z, v[6], GFX3D_TOL);
}

static void run_vec4_dot(char *save, int line)
{
    int32_t v[9];
    gfx3d_vec4 a;
    gfx3d_vec4 b;

    if (!read_n(save, 9, v)) {
        ktest_fail(__FILE__, line, "vec4_dot: bad corpus line");
        return;
    }

    a = gfx3d_vec4_make(v[0], v[1], v[2], v[3]);
    b = gfx3d_vec4_make(v[4], v[5], v[6], v[7]);
    check_q16("vec4_dot", line, 0, gfx3d_vec4_dot(a, b), v[8], GFX3D_TOL);
}

static void run_mat4_mul_vec4(char *save, int line)
{
    int32_t v[24];
    gfx3d_mat4 m;
    gfx3d_vec4 in;
    gfx3d_vec4 r;
    int i;

    if (!read_n(save, 24, v)) {
        ktest_fail(__FILE__, line, "mat4_mul_vec4: bad corpus line");
        return;
    }

    for (i = 0; i < 16; i++) {
        m.m[i] = v[i];
    }
    in = gfx3d_vec4_make(v[16], v[17], v[18], v[19]);
    r = gfx3d_mat4_mul_vec4(m, in);
    check_q16("mat4_mul_vec4", line, 0, r.x, v[20], GFX3D_TOL);
    check_q16("mat4_mul_vec4", line, 1, r.y, v[21], GFX3D_TOL);
    check_q16("mat4_mul_vec4", line, 2, r.z, v[22], GFX3D_TOL);
    check_q16("mat4_mul_vec4", line, 3, r.w, v[23], GFX3D_TOL);
}

static void run_mat4_mul(char *save, int line)
{
    int32_t v[48];
    gfx3d_mat4 a;
    gfx3d_mat4 b;
    gfx3d_mat4 r;
    int i;

    if (!read_n(save, 48, v)) {
        ktest_fail(__FILE__, line, "mat4_mul: bad corpus line");
        return;
    }

    for (i = 0; i < 16; i++) {
        a.m[i] = v[i];
        b.m[i] = v[16 + i];
    }
    r = gfx3d_mat4_mul(a, b);
    for (i = 0; i < 16; i++) {
        check_q16("mat4_mul", line, i, r.m[i], v[32 + i], GFX3D_TOL);
    }
}

static void run_rot90(char *save, int line)
{
    char *axis_tok = strtok_r(NULL, " \t\r\n", &save);
    int32_t v[9];
    gfx3d_mat4 m;
    gfx3d_vec4 in;
    gfx3d_vec4 r;

    if (axis_tok == NULL || !read_n(save, 9, v)) {
        ktest_fail(__FILE__, line, "rot90: bad corpus line");
        return;
    }

    if (strcmp(axis_tok, "x") == 0) {
        m = gfx3d_mat4_rotate_x(v[0]);
    } else if (strcmp(axis_tok, "y") == 0) {
        m = gfx3d_mat4_rotate_y(v[0]);
    } else if (strcmp(axis_tok, "z") == 0) {
        m = gfx3d_mat4_rotate_z(v[0]);
    } else {
        ktest_fail(__FILE__, line, "rot90: bad axis");
        return;
    }

    in = gfx3d_vec4_make(v[1], v[2], v[3], v[4]);
    r = gfx3d_mat4_mul_vec4(m, in);
    check_q16("rot90", line, 0, r.x, v[5], GFX3D_TOL);
    check_q16("rot90", line, 1, r.y, v[6], GFX3D_TOL);
    check_q16("rot90", line, 2, r.z, v[7], GFX3D_TOL);
    check_q16("rot90", line, 3, r.w, v[8], GFX3D_TOL);
}

static void run_mat4_inverse(char *save, int line)
{
    int32_t v[33];
    gfx3d_mat4 m;
    gfx3d_mat4 out;
    bool ok;
    bool expected_ok;
    int i;

    if (!read_n(save, 33, v)) {
        ktest_fail(__FILE__, line, "mat4_inverse: bad corpus line");
        return;
    }

    for (i = 0; i < 16; i++) {
        m.m[i] = v[i];
    }
    expected_ok = v[16] != 0;
    ok = gfx3d_mat4_inverse(m, &out);

    ktest_checks++;
    g_checked++;
    if (ok != expected_ok) {
        ktest_fail(__FILE__, line, "mat4_inverse: ok %d expected %d", (int)ok, (int)expected_ok);
        return;
    }

    if (expected_ok) {
        for (i = 0; i < 16; i++) {
            check_q16("mat4_inverse", line, i, out.m[i], v[17 + i], GFX3D_INV_TOL);
        }
    }
}

static void run_clip_near(char *save, int line)
{
    int32_t v[5];
    gfx3d_hpoint p;
    bool got;
    bool expected;

    if (!read_n(save, 5, v)) {
        ktest_fail(__FILE__, line, "clip_near: bad corpus line");
        return;
    }

    p = gfx3d_vec4_make(v[0], v[1], v[2], v[3]);
    expected = v[4] != 0;
    got = gfx3d_clip_near(p);
    ktest_checks++;
    g_checked++;
    if (got != expected) {
        ktest_fail(__FILE__, line, "clip_near: got %d expected %d", (int)got, (int)expected);
    }
}

static void run_clip_inside(char *save, int line)
{
    int32_t v[5];
    gfx3d_hpoint p;
    bool got;
    bool expected;

    if (!read_n(save, 5, v)) {
        ktest_fail(__FILE__, line, "clip_inside: bad corpus line");
        return;
    }

    p = gfx3d_vec4_make(v[0], v[1], v[2], v[3]);
    expected = v[4] != 0;
    got = gfx3d_clip_inside_canonical(p);
    ktest_checks++;
    g_checked++;
    if (got != expected) {
        ktest_fail(__FILE__, line, "clip_inside: got %d expected %d", (int)got, (int)expected);
    }
}

static void test_gfx3d_corpus(void)
{
    FILE *file = fopen(KTEST_GFX3D_CORPUS, "r");
    char buf[1024];
    int line = 0;

    ktest_begin("gfx3d: corpus");

    KT_CHECK(file != NULL);
    if (file == NULL) {
        return;
    }

    while (fgets(buf, sizeof(buf), file) != NULL) {
        char *save;
        char *op;

        line++;
        if (buf[0] == '#' || buf[0] == '\n' || buf[0] == '\0') {
            continue;
        }

        op = strtok_r(buf, " \t\r\n", &save);
        if (op == NULL) {
            continue;
        }

        if (strcmp(op, "vec3_add") == 0) {
            run_vec3_add(save, line);
        } else if (strcmp(op, "vec3_sub") == 0) {
            run_vec3_sub(save, line);
        } else if (strcmp(op, "vec3_dot") == 0) {
            run_vec3_dot(save, line);
        } else if (strcmp(op, "vec3_cross") == 0) {
            run_vec3_cross(save, line);
        } else if (strcmp(op, "vec3_length") == 0) {
            run_vec3_length(save, line);
        } else if (strcmp(op, "vec3_normalize") == 0) {
            run_vec3_normalize(save, line);
        } else if (strcmp(op, "vec4_dot") == 0) {
            run_vec4_dot(save, line);
        } else if (strcmp(op, "mat4_mul_vec4") == 0) {
            run_mat4_mul_vec4(save, line);
        } else if (strcmp(op, "mat4_mul") == 0) {
            run_mat4_mul(save, line);
        } else if (strcmp(op, "rot90") == 0) {
            run_rot90(save, line);
        } else if (strcmp(op, "mat4_inverse") == 0) {
            run_mat4_inverse(save, line);
        } else if (strcmp(op, "clip_near") == 0) {
            run_clip_near(save, line);
        } else if (strcmp(op, "clip_inside") == 0) {
            run_clip_inside(save, line);
        } else {
            ktest_fail(__FILE__, line, "gfx3d: unknown op %s", op);
        }
    }

    fclose(file);
    KT_CHECK(g_checked > 0);
}

void test_gfx3d(void)
{
    g_checked = 0;
    test_gfx3d_corpus();
}
