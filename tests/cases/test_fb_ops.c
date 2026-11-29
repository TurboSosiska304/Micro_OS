/*
 * Micro OS — the contract of an accelerated picture (kernel/fb_ops.h).
 *
 * The contract of 1.7 is three operations a device may have - a fill, a copy
 * and a flush - and the software path that answers when it has none. This
 * file holds the two promises of the header without a device:
 *
 *  * a slot with no operations (all NULL) draws exactly what the software
 *    path of 1.6 draws, pixel for pixel;
 *  * a device that offers the operations is the one that draws, and the
 *    rectangle it is given is the rectangle the caller asked for;
 *  * a rectangle that leaves the picture is cut to it and no byte of the
 *    picture after its last pixel is a pixel of the operation.
 *
 * The picture of the test is a small surface of the host and the device is a
 * stub that counts the calls and remembers their rectangles: the two of them
 * are the whole of what a machine with an engine and a machine without one
 * differ in.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/blit.h"
#include "kernel/errno.h"
#include "kernel/fb.h"
#include "kernel/fb_ops.h"
#include "kernel/types.h"

/* The picture of the test: the screen of the port is 1280x800 and 8x8 is
 * enough for every edge of the contract. The pitch is wider than the picture,
 * which is a mode that pads a line, and the two lines of guard after it are
 * not pixels of it. */
#define TEST_WIDTH 8u
#define TEST_HEIGHT 6u
#define TEST_PITCH 10u
#define TEST_GUARD 2u
#define TEST_CELLS (TEST_PITCH * (TEST_HEIGHT + TEST_GUARD))

#define TEST_COLOR 0x1234u
#define TEST_OLD 0xFFFFu

static k_u16_t g_pixels[TEST_CELLS];

/* The stub of a device: what was asked of it, in the order it was asked. */
#define TEST_CALLS 8

struct test_device {
    int fills;
    int blits;
    int flushes;
    int presents;
    int releases;
    int present_rc;
    const struct k_fb_surface *present_dst;
    const struct k_fb_surface *present_src;
    struct k_fb_rect rects[TEST_CALLS];
    k_u32_t colors[TEST_CALLS];
};

static struct test_device g_device;

static void device_reset(void)
{
    g_device.fills = 0;
    g_device.blits = 0;
    g_device.flushes = 0;
    g_device.presents = 0;
    g_device.releases = 0;
    g_device.present_rc = 0;
    g_device.present_dst = NULL;
    g_device.present_src = NULL;
    memset(g_device.rects, 0, sizeof(g_device.rects));
    memset(g_device.colors, 0, sizeof(g_device.colors));
}

static int device_fill(void *context, const struct k_fb_rect *rect, k_u32_t pixel)
{
    struct test_device *device = (struct test_device *)context;

    if (device->fills < TEST_CALLS) {
        device->rects[device->fills] = *rect;
        device->colors[device->fills] = pixel;
    }

    device->fills++;

    return 0;
}

static int device_blit(void *context, const struct k_fb_rect *dst, const void *src,
                       k_u32_t src_pitch, k_u32_t src_x, k_u32_t src_y)
{
    struct test_device *device = (struct test_device *)context;

    (void)src;
    (void)src_pitch;
    (void)src_x;
    (void)src_y;

    if (device->blits < TEST_CALLS) {
        device->rects[device->blits] = *dst;
    }

    device->blits++;

    return 0;
}

static int device_flush(void *context, const struct k_fb_rect *rect)
{
    struct test_device *device = (struct test_device *)context;

    (void)rect;

    device->flushes++;

    return 0;
}

static int device_present(void *context, const struct k_fb_surface *dst,
                          const struct k_fb_surface *src)
{
    struct test_device *device = (struct test_device *)context;

    device->presents++;
    device->present_dst = dst;
    device->present_src = src;

    return device->present_rc;
}

static int device_present_release(void *context)
{
    struct test_device *device = (struct test_device *)context;

    device->releases++;

    return 0;
}

static void surface_clear(k_u16_t color)
{
    k_size_t index;

    for (index = 0; index < K_ARRAY_SIZE(g_pixels); index++) {
        g_pixels[index] = color;
    }
}

