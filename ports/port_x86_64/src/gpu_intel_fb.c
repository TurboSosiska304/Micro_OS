/*
 * Micro OS — framebuffer over a GGTT-mapped surface.
 *
 * RAM-backed for the soft/host path; GGTT address is recorded for the real
 * plane hand-off. No MMIO writes here.
 */
#include "gpu_intel_fb.h"

#include "kernel/errno.h"
#include "kernel/kmm.h"

#include <string.h>

k_u8_t gpu_intel_fb_bpp(k_u32_t format)
{
    switch (format) {
    case GPU_INTEL_FB_FORMAT_RGB565:
        return 16u;
    case GPU_INTEL_FB_FORMAT_XRGB8888:
        return 32u;
    default:
        return 0u;
    }
}

const char *gpu_intel_fb_format_name(k_u32_t format)
{
    switch (format) {
    case GPU_INTEL_FB_FORMAT_RGB565:
        return "RGB565";
    case GPU_INTEL_FB_FORMAT_XRGB8888:
        return "XRGB8888";
    default:
        return "unknown";
    }
}

int gpu_intel_fb_alloc(struct gpu_intel_fbdev *fb, k_u32_t width, k_u32_t height, k_u32_t format)
{
    k_u8_t bpp;
    k_u32_t stride;
    k_u32_t size;
    k_u8_t *pixels;

    if (fb == NULL || width == 0u || height == 0u) {
        return KERR_INVAL;
    }
    bpp = gpu_intel_fb_bpp(format);
    if (bpp == 0u) {
        return KERR_INVAL;
    }
    stride = width * (k_u32_t)(bpp / 8u);
    if (stride / (k_u32_t)(bpp / 8u) != width) {
        return KERR_INVAL;
    }
    size = stride * height;
    if (height != 0u && size / height != stride) {
        return KERR_INVAL;
    }

    pixels = (k_u8_t *)kmm_alloc((k_size_t)size, KMM_PRIORITY_KERNEL);
    if (pixels == NULL) {
        return KERR_NOMEM;
    }
    memset(pixels, 0, (size_t)size);

    memset(fb, 0, sizeof(*fb));
    fb->width = width;
    fb->height = height;
    fb->stride_bytes = stride;
    fb->format = format;
    fb->bpp = bpp;
    fb->size_bytes = size;
    fb->pixels = pixels;
    fb->owns_pixels = true;
    return 0;
}

void gpu_intel_fb_free(struct gpu_intel_fbdev *fb)
{
    if (fb == NULL) {
        return;
    }
    if (fb->owns_pixels && fb->pixels != NULL) {
        kmm_free(fb->pixels);
    }
    memset(fb, 0, sizeof(*fb));
}

static bool fb_clip(const struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y, k_u32_t w, k_u32_t h)
{
    if (fb == NULL || fb->pixels == NULL) {
        return false;
    }
    if (w == 0u || h == 0u) {
        return false;
    }
    if (x >= fb->width || y >= fb->height) {
        return false;
    }
    if (w > fb->width - x || h > fb->height - y) {
        return false;
    }
    return true;
}

int gpu_intel_fb_pan(struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y)
{
    if (fb == NULL || fb->pixels == NULL) {
        return KERR_INVAL;
    }
    /* Viewport origin must leave at least one pixel visible. */
    if (x >= fb->width || y >= fb->height) {
        return KERR_INVAL;
    }
    fb->pan_x = x;
    fb->pan_y = y;
    return 0;
}

static k_u32_t fb_off(const struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y)
{
    return y * fb->stride_bytes + x * (k_u32_t)(fb->bpp / 8u);
}

int gpu_intel_fb_write_pixel(struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y, k_u32_t pixel)
{
    k_u32_t off;

    if (!fb_clip(fb, x, y, 1u, 1u)) {
        return KERR_INVAL;
    }
    off = fb_off(fb, x, y);
    if (fb->format == GPU_INTEL_FB_FORMAT_RGB565) {
        fb->pixels[off + 0u] = (k_u8_t)(pixel & 0xFFu);
        fb->pixels[off + 1u] = (k_u8_t)((pixel >> 8) & 0xFFu);
    } else {
        fb->pixels[off + 0u] = (k_u8_t)(pixel & 0xFFu);
        fb->pixels[off + 1u] = (k_u8_t)((pixel >> 8) & 0xFFu);
        fb->pixels[off + 2u] = (k_u8_t)((pixel >> 16) & 0xFFu);
        fb->pixels[off + 3u] = (k_u8_t)((pixel >> 24) & 0xFFu);
    }
    return 0;
}

int gpu_intel_fb_read_pixel(const struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y, k_u32_t *out)
{
    k_u32_t off;

    if (out == NULL || !fb_clip(fb, x, y, 1u, 1u)) {
        return KERR_INVAL;
    }
    off = fb_off(fb, x, y);
    if (fb->format == GPU_INTEL_FB_FORMAT_RGB565) {
        *out = (k_u32_t)fb->pixels[off] | ((k_u32_t)fb->pixels[off + 1u] << 8);
    } else {
        *out = (k_u32_t)fb->pixels[off] | ((k_u32_t)fb->pixels[off + 1u] << 8) |
               ((k_u32_t)fb->pixels[off + 2u] << 16) | ((k_u32_t)fb->pixels[off + 3u] << 24);
    }
    return 0;
}

