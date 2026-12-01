/*
 * Micro OS — the G6 parity gate: the device frame equals the software frame.
 *
 * The gate is only a gate if it can fail. These tests register a stub device
 * through k_fb_ops_register with present+readback and prove four outcomes: an
 * honest copy is byte-for-byte equal, a one-row pitch shift is caught with the
 * row and the first differing pixels named, a byte-order swap is caught on
 * every pixel, and a device without readback is an honest NOTSUP/SKIP - never
 * a pass.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/errno.h"
#include "kernel/fb.h"
#include "kernel/fb_ops.h"
#include "kernel/types.h"

#define PARITY_W 8u
#define PARITY_H 6u
#define PARITY_PITCH 10u
#define PARITY_CELLS (PARITY_PITCH * PARITY_H)

struct parity_stub {
    k_u16_t frame[PARITY_CELLS];
    bool has_readback;
    int readback_calls;
    int present_calls;
};

static struct parity_stub g_stub;
static k_u16_t g_dst[PARITY_CELLS];

static k_u16_t parity_pattern(unsigned x, unsigned y)
{
    /* Row gradient + x component: catches pitch and RGB565 byte order. */
    unsigned r5 = (y * 31u) / (PARITY_H > 1u ? PARITY_H - 1u : 1u);
    unsigned g6 = (x * 63u) / (PARITY_W > 1u ? PARITY_W - 1u : 1u);
    unsigned b5 = (y >> 1) & 0x1Fu;
    return (k_u16_t)((r5 << 11) | (g6 << 5) | b5);
}

static void fill_expected(k_u16_t *buf)
{
    unsigned y;
    unsigned x;

    memset(buf, 0, sizeof(g_stub.frame));
    for (y = 0; y < PARITY_H; y++) {
        for (x = 0; x < PARITY_W; x++) {
            buf[y * PARITY_PITCH + x] = parity_pattern(x, y);
        }
    }
}

static int stub_present(void *context, const struct k_fb_surface *dst,
                        const struct k_fb_surface *src)
{
    struct parity_stub *stub = (struct parity_stub *)context;
    unsigned y;

    (void)dst;
    stub->present_calls++;
    for (y = 0; y < src->height && y < PARITY_H; y++) {
        memcpy(&stub->frame[y * PARITY_PITCH],
               (const k_u8_t *)src->base + (k_size_t)y * (k_size_t)src->pitch * 2u,
               (k_size_t)src->width * 2u);
    }
    return 0;
}

static int stub_readback(void *context, const struct k_fb_surface *dst)
{
    struct parity_stub *stub = (struct parity_stub *)context;
    unsigned y;
    k_u8_t pixel_bytes = fb_pixel_bytes(dst->format);

    stub->readback_calls++;
    for (y = 0; y < dst->height && y < PARITY_H; y++) {
        memcpy((k_u8_t *)dst->base + (k_size_t)y * (k_size_t)dst->pitch * pixel_bytes,
               &stub->frame[y * PARITY_PITCH], (k_size_t)dst->width * pixel_bytes);
    }
    return 0;
}

static struct k_fb_surface make_surface(k_u16_t *base)
{
    struct k_fb_surface s;

    s.base = base;
    s.width = PARITY_W;
    s.height = PARITY_H;
    s.pitch = PARITY_PITCH;
    s.format = FB_FORMAT_RGB565;
    return s;
}

struct parity_report {
    unsigned compared;
    unsigned diffs;
    unsigned first_row;
    unsigned first_col;
    k_u16_t first_got;
    k_u16_t first_want;
};

static void compare_parity(const k_u16_t *got, struct parity_report *r)
{
    unsigned y;
    unsigned x;

    memset(r, 0, sizeof(*r));
    for (y = 0; y < PARITY_H; y++) {
        for (x = 0; x < PARITY_W; x++) {
            k_u16_t want = parity_pattern(x, y); /* independent of fill_pattern */
            k_u16_t have = got[y * PARITY_PITCH + x];

            r->compared++;
            if (have != want) {
                if (r->diffs == 0u) {
                    r->first_row = y;
                    r->first_col = x;
                    r->first_got = have;
                    r->first_want = want;
                }
                r->diffs++;
            }
        }
    }
}