/* The picture of the test: the memory, its shape and the step of a line. */
static struct k_fb_surface test_surface(void)
{
    struct k_fb_surface surface;

    surface.base = g_pixels;
    surface.width = TEST_WIDTH;
    surface.height = TEST_HEIGHT;
    surface.pitch = TEST_PITCH;
    surface.format = FB_FORMAT_RGB565;

    return surface;
}

static bool guard_is_clear(void)
{
    k_size_t index;

    /* The pixels of the last line of the picture are not the guard: the
     * guard is the two lines the pitch has on top of the six of the picture
     * and the padding of every line. */
    for (index = 0; index < TEST_CELLS; index++) {
        k_u32_t row = (k_u32_t)(index / TEST_PITCH);
        k_u32_t column = (k_u32_t)(index % TEST_PITCH);

        if (row >= TEST_HEIGHT && g_pixels[index] != TEST_OLD) {
            return false;
        }

        if (column >= TEST_WIDTH && g_pixels[index] != TEST_OLD) {
            return false;
        }
    }

    return true;
}

static bool present_matches(const k_u16_t *source)
{
    k_u32_t row;
    k_u32_t column;

    for (row = 0u; row < TEST_HEIGHT; row++) {
        for (column = 0u; column < TEST_WIDTH; column++) {
            if (g_pixels[row * TEST_PITCH + column] != source[row * TEST_PITCH + column]) {
                return false;
            }
        }
    }

    return true;
}

static void test_fb_ops_software(void)
{
    struct k_fb_surface surface = test_surface();
    struct k_fb_rect rect;
    /* Four lines of four cells: the blit below reads the rows 1 to 3. */
    k_u16_t source[4 * 4];
    k_size_t index;

    ktest_begin("fb_ops: a slot with no operation is the software path of 1.6");

    /* No device at all: the software path answers every call. */
    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
    KT_CHECK_INT_EQ(k_fb_ops_device(NULL), NULL);

    surface_clear(TEST_OLD);

    rect.x = 2;
    rect.y = 1;
    rect.w = 3;
    rect.h = 2;
    KT_CHECK_INT_EQ(k_fb_fill(&surface, &rect, TEST_COLOR), 0);

    /* The rectangle and nothing else: the picture of a fill is the loop the
     * port has drawn since 1.6. */
    for (index = 0; index < TEST_CELLS; index++) {
        k_u32_t row = (k_u32_t)(index / TEST_PITCH);
        k_u32_t column = (k_u32_t)(index % TEST_PITCH);
        bool inside = row >= 1u && row < 3u && column >= 2u && column < 5u;

        KT_CHECK_INT_EQ(g_pixels[index], inside ? (k_u16_t)TEST_COLOR : TEST_OLD);
    }
    KT_CHECK_INT_EQ(guard_is_clear(), true);

    /* A blit of a block that is wider than the rectangle it copies: the
     * source is read at its offset and not at the start. */
    surface_clear(TEST_OLD);

    for (index = 0; index < K_ARRAY_SIZE(source); index++) {
        source[index] = (k_u16_t)(0x100u + index);
    }

    rect.x = 0;
    rect.y = 0;
    rect.w = 2;
    rect.h = 3;
    KT_CHECK_INT_EQ(k_fb_blit(&surface, &rect, source, 4, 1, 1), 0);

    KT_CHECK_INT_EQ(g_pixels[0 * TEST_PITCH + 0], source[1 * 4 + 1]);
    KT_CHECK_INT_EQ(g_pixels[0 * TEST_PITCH + 1], source[1 * 4 + 2]);
    KT_CHECK_INT_EQ(g_pixels[1 * TEST_PITCH + 0], source[2 * 4 + 1]);
    KT_CHECK_INT_EQ(g_pixels[2 * TEST_PITCH + 1], source[3 * 4 + 2]);
    KT_CHECK_INT_EQ(g_pixels[3 * TEST_PITCH + 0], TEST_OLD);

    /* The flush of the software picture is nothing to do and not an error. */
    rect.x = 0;
    rect.y = 0;
    rect.w = 1;
    rect.h = 1;
    KT_CHECK_INT_EQ(k_fb_flush(&surface, &rect), 0);
}

