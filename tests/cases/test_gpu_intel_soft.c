#include "tests/tests.h"
#include "ktest.h"

#include "gpu_intel_soft.h"
#include "kernel/errno.h"

static void test_soft_modeset_fill_copy(void)
{
    struct gpu_soft g;
    k_u32_t px = 0u;
    int rc;

    ktest_begin("gpu-intel-soft: modeset/fill/copy/readback");

    rc = gpu_intel_soft_probe(&g);
    KT_CHECK_INT_EQ(rc, 0);

    rc = gpu_intel_soft_modeset(&g, 1920u, 1080u, 32u);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)g.width, 1920);
    KT_CHECK_INT_EQ((int)g.height, 1080);
    KT_CHECK_INT_EQ((int)g.bpp, 32);

    /* Fill a 64x32 rect and verify corners. */
    rc = gpu_intel_soft_fill(&g, 10u, 20u, 64u, 32u, 0x00FF1122u);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&g, 10u, 20u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00FF1122u);
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&g, 73u, 51u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00FF1122u);
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&g, 9u, 20u, &px), 0);
    KT_CHECK_INT_EQ((int)px, 0);

    /* Copy to another place and verify source+dest. */
    rc = gpu_intel_soft_copy(&g, 10u, 20u, 200u, 100u, 64u, 32u);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&g, 200u, 100u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00FF1122u);
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&g, 263u, 131u, &px), 0);
    KT_CHECK_INT_EQ((int)px, (int)0x00FF1122u);
    /* Destination outside copied rect must stay black. */
    KT_CHECK_INT_EQ(gpu_intel_soft_read_pixel(&g, 199u, 100u, &px), 0);
    KT_CHECK_INT_EQ((int)px, 0);

    rc = gpu_intel_soft_present(&g);
    KT_CHECK_INT_EQ(rc, 0);
    rc = gpu_intel_soft_fence(&g);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ((int)g.fences, 1);

    gpu_intel_soft_release(&g);
    KT_CHECK(g.fb == NULL);
}

static void test_soft_rejects_bad_args(void)
{
    struct gpu_soft g;
    int rc;

    ktest_begin("gpu-intel-soft: rejects bad args");

    rc = gpu_intel_soft_probe(&g);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(gpu_intel_soft_modeset(&g, 0u, 1080u, 32u), KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_soft_modeset(&g, 1920u, 1080u, 16u), KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_soft_modeset(&g, 1920u, 1080u, 32u), 0);
    KT_CHECK_INT_EQ(gpu_intel_soft_fill(&g, 1900u, 0u, 64u, 10u, 0u), KERR_INVAL);
    KT_CHECK_INT_EQ(gpu_intel_soft_copy(&g, 0u, 0u, 1900u, 0u, 64u, 10u), KERR_INVAL);
    gpu_intel_soft_release(&g);
}

void test_gpu_intel_soft(void)
{
    test_soft_modeset_fill_copy();
    test_soft_rejects_bad_args();
}
