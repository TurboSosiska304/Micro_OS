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
void gpu_intel_test_set_mmio(volatile k_u32_t *regs);
void gpu_intel_test_clear_mmio(void);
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
int gpu_intel_forcewake_media(k_u32_t *ack_us);

/*
 * Engine selection for Gen8 execlists submission. The engine is chosen by the
 * EXECLIST_SUBMITPORT MMIO address (not by a field in the context descriptor);
 * the LRC image layout is the same, the ring/MMIO registers differ.
 *
 * Register facts from i915 intel_engine_regs.h (GPL-2.0, Linux v6.12):
 *   RING_TAIL(base)=base+0x30, RING_HEAD=+0x34, RING_START=+0x38,
 *   RING_CTL=+0x3C, RING_HWS_PGA=+0x80, RING_MI_MODE=+0x9C,
 *   RING_EXECLIST_STATUS(base)=base+0x234, EXECLIST_SUBMITPORT=base+0x230.
 * Base addresses (Gen8/Gen9): RCS/Render 0x2000, BCS/Blitter 0x22000
 * (intel_engine_regs.h: RENDER_RING_BASE/BLT_RING_BASE; PRM Vol2c registers
 * EXECLIST_SUBMITPORT_RCSUNIT 0x2230h, EXECLIST_SUBMITPORT_BCSUNIT 0x22230h).
 *
 * The metal dump of this Kaby Lake-R (8086:5917, rev 07) confirms:
 *   RCS 0x2030/34/38/3C = 0x988/0x988/0xffffc000/0x00000000 (RING_CTL off)
 *   BCS 0x12030/34/38/3C = 0x88/0x88/0xfffe0000/0x00000000 (RING_CTL off)
 * The BCS offsets in that dump are written as 0x12030 in the problem text;
 * i915/PRM place BCS ring at 0x22000+0x30. We use the i915/PRM-confirmed
 * 0x22000 base and cite it; the key fact is RING_CTL==0 (execlists), which
 * both addresses agree on.
 */
enum gpu_intel_engine_id {
    GPU_INTEL_ENGINE_RCS = 0, /* render */
    GPU_INTEL_ENGINE_BCS = 1, /* blitter */
};

struct gpu_intel_engine_regs {
    const char *name;
    k_u32_t ring_base; /* MMIO base, e.g. 0x2000 RCS, 0x22000 BCS */
    k_u32_t execlist_submitport;
    k_u32_t execlist_status;
};

/* The two engines this strip knows about. Pure data, testable on host. */
const struct gpu_intel_engine_regs *gpu_intel_engine(enum gpu_intel_engine_id id);

/* The metal ring diagnostic: forcewake + (when the path is confirmed) a
 * batch that writes a scratch value through the GPU. Prints its own lines. */
int gpu_intel_ringtest(void);

/* Blitter ring diagnostic: XY_COLOR_BLT fill + MI_STORE_DATA_IMM fence. */
int gpu_intel_ringtest_blit(void);

/* Read-only register diagnostic: device, forcewake, rings, GGTT/plane state. */
int gpu_intel_ringtest_info(void);

/*
 * XY_COLOR_BLT (Gen8/Gen9, BCS). Opcode facts from i915 intel_gpu_commands.h
 * (GPL-2.0, Linux v6.12): XY_COLOR_BLT_CMD = 2<<29 | 0x50<<22; length field is
 * bits 0-7 = dword count minus 2, so 6 dwords => length 4. Write masks in DW0:
 * WRITE_RGB bit 20, WRITE_ALPHA bit 21 (i915: BLT_WRITE_RGB/BLT_WRITE_A).
 *
 * Dword layout (i915 simple blitter / PRM Vol1 Part5 SNB BLT field defs,
 * carried forward; Gen8 uses 64-bit addresses but a GGTT-offset dword is
 * accepted when the high dword is 0 in the legacy 6-dword form we use here):
 *   DW0: BR00 - opcode(31:29 client,28:22 op,21:20 write,7:0 len-2)
 *   DW1: BR13 - 31 solid-pattern? 30 clip 25:24 color-depth 23:16 ROP 15:0 pitch
 *   DW2: BR22 - 31:16 dst Y1 15:0 dst X1
 *   DW3: BR23 - 31:16 dst Y2 15:0 dst X2 (exclusive)
 *   DW4: BR09 - destination GGTT/base address (low 32 bits)
 *   DW5: BR16 - solid color
 *
 * Field provenance (the problem asked for BR13/BR22/BR23/BR09; PRM names):
 *   BR13 "BLT Raster OP, Control, and Destination Pitch" (SNB PRM Vol1 Pt5
 *         1.10.9; BDW PRM Vol10 BR13): pitch[15:0], ROP/raster-op[23:16],
 *         color depth[25:24] (00 8bpp, 01 565, 10 1555, 11 32bpp), byte mask
 *         and other control bits above. The problem text labels "rop" as BR09;
 *         PRM names BR09 as Destination Address (1.10.6) - ROP lives in BR13.
 *         TODO(PRM): confirm Gen8/KBL BR13 bit positions against KBL PRM Vol10
 *         Copy Engine; the SNB/BDW field positions above match i915 usage.
 *   BR22 dst X1/Y1, BR23 dst X2/Y2: coordinate dwords in XY_COLOR_BLT layout
 *         (SNB PRM 1.9.8/command layout; i915simple i915_blit.c). TODO(PRM):
 *         confirm BR22/BR23 register-name mapping in Gen8 PRM Vol10.
 *   BR09 "Destination Address" (SNB PRM 1.10.6; BDW PRM Vol10 BR09/BR27):
 *         holds destination base address. TODO(PRM): Gen8 48-bit address uses
 *         BR09(low)+BR27(high); this strip uses a 32-bit GGTT offset in DW4.
 */