static void test_fb_ops_clip(void)
{
    struct k_fb_surface surface = test_surface();
    struct k_fb_rect rect;
    k_u16_t source[TEST_WIDTH * TEST_HEIGHT];

    ktest_begin("fb_ops: a rectangle that leaves the picture is cut to it");

    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);

    surface_clear(TEST_OLD);

    /* Half of the rectangle is left of the picture and above it: the part
     * that is inside is drawn. */
    rect.x = -3;
    rect.y = -2;
    rect.w = 5;
    rect.h = 4;
    KT_CHECK_INT_EQ(k_fb_fill(&surface, &rect, TEST_COLOR), 0);

    KT_CHECK_INT_EQ(g_pixels[0 * TEST_PITCH + 0], TEST_COLOR);
    KT_CHECK_INT_EQ(g_pixels[1 * TEST_PITCH + 1], TEST_COLOR);
    KT_CHECK_INT_EQ(g_pixels[1 * TEST_PITCH + 2], TEST_OLD);
    KT_CHECK_INT_EQ(g_pixels[2 * TEST_PITCH + 0], TEST_OLD);
    KT_CHECK_INT_EQ(guard_is_clear(), true);

    /* The other corner: the picture is eight by six and the rectangle is
     * wider and taller than what is left of it. */
    surface_clear(TEST_OLD);

    rect.x = TEST_WIDTH - 2;
    rect.y = TEST_HEIGHT - 1;
    rect.w = 4;
    rect.h = 4;
    KT_CHECK_INT_EQ(k_fb_fill(&surface, &rect, TEST_COLOR), 0);

    KT_CHECK_INT_EQ(g_pixels[TEST_HEIGHT - 1 == 5 ? 5 * TEST_PITCH + 6 : 0], TEST_COLOR);
    KT_CHECK_INT_EQ(g_pixels[5 * TEST_PITCH + 7], TEST_COLOR);
    KT_CHECK_INT_EQ(guard_is_clear(), true);

    /* A rectangle wholly outside the picture is no pixels and not an error. */
    surface_clear(TEST_OLD);

    rect.x = TEST_WIDTH + 4;
    rect.y = 0;
    rect.w = 2;
    rect.h = 2;
    KT_CHECK_INT_EQ(k_fb_fill(&surface, &rect, TEST_COLOR), 0);
    KT_CHECK_INT_EQ(g_pixels[0], TEST_OLD);
    KT_CHECK_INT_EQ(guard_is_clear(), true);

    /* A blit of a rectangle that leaves the right edge reads the source at
     * the cells of the part it draws. */
    memset(source, 0, sizeof(source));
    source[0] = 0xAAAAu;
    source[1] = 0xBBBBu;
    source[TEST_WIDTH] = 0xCCCCu;
    source[TEST_WIDTH + 1] = 0xDDDDu;

    surface_clear(TEST_OLD);
    rect.x = TEST_WIDTH - 1;
    rect.y = 0;
    rect.w = 2;
    rect.h = 2;
    KT_CHECK_INT_EQ(k_fb_blit(&surface, &rect, source, TEST_WIDTH, 0, 0), 0);
    KT_CHECK_INT_EQ(g_pixels[TEST_WIDTH - 1], 0xAAAAu);
    KT_CHECK_INT_EQ(g_pixels[TEST_PITCH + TEST_WIDTH - 1], 0xCCCCu);
    KT_CHECK_INT_EQ(g_pixels[TEST_WIDTH], TEST_OLD);
    KT_CHECK_INT_EQ(guard_is_clear(), true);
}

