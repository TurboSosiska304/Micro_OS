/*
 * Micro OS — Intel-specific GPU details over the shared x86-64 GPU contract.
 *
 * Facts from drivers/gpu/drm/i915/i915_reg.h,
 * drivers/gpu/drm/i915/gt/intel_gtt.h and
 * drivers/gpu/drm/i915/display/skl_universal_plane.c (GPL-2.0, Linux v6.12);
 * code written here for Micro OS (MIT).
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_H

#include "gpu_intel_ggtt.h"
#include "port_x86_64_gpu.h"

/*
 * One uncached 16 MiB MMIO window above the other devices of the port. The
 * first 8 MiB holds registers; the second half is the gen8 GGTT alias. BAR2,
 * the 256 MiB graphics aperture, is mapped separately when a later stage needs
 * to access the pages behind those entries.
 */
#define PORT_X86_64_GPU_INTEL_VIRT (PORT_X86_64_KERNEL_BASE + 0x3B000000ull)

/* BAR2 is mapped write-combining only while a GGTT aperture test needs it. */
#define PORT_X86_64_GPU_INTEL_APERTURE_VIRT (PORT_X86_64_KERNEL_BASE + 0x3C000000ull)

/* Intel-only observations which do not belong in the shared vendor handshake. */
struct gpu_intel_info {
    struct gpu_info common;
    k_u16_t subsystem_vendor;
    k_u16_t subsystem_device;
    k_u8_t pipes;
    k_u8_t transcoders;
    k_u8_t ports;
    k_u32_t fuse_status;
    k_u32_t power_well_bios;
    k_u32_t power_well_driver;
    k_u32_t de_port_isr;
    k_u32_t de_misc_isr;
    k_u32_t edp_ctl;
    k_u8_t panel_pipe; /* 0xff when no active eDP timing was read */
    bool mmio_responded;
    bool display_ready;

    /* Read-only stage 1: the firmware-left primary plane and its GGTT frame. */
    k_u64_t gtt_aperture_base;
    k_u64_t gtt_aperture_size;
    k_u32_t plane_control;
    k_u32_t plane_stride;
    k_u32_t plane_surface;
    struct gpu_intel_fb framebuffer;
    bool framebuffer_known;
};

/* A supported PCI identity and the display topology known for that identity. */
struct gpu_intel_id {
    k_u16_t vendor;
    k_u16_t device;
    const char *name;
    k_u8_t display_gen;
    k_u8_t display_rel;
    k_u8_t pipes;
    k_u8_t transcoders;
    k_u8_t ports;
    k_u64_t mmio_size;
};

/* The identity table is deliberately testable without a PCI bus. */
const struct gpu_intel_id *gpu_intel_id_lookup(k_u16_t vendor, k_u16_t device);

/* The shared dispatcher supplies the PCI function and receives the common result. */
enum gpu_probe_result gpu_intel_probe(const struct port_x86_64_pci_device *pci,
                                      struct gpu_info *out);

/*
 * A GGTT slot is a mapping of a RAM surface at a fixed geometry. Reusing a
 * slot for the same base is safe only when the geometry is the same; the
 * physical pages are a separate question. Pure, so the host test can cover it.
 */
bool gpu_intel_slot_geometry_matches(k_u32_t width, k_u32_t height, k_u32_t pitch,
                                     k_u32_t src_width, k_u32_t src_height, k_u32_t src_pitch);

#ifdef MICRO_OS_HOST_TEST
void gpu_intel_test_flip_reset(void);
bool gpu_intel_test_slot_mapped(int slot_index);
k_u64_t gpu_intel_test_slot_base(int slot_index);
int gpu_intel_test_flip_active(void);
const char *gpu_intel_test_present_detail(void);
void gpu_intel_test_slots_describe(char *out, k_size_t out_size);
bool gpu_intel_test_slot_unmap(int slot_index);
k_u32_t gpu_intel_test_map_count(void);
void gpu_intel_test_slot_fake(int slot_index, k_u64_t base, k_u32_t gtt_start, k_u32_t pages);
void gpu_intel_test_slot_fake_non_identity(int slot_index, k_u64_t base, k_u32_t gtt_start,
                                           k_u32_t pages);
void gpu_intel_test_slot_set_active(int slot_index);
int gpu_intel_test_map_source(k_u64_t base);
void gpu_intel_test_mock_gtt_reset(k_u32_t pte_count);
int gpu_intel_test_map_present(k_u64_t base, k_u32_t width, k_u32_t height, k_u32_t pitch,
                               k_u8_t format, k_u32_t pte_count);
void gpu_intel_test_mock_gtt_clear(void);
#endif

/*
 * Render forcewake (Gen9). The dump shows 0xA188==0x00010001 and
 * 0xA278==0x00010001 on this Kaby Lake-R machine; request is bit 16, ack bit 0.
 * These are the values the metal gave us, not guessed names.
 */
#define GPU_INTEL_FORCEWAKE_RENDER 0xA188u
#define GPU_INTEL_FORCEWAKE_MEDIA 0xA278u
#define GPU_INTEL_FORCEWAKE_REQ_BIT 16u
#define GPU_INTEL_FORCEWAKE_ACK_BIT 0u

/* Raise render forcewake with a bounded wait. *ack_us receives the time it
 * took to see the ack (0 when already acked). Returns 0 on success, negative
 * KERR_* on honest refusal (no MMIO, timeout). */
int gpu_intel_forcewake_render(k_u32_t *ack_us);

/* The metal ring diagnostic: forcewake + (when the path is confirmed) a
 * batch that writes a scratch value through the GPU. Prints its own lines. */
int gpu_intel_ringtest(void);

/* Optional subcommands for the shared `gpu` command. */
int gpu_intel_command(int argc, char **argv);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_H */