int gpu_intel_fb_fill_rect(struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y, k_u32_t w, k_u32_t h,
                           k_u32_t pixel)
{
    k_u32_t row;
    k_u32_t col;

    if (!fb_clip(fb, x, y, w, h)) {
        return KERR_INVAL;
    }
    for (row = 0; row < h; row++) {
        for (col = 0; col < w; col++) {
            k_u32_t off = fb_off(fb, x + col, y + row);

            if (fb->format == GPU_INTEL_FB_FORMAT_RGB565) {
                fb->pixels[off + 0u] = (k_u8_t)(pixel & 0xFFu);
                fb->pixels[off + 1u] = (k_u8_t)((pixel >> 8) & 0xFFu);
            } else {
                fb->pixels[off + 0u] = (k_u8_t)(pixel & 0xFFu);
                fb->pixels[off + 1u] = (k_u8_t)((pixel >> 8) & 0xFFu);
                fb->pixels[off + 2u] = (k_u8_t)((pixel >> 16) & 0xFFu);
                fb->pixels[off + 3u] = (k_u8_t)((pixel >> 24) & 0xFFu);
            }
        }
    }
    return 0;
}

int gpu_intel_fb_copy_rect(struct gpu_intel_fbdev *fb, k_u32_t sx, k_u32_t sy, k_u32_t dx,
                           k_u32_t dy, k_u32_t w, k_u32_t h)
{
    k_u32_t row;

    if (!fb_clip(fb, sx, sy, w, h) || !fb_clip(fb, dx, dy, w, h)) {
        return KERR_INVAL;
    }
    if (fb->bpp != 16u && fb->bpp != 32u) {
        return KERR_INVAL;
    }

    /* Memmove semantics for overlap, row by row. */
    if (dy > sy) {
        for (row = h; row > 0u; row--) {
            k_u32_t r = row - 1u;
            k_u8_t *dstp = fb->pixels + fb_off(fb, dx, dy + r);
            k_u8_t *srcp = fb->pixels + fb_off(fb, sx, sy + r);

            memmove(dstp, srcp, (size_t)w * (size_t)(fb->bpp / 8u));
        }
    } else {
        for (row = 0; row < h; row++) {
            k_u8_t *dstp = fb->pixels + fb_off(fb, dx, dy + row);
            k_u8_t *srcp = fb->pixels + fb_off(fb, sx, sy + row);

            memmove(dstp, srcp, (size_t)w * (size_t)(fb->bpp / 8u));
        }
    }
    return 0;
}

int gpu_intel_fb_present_soft(const struct gpu_intel_fbdev *fb, struct gpu_soft *soft)
{
    k_u32_t row;
    k_u32_t avail_w;
    k_u32_t avail_h;

    if (fb == NULL || fb->pixels == NULL || soft == NULL || !soft->ready || soft->fb == NULL) {
        return KERR_INVAL;
    }
    /* Soft backend is XRGB8888 32bpp in this tree. */
    if (soft->bpp != 32u) {
        return KERR_NOTSUP;
    }
    if (fb->pan_x >= fb->width || fb->pan_y >= fb->height) {
        return KERR_INVAL;
    }
    avail_w = fb->width - fb->pan_x;
    avail_h = fb->height - fb->pan_y;
    if (avail_w > soft->width) {
        avail_w = soft->width;
    }
    if (avail_h > soft->height) {
        avail_h = soft->height;
    }

    for (row = 0; row < avail_h; row++) {
        k_u32_t col;

        for (col = 0; col < avail_w; col++) {
            k_u32_t px = 0u;
            k_u32_t off_soft = (row * soft->pitch) + col * 4u;

            (void)gpu_intel_fb_read_pixel(fb, fb->pan_x + col, fb->pan_y + row, &px);
            if (fb->format == GPU_INTEL_FB_FORMAT_RGB565) {
                /* Expand RGB565 to XRGB8888. */
                k_u32_t r = (px >> 11) & 0x1Fu;
                k_u32_t g = (px >> 5) & 0x3Fu;
                k_u32_t b = px & 0x1Fu;

                r = (r << 3) | (r >> 2);
                g = (g << 2) | (g >> 4);
                b = (b << 3) | (b >> 2);
                px = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
            soft->fb[off_soft + 0u] = (k_u8_t)(px & 0xFFu);
            soft->fb[off_soft + 1u] = (k_u8_t)((px >> 8) & 0xFFu);
            soft->fb[off_soft + 2u] = (k_u8_t)((px >> 16) & 0xFFu);
            soft->fb[off_soft + 3u] = (k_u8_t)((px >> 24) & 0xFFu);
        }
    }
    return 0;
}

int gpu_intel_fb_blit(struct gpu_intel_fbdev *dst, k_u32_t dst_x, k_u32_t dst_y, const void *src,
                      k_u32_t src_stride_bytes, k_u32_t src_w, k_u32_t src_h, k_u32_t rect_w,
                      k_u32_t rect_h)
{
    k_u32_t row;
    k_u32_t bpp;
    const k_u8_t *s = (const k_u8_t *)src;

    if (dst == NULL || src == NULL) {
        return KERR_INVAL;
    }
    if (!fb_clip(dst, dst_x, dst_y, rect_w, rect_h)) {
        return KERR_INVAL;
    }
    if (rect_w > src_w || rect_h > src_h) {
        return KERR_INVAL;
    }
    bpp = (k_u32_t)(dst->bpp / 8u);
    if (src_stride_bytes < src_w * bpp) {
        return KERR_INVAL;
    }
    for (row = 0; row < rect_h; row++) {
        k_u8_t *dp = dst->pixels + fb_off(dst, dst_x, dst_y + row);
        const k_u8_t *sp = s + (row * src_stride_bytes);

        memcpy(dp, sp, (size_t)rect_w * (size_t)bpp);
    }
    return 0;
}