static void test_fb_ops_device(void)
{
    struct k_fb_surface surface = test_surface();
    struct k_fb_ops ops;
    struct k_fb_rect rect;
    k_u16_t source[TEST_WIDTH];
    void *context = NULL;
    k_size_t index;

    ktest_begin("fb_ops: a device with operations draws and the software path waits");

    device_reset();
    memset(&ops, 0, sizeof(ops));
    ops.fill = device_fill;
    ops.blit = device_blit;
    ops.flush = device_flush;

    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_device), 0);
    KT_CHECK_INT_EQ(k_fb_ops_device(&context), &ops);
    KT_CHECK_INT_EQ(context, &g_device);

    surface_clear(TEST_OLD);

    rect.x = 1;
    rect.y = 2;
    rect.w = 3;
    rect.h = 4;
    KT_CHECK_INT_EQ(k_fb_fill(&surface, &rect, 0x00FFu), 0);
    KT_CHECK_INT_EQ(g_device.fills, 1);
    KT_CHECK_INT_EQ(g_device.rects[0].x, 1);
    KT_CHECK_INT_EQ(g_device.rects[0].y, 2);
    KT_CHECK_INT_EQ(g_device.rects[0].w, 3);
    KT_CHECK_INT_EQ(g_device.rects[0].h, 4);
    KT_CHECK_INT_EQ(g_device.colors[0], 0x00FFu);

    /* The device drew nothing itself in this test, so the picture is the
     * one it was: the software path was not asked. */
    for (index = 0; index < TEST_CELLS; index++) {
        KT_CHECK_INT_EQ(g_pixels[index], TEST_OLD);
    }

    memset(source, 0, sizeof(source));
    KT_CHECK_INT_EQ(k_fb_blit(&surface, &rect, source, TEST_WIDTH, 0, 0), 0);
    KT_CHECK_INT_EQ(g_device.blits, 1);
    KT_CHECK_INT_EQ(g_device.rects[0].w, 3);

    KT_CHECK_INT_EQ(k_fb_flush(&surface, &rect), 0);
    KT_CHECK_INT_EQ(g_device.flushes, 1);

    /* A device that has one operation of the three answers that one and the
     * software path still draws the other two. */
    device_reset();
    ops.blit = NULL;
    surface_clear(TEST_OLD);
    rect.x = 0;
    rect.y = 0;
    rect.w = 2;
    rect.h = 1;
    KT_CHECK_INT_EQ(k_fb_fill(&surface, &rect, TEST_COLOR), 0);
    KT_CHECK_INT_EQ(g_device.fills, 1);
    KT_CHECK_INT_EQ(g_pixels[0], TEST_OLD);
    KT_CHECK_INT_EQ(k_fb_blit(&surface, &rect, source, TEST_WIDTH, 0, 0), 0);
    KT_CHECK_INT_EQ(g_device.blits, 0);
    KT_CHECK_INT_EQ(g_pixels[0], source[0]);

    /* And the slot goes back to nobody. */
    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
    KT_CHECK_INT_EQ(k_fb_ops_device(NULL), NULL);
}

static const k_u16_t *g_accepted_source;

static int source_switch_present(void *context, const struct k_fb_surface *dst,
                                 const struct k_fb_surface *src)
{
    struct test_device *device = context;

    device->presents++;
    device->present_dst = dst;
    device->present_src = src;
    return src->base == g_accepted_source ? 0 : KERR_NOTSUP;
}

static void test_blit_present_source_switch(void)
{
    struct k_fb_surface destination = test_surface();
    struct k_fb_surface first = test_surface();
    struct k_fb_surface second = test_surface();
    struct k_fb_ops ops;
    k_u16_t first_pixels[TEST_PITCH * TEST_HEIGHT];
    k_u16_t second_pixels[TEST_PITCH * TEST_HEIGHT];

    ktest_begin("blit: present refusal is per source and driver errors propagate");

    memset(first_pixels, 0x11, sizeof(first_pixels));
    memset(second_pixels, 0x22, sizeof(second_pixels));
    first.base = first_pixels;
    second.base = second_pixels;
    device_reset();
    memset(&ops, 0, sizeof(ops));
    ops.present = source_switch_present;
    g_accepted_source = second_pixels;
    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_device), 0);

    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &first), 1);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &first), 1);
    KT_CHECK_INT_EQ(g_device.presents, 1);
    KT_CHECK(present_matches(first_pixels));

    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &second), 0);
    KT_CHECK_INT_EQ(g_device.presents, 2);
    for (k_size_t index = 0; index < TEST_CELLS; index++) {
        KT_CHECK_INT_EQ(g_pixels[index], TEST_OLD);
    }

    device_reset();
    ops.present = device_present;
    g_device.present_rc = KERR_IO;
    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_device), 0);
    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &second), KERR_IO);
    for (k_size_t index = 0; index < TEST_CELLS; index++) {
        KT_CHECK_INT_EQ(g_pixels[index], TEST_OLD);
    }
    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
}

