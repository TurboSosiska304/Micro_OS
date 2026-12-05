#include "gpu_intel_soft.h"

#include "kernel/errno.h"
#include "kernel/kmm.h"

#include <string.h>

static bool gpu_soft_clip(const struct gpu_soft *g, k_u32_t x, k_u32_t y, k_u32_t w, k_u32_t h)
{
    if (g == NULL || !g->ready || g->fb == NULL) {
        return false;
    }
    if (w == 0u || h == 0u) {
        return false;
    }
    if (x >= g->width || y >= g->height) {
        return false;
    }
    if (w > g->width - x || h > g->height - y) {
        return false;
    }
    return true;
}

int gpu_intel_soft_probe(struct gpu_soft *g)
{
    if (g == NULL) {
        return KERR_INVAL;
    }
    memset(g, 0, sizeof(*g));
    return 0;
}

int gpu_intel_soft_modeset(struct gpu_soft *g, k_u32_t width, k_u32_t height, k_u8_t bpp)
{
    k_u32_t pitch;
    k_u32_t bytes;
    k_u8_t *fb;

    if (g == NULL || width == 0u || height == 0u) {
        return KERR_INVAL;
    }
    if (width > GPU_SOFT_MAX_W || height > GPU_SOFT_MAX_H || bpp != 32u) {
        return KERR_INVAL;
    }
    pitch = width * 4u;
    if (pitch / 4u != width) {
        return KERR_INVAL;
    }
    bytes = pitch * height;
    if (bytes / height != pitch) {
        return KERR_INVAL;
    }

    fb = (k_u8_t *)kmm_alloc((k_size_t)bytes, KMM_PRIORITY_KERNEL);
    if (fb == NULL) {
        return KERR_NOMEM;
    }
    memset(fb, 0, (size_t)bytes);

    if (g->fb != NULL) {
        kmm_free(g->fb);
    }
    g->fb = fb;
    g->fb_bytes = bytes;
    g->width = width;
    g->height = height;
    g->pitch = pitch;
    g->bpp = bpp;
    g->ready = true;
    g->fences = 0u;
    return 0;
}

int gpu_intel_soft_fill(struct gpu_soft *g, k_u32_t x, k_u32_t y, k_u32_t w, k_u32_t h,
                        k_u32_t pixel)
{
    k_u32_t row;
    k_u32_t col;

    if (!gpu_soft_clip(g, x, y, w, h)) {
        return KERR_INVAL;
    }
    for (row = 0u; row < h; row++) {
        k_u32_t *line = (k_u32_t *)(void *)(g->fb + (size_t)(y + row) * g->pitch);
        for (col = 0u; col < w; col++) {
            line[x + col] = pixel;
        }
    }
    return 0;
}

int gpu_intel_soft_copy(struct gpu_soft *g, k_u32_t sx, k_u32_t sy, k_u32_t dx, k_u32_t dy,
                        k_u32_t w, k_u32_t h)
{
    k_u32_t row;

    if (!gpu_soft_clip(g, sx, sy, w, h) || !gpu_soft_clip(g, dx, dy, w, h)) {
        return KERR_INVAL;
    }
    /* Memmove semantics for overlap, line by line. */
    if (dy > sy) {
        for (row = h; row > 0u; row--) {
            k_u32_t *src = (k_u32_t *)(void *)(g->fb + (size_t)(sy + row - 1u) * g->pitch);
            k_u32_t *dst = (k_u32_t *)(void *)(g->fb + (size_t)(dy + row - 1u) * g->pitch);
            memmove(&dst[dx], &src[sx], (size_t)w * sizeof(k_u32_t));
        }
    } else {
        for (row = 0u; row < h; row++) {
            k_u32_t *src = (k_u32_t *)(void *)(g->fb + (size_t)(sy + row) * g->pitch);
            k_u32_t *dst = (k_u32_t *)(void *)(g->fb + (size_t)(dy + row) * g->pitch);
            memmove(&dst[dx], &src[sx], (size_t)w * sizeof(k_u32_t));
        }
    }
    return 0;
}

