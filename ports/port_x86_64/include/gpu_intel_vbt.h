/*
 * Micro OS — VBT/OPREGION decoder for Intel panels (Gen9/KBL reference).
 *
 * Facts: VBT BDB block layout follows the Linux i915 VBT parser structure
 * (drivers/gpu/drm/i915/display/intel_vbt_defs.h, GPL-2.0, Linux v6.12) as
 * field-name reference; this code is written for Micro OS (MIT). EDID DTD
 * layout is the VESA EDID 1.4 timing descriptor (public spec). Numbers are
 * validated against the metal dump of this machine:
 *   autopilot/laptop/extra/debugfs/i915_vbt    (6144 bytes, BDB v212)
 *   autopilot/laptop/extra/debugfs/i915_opregion (8192 bytes)
 *
 * Where a field's semantic is not confirmed by PRM/metal, it is marked
 * TODO(PRM) and exposed as a raw value only.
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_VBT_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_VBT_H

#include "kernel/types.h"

#define GPU_INTEL_VBT_MAX_BLOCKS 64u

/* VBT header ("$VBT ..." signature, 20 bytes). */
struct gpu_intel_vbt_header {
    char signature[21]; /* NUL-terminated copy */
    k_u16_t version;
    k_u16_t header_size;
    k_u16_t vbt_size;
    k_u8_t checksum;
    k_u32_t bdb_offset;
    bool valid;
};

/* BDB header ("BIOS_DATA_BLOCK " signature). */
struct gpu_intel_bdb_header {
    char signature[17]; /* NUL-terminated copy */
    k_u16_t version;
    k_u16_t header_size;
    k_u16_t bdb_size;
    bool valid;
};

/* One BDB block location inside the VBT image. */
struct gpu_intel_bdb_block {
    k_u8_t id;
    k_u16_t size;
    k_u32_t offset; /* byte offset of block payload inside the VBT image */
};

/* A panel timing decoded from an EDID Detailed Timing Descriptor. */
struct gpu_intel_panel_timing {
    k_u32_t pixel_clock_khz;
    k_u16_t hactive;
    k_u16_t hblank;
    k_u16_t hsync_offset;
    k_u16_t hsync_pulse;
    k_u16_t vactive;
    k_u16_t vblank;
    k_u16_t vsync_offset;
    k_u16_t vsync_pulse;
    bool valid;
};

/* Backlight parameters (raw, partly semantic). */
struct gpu_intel_backlight {
    k_u8_t entry_size;          /* raw first byte of LFP backlight block */
    k_u16_t pwm_freq_hz_raw;    /* TODO(PRM): semantic of first u16 entry */
    k_u16_t min_brightness_raw; /* TODO(PRM): semantic */
    k_u32_t pwm_ctl2;           /* BLC_PWM_PCH_CTL2 reference from metal regs */
    bool present;
};

/* OPREGION header ("IntelGraphicsMem"). */
struct gpu_intel_opregion_header {
    char signature[17]; /* NUL-terminated copy */
    k_u32_t size_kb;
    k_u32_t version_raw; /* raw bytes at +0x14..0x17 as version string source */
    char version[16];    /* printable copy of version field */
    bool valid;
};

/* Aggregate result of decoding one VBT image. */
struct gpu_intel_vbt_info {
    struct gpu_intel_vbt_header vbt;
    struct gpu_intel_bdb_header bdb;
    struct gpu_intel_bdb_block blocks[GPU_INTEL_VBT_MAX_BLOCKS];
    k_u32_t block_count;
    struct gpu_intel_panel_timing panel;
    struct gpu_intel_backlight backlight;
};

/* Parse VBT + BDB headers and locate blocks. Returns 0 on success. */
int gpu_intel_vbt_parse(const k_u8_t *buf, k_size_t size, struct gpu_intel_vbt_info *out);

/* Find a BDB block by id; returns NULL when absent. */
const struct gpu_intel_bdb_block *gpu_intel_vbt_find_block(const struct gpu_intel_vbt_info *info,
                                                           k_u8_t id);

/* Decode the first EDID DTD in block 42 that yields a 1920x1080-class panel,
 * or the first valid DTD found. Returns true when a timing was decoded. */
bool gpu_intel_vbt_decode_panel_dtd(const k_u8_t *buf, k_size_t size,
                                    const struct gpu_intel_vbt_info *info,
                                    struct gpu_intel_panel_timing *out);

/* Decode raw backlight parameters from BDB block 43. */
bool gpu_intel_vbt_decode_backlight(const k_u8_t *buf, k_size_t size,
                                    const struct gpu_intel_vbt_info *info,
                                    struct gpu_intel_backlight *out);

/* Parse the OPREGION header. Returns 0 on success. */
int gpu_intel_opregion_parse(const k_u8_t *buf, k_size_t size,
                             struct gpu_intel_opregion_header *out);

/* Format a one-line summary (the test prints this). */
void gpu_intel_vbt_format_summary(const struct gpu_intel_vbt_info *info,
                                  const struct gpu_intel_opregion_header *op, char *out,
                                  k_size_t out_size);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_VBT_H */