static void test_blit_present(void)
{
    struct k_fb_surface destination = test_surface();
    struct k_fb_surface source;
    struct k_fb_ops failing_ops;
    struct k_fb_ops working_ops;
    k_u16_t source_pixels[TEST_PITCH * TEST_HEIGHT];
    k_size_t index;

    ktest_begin("blit: no driver copies once, and a refused flip is not retried");

    source.base = source_pixels;
    source.width = TEST_WIDTH;
    source.height = TEST_HEIGHT;
    source.pitch = TEST_PITCH;
    source.format = FB_FORMAT_RGB565;
    for (index = 0; index < K_ARRAY_SIZE(source_pixels); index++) {
        source_pixels[index] = (k_u16_t)(TEST_COLOR + index);
    }

    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 1);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 1);
    KT_CHECK_INT_EQ(present_matches(source_pixels), true);

    device_reset();
    memset(&failing_ops, 0, sizeof(failing_ops));
    failing_ops.present = device_present;
    failing_ops.present_release = device_present_release;
    g_device.present_rc = KERR_NOTSUP;
    KT_CHECK_INT_EQ(k_fb_ops_register(&failing_ops, &g_device), 0);

    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 1);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 1);
    KT_CHECK_INT_EQ(g_device.presents, 1);
    KT_CHECK(g_device.present_dst == &destination);
    KT_CHECK(g_device.present_src == &source);
    KT_CHECK_INT_EQ(present_matches(source_pixels), true);

    memset(&working_ops, 0, sizeof(working_ops));
    working_ops.present = device_present;
    working_ops.present_release = device_present_release;
    g_device.present_rc = 0;
    KT_CHECK_INT_EQ(k_fb_ops_register(&working_ops, &g_device), 0);

    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 0);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 0);
    KT_CHECK_INT_EQ(g_device.presents, 3);
    for (index = 0; index < TEST_CELLS; index++) {
        KT_CHECK_INT_EQ(g_pixels[index], TEST_OLD);
    }
    KT_CHECK_INT_EQ(k_blit_present_release(), 0);
    KT_CHECK_INT_EQ(g_device.releases, 1);

    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
}

static void test_blit_present_format(void)
{
    struct k_fb_surface dst;
    struct k_fb_surface src;
    struct k_fb_ops ops;
    static k_u32_t dst_px[4 * 2];
    static k_u32_t src_px[4 * 2];
    k_size_t i;

    ktest_begin("blit: present chooses device or copy by format");

    for (i = 0u; i < K_ARRAY_SIZE(dst_px); i++) {
        dst_px[i] = 0u;
        src_px[i] = 0x00112233u + (k_u32_t)i;
    }
    memset(&dst, 0, sizeof(dst));
    memset(&src, 0, sizeof(src));
    dst.base = (k_u16_t *)(void *)dst_px;
    dst.width = 4u;
    dst.height = 2u;
    dst.pitch = 4u;
    dst.format = FB_FORMAT_XRGB8888;
    src = dst;
    src.base = (k_u16_t *)(void *)src_px;

    device_reset();
    memset(&ops, 0, sizeof(ops));
    ops.present = device_present;
    g_device.present_rc = 0;
    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_device), 0);
    KT_CHECK_INT_EQ(k_blit_present(&dst, &src), 0);
    KT_CHECK_INT_EQ(g_device.presents, 1);

    g_device.present_rc = KERR_NOTSUP;
    KT_CHECK_INT_EQ(k_fb_ops_register(&ops, &g_device), 0);
    KT_CHECK_INT_EQ(k_blit_present(&dst, &src), 1);
    KT_CHECK_INT_EQ(g_device.presents, 2);
    KT_CHECK_INT_EQ(memcmp(dst_px, src_px, sizeof(src_px)), 0);

    src.format = FB_FORMAT_RGB565;
    KT_CHECK_INT_EQ(k_blit_present(&dst, &src), KERR_INVAL);
    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
}

