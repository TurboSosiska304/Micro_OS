/*
 * Micro OS — framebuffer over GGTT (soft-backed) test.
 */
#include "tests/tests.h"
#include "ktest.h"

#include "gpu_intel_fb.h"
#include "gpu_intel_soft.h"
#include "kernel/errno.h"

static void test_fb_fill_copy_pan_soft(void)
{
    struct gpu_intel_fbdev fb;
    struct gpu_soft soft;
    k_u32_t px = 0u;
    int rc;

    ktest_begin("gpu-intel-fb: fill/copy/pan via soft backend");

    rc = gpu_intel_fb_alloc(&fb, 128u, 64u, GPU_INTEL_FB_FORMAT_XRGB8888);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)fb.bpp, 32);
    KT_CHECK_INT_EQ((int)fb.stride_bytes, 512);

    /* Fill and read back. */
    rc = gpu_intel_fb_fill_rect(&fb, 4u, 4u, 16u, 8u, 0x00AABBCCu);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(gpu_intel_fb_read_pixel(&fb, 4u, 4u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00AABBCCu);
    KT_CHECK_INT_EQ(gpu_intel_fb_read_pixel(&fb, 19u, 11u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00AABBCCu);
    KT_CHECK_INT_EQ(gpu_intel_fb_read_pixel(&fb, 3u, 4u, &px), 0);
    KT_CHECK_INT_EQ((int)px, 0);

    /* Copy. */
    rc = gpu_intel_fb_copy_rect(&fb, 4u, 4u, 40u, 20u, 16u, 8u);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(gpu_intel_fb_read_pixel(&fb, 40u, 20u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00AABBCCu);
    KT_CHECK_INT_EQ(gpu_intel_fb_read_pixel(&fb, 55u, 27u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00AABBCCu);

    /* Pan and present into soft backend. */
    rc = gpu_intel_fb_pan(&fb, 40u, 20u);
    KT_CHECK_INT_EQ(rc, 0);

    rc = gpu_intel_soft_probe(&soft);
    KT_CHECK_INT_EQ(rc, 0);
    rc = gpu_intel_soft_modeset(&soft, 64u, 32u, 32u);
    KT_CHECK_INT_EQ(rc, 0);

    rc = gpu_intel_fb_present_soft(&fb, &soft);
    KT_CHECK_INT_EQ(rc, 0);

    /* Pan origin (40,20) had the copied pixel -> appears at (0,0) in soft. */
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&soft, 0u, 0u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00AABBCCu);
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&soft, 15u, 7u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00AABBCCu);

    gpu_intel_soft_release(&soft);
    gpu_intel_fb_free(&fb);
    KT_CHECK(fb.pixels == NULL);
}

static void test_fb_rgb565_and_blit(void)
{
    struct gpu_intel_fbdev fb;
    k_u16_t src[4] = {0xF800u, 0x07E0u, 0x001Fu, 0xFFFFu}; /* R,G,B,W */
    k_u32_t px = 0u;
    int rc;

    ktest_begin("gpu-intel-fb: rgb565 blit/readback");

    rc = gpu_intel_fb_alloc(&fb, 16u, 8u, GPU_INTEL_FB_FORMAT_RGB565);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)fb.bpp, 16);

    rc = gpu_intel_fb_blit(&fb, 2u, 1u, src, 4u * 2u, 4u, 1u, 4u, 1u);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(gpu_intel_fb_read_pixel(&fb, 2u, 1u, &px), 0);
    KT_CHECK_INT_EQ((int)px, 0xF800);
    KT_CHECK_INT_EQ(gpu_intel_fb_read_pixel(&fb, 5u, 1u, &px), 0);
    KT_CHECK_INT_EQ((int)px, 0xFFFF);

    gpu_intel_fb_free(&fb);
}

static void test_fb_rejects_bad_args(void)
{
    struct gpu_intel_fbdev fb;

    ktest_begin("gpu-intel-fb: rejects bad args");

    KT_CHECK_INT_EQ(gpu_intel_fb_alloc(NULL, 10u, 10u, GPU_INTEL_FB_FORMAT_XRGB8888), KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_fb_alloc(&fb, 0u, 10u, GPU_INTEL_FB_FORMAT_XRGB8888), KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_fb_alloc(&fb, 10u, 10u, 99u), KERR_INVAL);
}

void test_gpu_intel_fb(void)
{
    test_fb_fill_copy_pan_soft();
    test_fb_rgb565_and_blit();
    test_fb_rejects_bad_args();
}