int gpu_intel_soft_present(const struct gpu_soft *g)
{
    if (g == NULL || !g->ready || g->fb == NULL) {
        return KERR_INVAL;
    }
    /* Software backend: the buffer is already the presented image. */
    return 0;
}

int gpu_intel_soft_fence(struct gpu_soft *g)
{
    if (g == NULL || !g->ready) {
        return KERR_INVAL;
    }
    g->fences++;
    return 0;
}

int gpu_intel_soft_read_pixel(const struct gpu_soft *g, k_u32_t x, k_u32_t y, k_u32_t *out)
{
    const k_u32_t *line;

    if (out == NULL) {
        return KERR_INVAL;
    }
    *out = 0u;
    if (g == NULL || !g->ready || g->fb == NULL) {
        return KERR_INVAL;
    }
    if (x >= g->width || y >= g->height) {
        return KERR_INVAL;
    }
    line = (const k_u32_t *)(const void *)(g->fb + (size_t)y * g->pitch);
    *out = line[x];
    return 0;
}

void gpu_intel_soft_release(struct gpu_soft *g)
{
    if (g == NULL) {
        return;
    }
    if (g->fb != NULL) {
        kmm_free(g->fb);
    }
    memset(g, 0, sizeof(*g));
}

#include "kshell/kshell.h"

int gpu_intel_soft_selftest(void)
{
    struct gpu_soft g;
    k_u32_t px = 0u;
    int rc;

    rc = gpu_intel_soft_probe(&g);
    if (rc != 0) {
        kshell_printf("gpu-soft: probe failed rc=%d\n", rc);
        return rc;
    }
    rc = gpu_intel_soft_modeset(&g, 1920u, 1080u, 32u);
    if (rc != 0) {
        kshell_printf("gpu-soft: modeset failed rc=%d\n", rc);
        return rc;
    }
    rc = gpu_intel_soft_fill(&g, 0u, 0u, 64u, 32u, 0x00AABBCCu);
    if (rc != 0) {
        gpu_intel_soft_release(&g);
        kshell_printf("gpu-soft: fill failed rc=%d\n", rc);
        return rc;
    }
    rc = gpu_intel_soft_copy(&g, 0u, 0u, 100u, 50u, 64u, 32u);
    if (rc != 0) {
        gpu_intel_soft_release(&g);
        kshell_printf("gpu-soft: copy failed rc=%d\n", rc);
        return rc;
    }
    rc = gpu_intel_soft_fence(&g);
    if (rc != 0) {
        gpu_intel_soft_release(&g);
        kshell_printf("gpu-soft: fence failed rc=%d\n", rc);
        return rc;
    }
    rc = gpu_intel_soft_read_pixel(&g, 100u, 50u, &px);
    if (rc != 0 || px != 0x00AABBCCu) {
        kshell_printf("gpu-soft: pixel mismatch got=0x%x want=0x00aabbcc rc=%d\n", (unsigned)px,
                      rc);
        gpu_intel_soft_release(&g);
        return KERR_FAULT;
    }
    rc = gpu_intel_soft_read_pixel(&g, 163u, 81u, &px);
    if (rc != 0 || px != 0x00AABBCCu) {
        kshell_printf("gpu-soft: pixel mismatch corner got=0x%x want=0x00aabbcc rc=%d\n",
                      (unsigned)px, rc);
        gpu_intel_soft_release(&g);
        return KERR_FAULT;
    }
    rc = gpu_intel_soft_present(&g);
    gpu_intel_soft_release(&g);
    if (rc != 0) {
        kshell_printf("gpu-soft: present failed rc=%d\n", rc);
        return rc;
    }
    kshell_printf("gpu-soft: PASS modeset 1920x1080 fill copy fence present\n");
    return 0;
}