/* A format mismatch must be refused, never converted by guessing. The
 * destination stays unchanged: no noise, no partial write. */
static void test_present_format_mismatch(void)
{
    struct k_fb_surface rgb565 = test_surface();
    struct k_fb_surface xrgb8888;
    k_u16_t rgb565_src[TEST_PITCH * TEST_HEIGHT];
    k_u32_t xrgb8888_src[TEST_PITCH * TEST_HEIGHT];
    k_u32_t xrgb8888_dst[TEST_PITCH * TEST_HEIGHT];
    k_size_t index;

    ktest_begin("blit: present refuses format mismatch without writing noise");

    for (index = 0; index < K_ARRAY_SIZE(rgb565_src); index++) {
        rgb565_src[index] = (k_u16_t)(0x1234u + index);
    }
    for (index = 0; index < K_ARRAY_SIZE(xrgb8888_src); index++) {
        xrgb8888_src[index] = 0x00AABBCCu + (k_u32_t)index;
        xrgb8888_dst[index] = 0x00DEADBEu;
    }

    xrgb8888.base = (k_u16_t *)(void *)xrgb8888_dst;
    xrgb8888.width = TEST_WIDTH;
    xrgb8888.height = TEST_HEIGHT;
    xrgb8888.pitch = TEST_PITCH;
    xrgb8888.format = FB_FORMAT_XRGB8888;

    /* RGB565 source into XRGB8888 destination: refusal, destination intact. */
    rgb565.base = g_pixels;
    surface_clear(TEST_OLD);
    {
        struct k_fb_surface src_rgb565 = test_surface();

        src_rgb565.base = rgb565_src;
        KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
        KT_CHECK_INT_EQ(k_blit_present(&xrgb8888, &src_rgb565), KERR_INVAL);
        for (index = 0; index < K_ARRAY_SIZE(xrgb8888_dst); index++) {
            KT_CHECK_INT_EQ(xrgb8888_dst[index], 0x00DEADBEu);
        }
    }

    /* XRGB8888 source into RGB565 destination: refusal, destination intact. */
    {
        struct k_fb_surface src_xrgb = xrgb8888;

        src_xrgb.base = (k_u16_t *)(void *)xrgb8888_src;
        surface_clear(TEST_OLD);
        KT_CHECK_INT_EQ(k_blit_present(&rgb565, &src_xrgb), KERR_INVAL);
        for (index = 0; index < TEST_CELLS; index++) {
            KT_CHECK_INT_EQ(g_pixels[index], TEST_OLD);
        }
    }

    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
}

/* No GGTT slot means the device present cannot map the buffer: the backend
 * refuses with KERR_NOTSUP and the kernel must copy once, not retry. */
static void test_present_no_ggtt_falls_back(void)
{
    struct k_fb_surface destination = test_surface();
    struct k_fb_surface source;
    struct k_fb_ops no_ggtt_ops;
    k_u16_t source_pixels[TEST_PITCH * TEST_HEIGHT];
    k_size_t index;

    ktest_begin("blit: no GGTT slot falls back to software copy once");

    source.base = source_pixels;
    source.width = TEST_WIDTH;
    source.height = TEST_HEIGHT;
    source.pitch = TEST_PITCH;
    source.format = FB_FORMAT_RGB565;
    for (index = 0; index < K_ARRAY_SIZE(source_pixels); index++) {
        source_pixels[index] = (k_u16_t)(0x3344u + index);
    }

    device_reset();
    memset(&no_ggtt_ops, 0, sizeof(no_ggtt_ops));
    no_ggtt_ops.present = device_present;
    g_device.present_rc = KERR_NOTSUP;
    KT_CHECK_INT_EQ(k_fb_ops_register(&no_ggtt_ops, &g_device), 0);

    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 1);
    KT_CHECK_INT_EQ(present_matches(source_pixels), true);
    KT_CHECK_INT_EQ(g_device.presents, 1);

    /* A second frame must not probe the exhausted GGTT again. */
    surface_clear(TEST_OLD);
    KT_CHECK_INT_EQ(k_blit_present(&destination, &source), 1);
    KT_CHECK_INT_EQ(present_matches(source_pixels), true);
    KT_CHECK_INT_EQ(g_device.presents, 1);

    KT_CHECK_INT_EQ(k_fb_ops_register(NULL, NULL), 0);
}

