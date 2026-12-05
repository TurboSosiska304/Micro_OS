/*
 * Micro OS — framebuffer over a GGTT-mapped surface (Intel bring-up).
 *
 * The buffer lives in RAM (kmm) for the soft/host path; the GGTT mapping is
 * recorded so the same surface can be handed to the real plane later. Formats
 * match the plane formats we already decode (RGB565, XRGB8888).
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_FB_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_FB_H

#include "gpu_intel_ggtt.h"
#include "gpu_intel_soft.h"
#include "kernel/types.h"

#define GPU_INTEL_FB_FORMAT_RGB565 1u
#define GPU_INTEL_FB_FORMAT_XRGB8888 2u

struct gpu_intel_fbdev {
    k_u32_t width;
    k_u32_t height;
    k_u32_t stride_bytes;
    k_u32_t format; /* GPU_INTEL_FB_FORMAT_* */
    k_u8_t bpp;
    k_u32_t size_bytes;
    k_u8_t *pixels;
    /* Viewport origin (pan). */
    k_u32_t pan_x;
    k_u32_t pan_y;
    /* GGTT mapping (0 when not mapped / soft-only). */
    k_u32_t gtt_start;
    k_u32_t gtt_pages;
    bool owns_pixels;
};

k_u8_t gpu_intel_fb_bpp(k_u32_t format);
const char *gpu_intel_fb_format_name(k_u32_t format);

int gpu_intel_fb_alloc(struct gpu_intel_fbdev *fb, k_u32_t width, k_u32_t height, k_u32_t format);
void gpu_intel_fb_free(struct gpu_intel_fbdev *fb);

/* Pan the viewport. The visible window must stay inside the buffer. */
int gpu_intel_fb_pan(struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y);

int gpu_intel_fb_write_pixel(struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y, k_u32_t pixel);
int gpu_intel_fb_read_pixel(const struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y, k_u32_t *out);

int gpu_intel_fb_fill_rect(struct gpu_intel_fbdev *fb, k_u32_t x, k_u32_t y, k_u32_t w, k_u32_t h,
                           k_u32_t pixel);
int gpu_intel_fb_copy_rect(struct gpu_intel_fbdev *fb, k_u32_t sx, k_u32_t sy, k_u32_t dx,
                           k_u32_t dy, k_u32_t w, k_u32_t h);

/* Copy a full RGB565/XRGB8888 frame into a soft backend of matching size.
 * This is the "soft backend" seam used by the host smoke/test. */
int gpu_intel_fb_present_soft(const struct gpu_intel_fbdev *fb, struct gpu_soft *soft);

/* Blit a source buffer (same format/stride given) into the fb at dst.
 * Compatible with the ui_blit_frame seam: copies a rectangle of pixels. */
int gpu_intel_fb_blit(struct gpu_intel_fbdev *dst, k_u32_t dst_x, k_u32_t dst_y, const void *src,
                      k_u32_t src_stride_bytes, k_u32_t src_w, k_u32_t src_h, k_u32_t rect_w,
                      k_u32_t rect_h);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_FB_H */