#define GPU_INTEL_XY_COLOR_BLT_CMD (0x2u << 29 | 0x50u << 22)
#define GPU_INTEL_XY_COLOR_BLT_LEN 4u /* 6 dwords - 2 */
#define GPU_INTEL_BLT_WRITE_RGB (1u << 20)
#define GPU_INTEL_BLT_WRITE_ALPHA (1u << 21)
#define GPU_INTEL_BLT_WRITE_RGBA (GPU_INTEL_BLT_WRITE_RGB | GPU_INTEL_BLT_WRITE_ALPHA)

/* BR13 color depth field (bits 25:24), per SNB PRM 1.10.9 / i915 BLT_DEPTH_*. */
#define GPU_INTEL_BLT_DEPTH_8 0u
#define GPU_INTEL_BLT_DEPTH_16_565 1u
#define GPU_INTEL_BLT_DEPTH_16_1555 2u
#define GPU_INTEL_BLT_DEPTH_32 3u

/* ROP (BR13 bits 23:16). 0xF0 = PATCOPY, 0xCC = SRCCOPY. */
#define GPU_INTEL_BLT_ROP_PATCOPY 0xF0u
#define GPU_INTEL_BLT_ROP_SRCCOPY 0xCCu

/* Number of dwords emitted by gpu_intel_blt_build_color_fill. */
#define GPU_INTEL_XY_COLOR_BLT_DWORDS 6u

/*
 * XY_SRC_COPY_BLT (Gen8/Gen9 BCS), opcode 0x53, 8 dwords (len = 6).
 * i915 intel_gpu_commands.h (GPL-2.0): XY_SRC_COPY_BLT_CMD = (2<<29|0x53<<22).
 * Legacy 32-bit GGTT address form (8 dwords):
 *   DW0 BR00 cmd+len+write, DW1 BR13 dst_pitch|ROP|depth,
 *   DW2 BR22 dst y1/x1, DW3 BR23 dst y2/x2 (exclusive),
 *   DW4 BR09 dst GGTT addr, DW5 BR26 src y1/x1,
 *   DW6 BR11 src pitch, DW7 BR12 src GGTT addr.
 */
#define GPU_INTEL_XY_SRC_COPY_BLT_CMD (0x2u << 29 | 0x53u << 22)
#define GPU_INTEL_XY_SRC_COPY_BLT_LEN 6u /* 8 dwords - 2 */
#define GPU_INTEL_XY_SRC_COPY_BLT_DWORDS 8u

/*
 * Build a 6-dword XY_COLOR_BLT into out[0..5]. Pure: no MMIO, no allocation.
 * dst_gtt is a GGTT byte offset (32-bit, page-aligned for surfaces but the
 * command takes a byte address). dst_pitch is bytes per scanline. Coordinates
 * are inclusive-exclusive (X2/Y2 exclusive) as per BLT convention.
 * Returns the number of dwords written (6) or 0 on invalid args.
 */
k_u32_t gpu_intel_blt_build_color_fill(k_u32_t out[GPU_INTEL_XY_COLOR_BLT_DWORDS], k_u32_t dst_gtt,
                                       k_u16_t dst_pitch, k_u16_t x1, k_u16_t y1, k_u16_t x2,
                                       k_u16_t y2, k_u32_t color, k_u8_t depth_code);

/*
 * Build an 8-dword XY_SRC_COPY_BLT into out[0..7]. Pure: no MMIO.
 * Copies a rectangle from src to dst (both GGTT byte addresses, 32-bit).
 * Returns 8 or 0 on invalid args.
 */
k_u32_t gpu_intel_blt_build_src_copy(k_u32_t out[GPU_INTEL_XY_SRC_COPY_BLT_DWORDS], k_u32_t dst_gtt,
                                     k_u16_t dst_pitch, k_u16_t dst_x1, k_u16_t dst_y1,
                                     k_u16_t dst_x2, k_u16_t dst_y2, k_u32_t src_gtt,
                                     k_u16_t src_pitch, k_u16_t src_x1, k_u16_t src_y1,
                                     k_u8_t depth_code);

/* Optional subcommands for the shared `gpu` command. */
int gpu_intel_command(int argc, char **argv);

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_H */