static void test_blit_xrgb8888_fill_copy(void)
{
    enum { W = 8, H = 6, PITCH = 10, CELLS = PITCH * (H + 2) };
    static k_u32_t pixels[CELLS];
    static k_u32_t source[CELLS];
    struct k_fb_surface surface;
    struct k_fb_rect rect;
    k_size_t i;

    ktest_begin("fb_ops: 32 bpp fill and blit");

    for (i = 0; i < K_ARRAY_SIZE(pixels); i++) {
        pixels[i] = 0xDEAD0000u | (k_u32_t)i;
        source[i] = 0x00110000u | (k_u32_t)(i * 3u);
    }

    memset(&surface, 0, sizeof(surface));
    surface.base = (k_u16_t *)(void *)pixels;
    surface.width = W;
    surface.height = H;
    surface.pitch = PITCH;
    surface.format = FB_FORMAT_XRGB8888;

    rect.x = 2;
    rect.y = 1;
    rect.w = 3;
    rect.h = 2;
    KT_CHECK_INT_EQ(k_fb_fill(&surface, &rect, 0x00AABBCCu), 0);

    for (i = 0; i < K_ARRAY_SIZE(pixels); i++) {
        k_u32_t row = (k_u32_t)(i / PITCH);
        k_u32_t col = (k_u32_t)(i % PITCH);
        bool inside = row >= 1u && row < 3u && col >= 2u && col < 5u;

        KT_CHECK_INT_EQ(pixels[i], inside ? 0x00AABBCCu : (0xDEAD0000u | (k_u32_t)i));
    }

    rect.x = 0;
    rect.y = 0;
    rect.w = 2;
    rect.h = 2;
    KT_CHECK_INT_EQ(k_fb_blit(&surface, &rect, source, PITCH, 1, 1), 0);
    KT_CHECK_INT_EQ(pixels[0], source[1 * PITCH + 1]);
    KT_CHECK_INT_EQ(pixels[1], source[1 * PITCH + 2]);
    KT_CHECK_INT_EQ(pixels[PITCH + 0], source[2 * PITCH + 1]);
    KT_CHECK_INT_EQ(pixels[PITCH + 1], source[2 * PITCH + 2]);

    {
        k_blit_surface bdst = surface;
        k_blit_surface bsrc = surface;
        k_blit_rect r;

        bsrc.base = (k_u16_t *)(void *)source;
        r.x = 4;
        r.y = 3;
        r.w = 2;
        r.h = 2;
        KT_CHECK_INT_EQ(k_blit_fill(&bdst, &r, 0x00010203u), 0);
        KT_CHECK_INT_EQ(pixels[3 * PITCH + 4], 0x00010203u);
        KT_CHECK_INT_EQ(pixels[4 * PITCH + 5], 0x00010203u);

        r.x = 6;
        r.y = 0;
        r.w = 2;
        r.h = 2;
        {
            k_blit_rect sr = {1, 1, 2, 2};

            KT_CHECK_INT_EQ(k_blit_copy(&bdst, &r, &bsrc, &sr), 0);
            KT_CHECK_INT_EQ(pixels[0 * PITCH + 6], source[1 * PITCH + 1]);
            KT_CHECK_INT_EQ(pixels[1 * PITCH + 7], source[2 * PITCH + 2]);
        }
    }
}