static void test_parity_honest_copy(void)
{
    const struct k_fb_ops ops = {
        .present = stub_present,
        .readback = stub_readback,
    };
    struct k_fb_surface dst = make_surface(g_dst);
    struct parity_report r;

    ktest_begin("fb parity: honest device copy is byte-for-byte equal");

    memset(&g_stub, 0, sizeof(g_stub));
    g_stub.has_readback = true;
    fill_expected(g_stub.frame);

    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_stub), 0);
    KT_CHECK_INT_EQ(k_fb_readback(&dst), 0);
    KT_CHECK_INT_EQ(g_stub.readback_calls, 1);

    compare_parity(g_dst, &r);
    KT_CHECK_INT_EQ((int)r.compared, (int)(PARITY_W * PARITY_H));
    KT_CHECK_INT_EQ((int)r.diffs, 0);

    k_fb_ops_register(NULL, NULL);
}

static void test_parity_pitch_shift(void)
{
    /* Device loses one row due to pitch shift: row 1 is read as row 2's data.
     * Exactly one row differs (W pixels), and the first differing pixel/row
     * is named. */
    const struct k_fb_ops ops = {
        .present = stub_present,
        .readback = stub_readback,
    };
    struct k_fb_surface dst = make_surface(g_dst);
    struct parity_report r;

    ktest_begin("fb parity: pitch/row shift is caught with row and first pixel");

    memset(&g_stub, 0, sizeof(g_stub));
    g_stub.has_readback = true;
    fill_expected(g_stub.frame);
    /* Shift only row 1 to row 2's content: exactly W pixels differ. */
    memcpy(&g_stub.frame[1u * PARITY_PITCH], &g_stub.frame[2u * PARITY_PITCH],
           PARITY_W * sizeof(k_u16_t));

    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_stub), 0);
    KT_CHECK_INT_EQ(k_fb_readback(&dst), 0);

    compare_parity(g_dst, &r);
    KT_CHECK_INT_EQ((int)r.compared, (int)(PARITY_W * PARITY_H));
    KT_CHECK_INT_EQ((int)r.diffs, (int)PARITY_W);
    KT_CHECK_INT_EQ((int)r.first_row, 1);
    KT_CHECK_INT_EQ((int)r.first_col, 0);
    KT_CHECK_INT_EQ((int)r.first_got, (int)parity_pattern(0, 2));
    KT_CHECK_INT_EQ((int)r.first_want, (int)parity_pattern(0, 1));

    k_fb_ops_register(NULL, NULL);
}

static void test_parity_byte_order(void)
{
    /* Device swaps RGB565 bytes (BE). Every pixel differs. */
    const struct k_fb_ops ops = {
        .present = stub_present,
        .readback = stub_readback,
    };
    struct k_fb_surface dst = make_surface(g_dst);
    struct parity_report r;
    unsigned y;
    unsigned x;

    ktest_begin("fb parity: RGB565 byte-order swap is caught on every pixel");

    memset(&g_stub, 0, sizeof(g_stub));
    g_stub.has_readback = true;
    fill_expected(g_stub.frame);
    for (y = 0; y < PARITY_H; y++) {
        for (x = 0; x < PARITY_W; x++) {
            k_u16_t px = g_stub.frame[y * PARITY_PITCH + x];
            k_u16_t swapped = (k_u16_t)((px >> 8) | (px << 8));
            /* A byte-symmetric value would survive a swap; force it different so
             * the case proves every pixel is compared. */
            if (swapped == px) {
                swapped ^= 0x0001u;
            }
            g_stub.frame[y * PARITY_PITCH + x] = swapped;
        }
    }

    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_stub), 0);
    KT_CHECK_INT_EQ(k_fb_readback(&dst), 0);

    compare_parity(g_dst, &r);
    KT_CHECK_INT_EQ((int)r.compared, (int)(PARITY_W * PARITY_H));
    KT_CHECK_INT_EQ((int)r.diffs, (int)(PARITY_W * PARITY_H));

    k_fb_ops_register(NULL, NULL);
}

static void test_parity_no_readback(void)
{
    const struct k_fb_ops ops = {
        .present = stub_present,
        .readback = NULL,
    };
    struct k_fb_surface dst = make_surface(g_dst);

    ktest_begin("fb parity: device without readback is NOTSUP, not PASS");

    memset(&g_stub, 0, sizeof(g_stub));
    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_stub), 0);
    KT_CHECK_INT_EQ(k_fb_readback(&dst), KERR_NOTSUP);

    k_fb_ops_register(NULL, NULL);
}

static void test_parity_no_device(void)
{
    struct k_fb_surface dst = make_surface(g_dst);

    ktest_begin("fb parity: no device registered is NOTSUP, not PASS");

    k_fb_ops_register(NULL, NULL);
    KT_CHECK_INT_EQ(k_fb_readback(&dst), KERR_NOTSUP);
}

void test_fb_parity(void)
{
    test_parity_honest_copy();
    test_parity_pitch_shift();
    test_parity_byte_order();
    test_parity_no_readback();
    test_parity_no_device();
}
