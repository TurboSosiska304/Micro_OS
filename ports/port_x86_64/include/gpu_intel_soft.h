/*
 * Micro OS — software Intel-GPU backend (CPU over RAM).
 *
 * Same API shape as the hardware path: probe, modeset, fill, copy, present,
 * fence. No MMIO, no hardware. Used by the QEMU soft smoke and by host tests
 * so the scene/copy/present logic is provable without a real GPU.
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_SOFT_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_SOFT_H

#include "kernel/types.h"

#define GPU_SOFT_MAX_W 1920u
#define GPU_SOFT_MAX_H 1080u
#define GPU_SOFT_MAX_BPP 32u

struct gpu_soft {
    k_u32_t width;
    k_u32_t height;
    k_u32_t pitch; /* bytes */
    k_u8_t bpp;    /* 32 only for this backend */
    bool ready;
    k_u8_t *fb;
    k_u32_t fb_bytes;
    k_u32_t fences;
};

int gpu_intel_soft_probe(struct gpu_soft *g);
int gpu_intel_soft_modeset(struct gpu_soft *g, k_u32_t width, k_u32_t height, k_u8_t bpp);
int gpu_intel_soft_fill(struct gpu_soft *g, k_u32_t x, k_u32_t y, k_u32_t w, k_u32_t h,
                        k_u32_t pixel);
int gpu_intel_soft_copy(struct gpu_soft *g, k_u32_t sx, k_u32_t sy, k_u32_t dx, k_u32_t dy,
                        k_u32_t w, k_u32_t h);
int gpu_intel_soft_present(const struct gpu_soft *g);
int gpu_intel_soft_fence(struct gpu_soft *g);
int gpu_intel_soft_read_pixel(const struct gpu_soft *g, k_u32_t x, k_u32_t y, k_u32_t *out);
void gpu_intel_soft_release(struct gpu_soft *g);

/* Runs modeset/fill/copy/readback on CPU backend and prints PASS/FAIL. */
int gpu_intel_soft_selftest(void);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_SOFT_H */