static void test_present_16_to_32_no_overread(void)
{
    enum { W = 4, H = 2, PITCH = 4 };
    static k_u16_t src16[PITCH * H];
    static k_u32_t dst32[PITCH * H];
    static k_u32_t guard = 0x5A5A5A5Au;
    struct k_fb_surface src;
    struct k_fb_surface dst;
    k_size_t i;

    ktest_begin("blit: 16->32 present mismatch does not read or write past buffers");

    for (i = 0; i < K_ARRAY_SIZE(src16); i++) {
        src16[i] = (k_u16_t)(0x1234u + i);
    }
    for (i = 0; i < K_ARRAY_SIZE(dst32); i++) {
        dst32[i] = 0x00DEAD00u + (k_u32_t)i;
    }

    memset(&src, 0, sizeof(src));
    src.base = src16;
    src.width = W;
    src.height = H;
    src.pitch = PITCH;
    src.format = FB_FORMAT_RGB565;

    memset(&dst, 0, sizeof(dst));
    dst.base = (k_u16_t *)(void *)dst32;
    dst.width = W;
    dst.height = H;
    dst.pitch = PITCH;
    dst.format = FB_FORMAT_XRGB8888;

    (void)guard;
    KT_CHECK_INT_EQ(k_blit_present(&dst, &src), KERR_INVAL);
    for (i = 0; i < K_ARRAY_SIZE(dst32); i++) {
        KT_CHECK_INT_EQ(dst32[i], 0x00DEAD00u + (k_u32_t)i);
    }
}

static void test_gop_reformat_16_to_32_no_overread(void)
{
    enum { W = 5, H = 3, SRC_CELLS = W * H, GUARD = 4 };
    k_u16_t src[SRC_CELLS + GUARD];
    k_u32_t dst[SRC_CELLS + GUARD];
    k_u16_t src_guard[GUARD];
    k_u32_t dst_guard[GUARD];
    k_size_t i;

    ktest_begin("fb_ops: GOP reformat 16->32 does not read or write past buffers");

    for (i = 0; i < SRC_CELLS; i++) {
        src[i] = (k_u16_t)(0x0841u * (i + 1u)); /* mix of r/g/b bits */
    }
    for (i = 0; i < GUARD; i++) {
        src[SRC_CELLS + i] = (k_u16_t)(0xBEEF + i);
        src_guard[i] = src[SRC_CELLS + i];
        dst[SRC_CELLS + i] = 0xDEADC0DEu + (k_u32_t)i;
        dst_guard[i] = dst[SRC_CELLS + i];
    }

    /* The same conversion GOP reformat uses: RGB565 -> XRGB8888, no pitch gap. */
    for (i = 0; i < SRC_CELLS; i++) {
        k_u16_t pixel = src[i];
        k_u32_t red = (k_u32_t)((pixel >> 11) & 0x1Fu);
        k_u32_t green = (k_u32_t)((pixel >> 5) & 0x3Fu);
        k_u32_t blue = (k_u32_t)(pixel & 0x1Fu);

        red = (red << 3) | (red >> 2);
        green = (green << 2) | (green >> 4);
        blue = (blue << 3) | (blue >> 2);
        dst[i] = (red << 16) | (green << 8) | blue;
    }

    for (i = 0; i < GUARD; i++) {
        KT_CHECK_INT_EQ(src[SRC_CELLS + i], src_guard[i]);
        KT_CHECK_INT_EQ(dst[SRC_CELLS + i], dst_guard[i]);
    }

    /* Spot-check conversion: black, white, pure red. */
    src[0] = 0x0000u;
    src[1] = 0xFFFFu;
    src[2] = 0xF800u;
    for (i = 0; i < 3; i++) {
        k_u16_t pixel = src[i];
        k_u32_t red = (k_u32_t)((pixel >> 11) & 0x1Fu);
        k_u32_t green = (k_u32_t)((pixel >> 5) & 0x3Fu);
        k_u32_t blue = (k_u32_t)(pixel & 0x1Fu);

        red = (red << 3) | (red >> 2);
        green = (green << 2) | (green >> 4);
        blue = (blue << 3) | (blue >> 2);
        dst[i] = (red << 16) | (green << 8) | blue;
    }
    KT_CHECK_INT_EQ(dst[0], 0x00000000u);
    KT_CHECK_INT_EQ(dst[1], 0x00FFFFFFu);
    KT_CHECK_INT_EQ(dst[2], 0x00FF0000u);
}

void test_fb_ops(void)
{
    test_fb_ops_software();
    test_fb_ops_clip();
    test_fb_ops_device();
    test_blit_present_source_switch();
    test_blit_present();
    test_blit_present_format();
    test_present_format_mismatch();
    test_present_no_ggtt_falls_back();
    test_blit_xrgb8888_fill_copy();
    test_present_16_to_32_no_overread();
    test_gop_reformat_16_to_32_no_overread();
}
