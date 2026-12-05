/*
 * Micro OS — Intel Gen9 (Kaby Lake / UHD 620, 8086:5917) register facts.
 *
 * Values/names cross-checked against this machine's captures:
 *   - autopilot/laptop/hw/gpu-regs.txt (named "gpu-regs.txt", 177 lines,
 *     poslist read of panel/power/plane/PLL/watermark regs)
 *   - autopilot/laptop/gpu-dump.tar.gz (mos-gpu-dump/regs/intel_reg_dump.txt)
 *   - autopilot/laptop/extra/i915_display_info
 *   - autopilot/laptop/extra/edid-card1-eDP-1.bin
 *
 * Register names/semantics come from the Linux i915 driver (GPL-2.0) as
 * cited in gpu_intel.c; numbers are the metal-observed addresses/values.
 * A value not present in the captures is marked TODO(PRM) and not invented.
 */
#ifndef MICRO_OS_PORT_X86_64_GPU_INTEL_REGS_H
#define MICRO_OS_PORT_X86_64_GPU_INTEL_REGS_H

#include "kernel/types.h"

/* PCI / identity (lspci-vvv.txt, lspci-xxx.txt). */
#define GPU_INTEL_PCI_VENDOR 0x8086u
#define GPU_INTEL_PCI_DEVICE_UHD620_KBLR 0x5917u

/* Forcewake (gpu-regs.txt / intel_reg_dump.txt named lines). */
#define GPU_INTEL_REG_FORCEWAKE_RENDER 0xA188u
#define GPU_INTEL_REG_FORCEWAKE_MEDIA 0xA278u
/* Metal: 0xA188 == 0x00010001, 0xA278 == 0x00010001 (ack bit0, req bit16). */
#define GPU_INTEL_FORCEWAKE_ACK_MASK 0x00000001u
#define GPU_INTEL_FORCEWAKE_REQ_MASK 0x00010000u

/* Render/blitter ring MMIO (i915 intel_engine_regs.h, confirmed by dump). */
#define GPU_INTEL_RCS_RING_BASE 0x2000u
#define GPU_INTEL_BCS_RING_BASE 0x22000u

/* Panel power (hw/gpu-regs.txt :163-:167). */
#define GPU_INTEL_REG_PP_STATUS 0xC7200u
#define GPU_INTEL_REG_PP_CONTROL 0xC7204u
#define GPU_INTEL_REG_PP_ON_DELAYS 0xC7208u
#define GPU_INTEL_REG_PP_OFF_DELAYS 0xC720Cu
#define GPU_INTEL_REG_PP_DIVISOR 0xC7210u
/* Metal reference (panel on): STATUS=0x80000008 CONTROL=0x00000007
 * ON_DELAYS=0x07D00001 OFF_DELAYS=0x01F40001 DIVISOR=0x0004AF06. */
#define GPU_INTEL_PP_STATUS_ON_READY 0x80000008u
#define GPU_INTEL_PP_CONTROL_REF 0x00000007u
#define GPU_INTEL_PP_ON_DELAYS_REF 0x07D00001u
#define GPU_INTEL_PP_OFF_DELAYS_REF 0x01F40001u
#define GPU_INTEL_PP_DIVISOR_REF 0x0004AF06u

/* Backlight (hw-regs/gpu-regs/regs.txt). */
#define GPU_INTEL_REG_BLC_PWM_PCH_CTL1 0xC8250u    /* regs.txt:8 */
#define GPU_INTEL_REG_BLC_PWM_PCH_CTL2 0xC8254u    /* regs.txt:9 */
#define GPU_INTEL_BLC_PWM_PCH_CTL1_REF 0x80000000u /* regs.txt:8 */
#define GPU_INTEL_BLC_PWM_PCH_CTL2_REF 0x04240424u /* regs.txt:9 */

/* CDCLK (hw/gpu-regs.txt :33). */
#define GPU_INTEL_REG_CDCLK_CTL 0x46430u
#define GPU_INTEL_CDCLK_CTL_REF 0xC0002008u

/* DPLL (hw-regs/gpu-regs/regs.txt). Source lines noted per value. */
#define GPU_INTEL_REG_DPLL_CTRL1 0x6C058u      /* regs.txt:64 */
#define GPU_INTEL_REG_DPLL_CTRL2 0x6C05Cu      /* regs.txt:65 */
#define GPU_INTEL_REG_DPLL_STATUS 0x6C060u     /* regs.txt:66 */
#define GPU_INTEL_REG_DPLL1_CFGCR1 0x6C040u    /* regs.txt:58 */
#define GPU_INTEL_REG_DPLL1_CFGCR2 0x6C044u    /* regs.txt:59 */
#define GPU_INTEL_REG_DPLL2_CFGCR1 0x6C048u    /* regs.txt:60 */
#define GPU_INTEL_REG_DPLL2_CFGCR2 0x6C04Cu    /* regs.txt:61 */
#define GPU_INTEL_REG_DPLL3_CFGCR1 0x6C050u    /* regs.txt:62 */
#define GPU_INTEL_REG_DPLL3_CFGCR2 0x6C054u    /* regs.txt:63 */
#define GPU_INTEL_REG_DPLL0_CFGCR1 0x6C000u    /* regs.txt:50 */
#define GPU_INTEL_REG_DPLL0_CFGCR2 0x6C004u    /* regs.txt:51 */
#define GPU_INTEL_REG_DPLL0_SSC 0x6C008u       /* regs.txt:52 */
#define GPU_INTEL_REG_DPLL0_WRAP 0x6C00Cu      /* regs.txt:53 */
#define GPU_INTEL_REG_DPLL1_SSC 0x6C01Cu       /* regs.txt:57 */
#define GPU_INTEL_DPLL0_CFGCR1_REF 0x00000000u /* regs.txt:50 */
#define GPU_INTEL_DPLL0_CFGCR2_REF 0x200001C6u /* regs.txt:51 */
#define GPU_INTEL_DPLL0_SSC_REF 0x001052C6u    /* regs.txt:52 */
#define GPU_INTEL_DPLL0_WRAP_REF 0x00800000u   /* regs.txt:53 */
#define GPU_INTEL_DPLL1_CFGCR1_REF 0x00000000u /* regs.txt:58 */
#define GPU_INTEL_DPLL1_CFGCR2_REF 0x00000000u /* regs.txt:59 */
#define GPU_INTEL_DPLL2_CFGCR1_REF 0x00000000u /* regs.txt:60 */
#define GPU_INTEL_DPLL2_CFGCR2_REF 0x00000000u /* regs.txt:61 */
#define GPU_INTEL_DPLL3_CFGCR1_REF 0x00000000u /* regs.txt:62 */
#define GPU_INTEL_DPLL3_CFGCR2_REF 0x00000000u /* regs.txt:63 */
#define GPU_INTEL_DPLL1_SSC_REF 0x03002100u    /* regs.txt:57 */
#define GPU_INTEL_DPLL_CTRL1_REF 0x000004C3u   /* regs.txt:64 */
#define GPU_INTEL_DPLL_CTRL2_REF 0x00A30001u   /* regs.txt:65 */
#define GPU_INTEL_DPLL_STATUS_REF 0x00000011u  /* regs.txt:66 */

/* DDI / AUX / eDP (hw-regs/gpu-regs/regs.txt). */
#define GPU_INTEL_REG_DDI_BUF_CTL_A 0x64000u      /* regs.txt:16 */
#define GPU_INTEL_REG_DDI_AUX_CTL_A 0x64010u      /* regs.txt:17 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A1 0x64014u    /* regs.txt:18 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A2 0x64018u    /* regs.txt:19 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A3 0x6401Cu    /* regs.txt:20 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A4 0x64020u    /* regs.txt:21 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A5 0x64024u    /* regs.txt:22 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A6 0x64028u    /* regs.txt:23 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A7 0x6402Cu    /* regs.txt:24 */
#define GPU_INTEL_REG_DDI_AUX_DATA_A8 0x64030u    /* regs.txt:25 */
#define GPU_INTEL_REG_DP_TP_CTL_A 0x64040u        /* regs.txt:26 */
#define GPU_INTEL_REG_DP_TP_STATUS_A 0x64044u     /* regs.txt:27 */
#define GPU_INTEL_DDI_BUF_CTL_A_REF 0x80000083u   /* regs.txt:16 */
#define GPU_INTEL_DDI_AUX_CTL_A_REF 0x2C10023Fu   /* regs.txt:17 */
#define GPU_INTEL_DDI_AUX_DATA_A1_REF 0x00000000u /* regs.txt:18 */
#define GPU_INTEL_DDI_AUX_DATA_A6_REF 0x04000000u /* regs.txt:23 */
#define GPU_INTEL_DP_TP_CTL_A_REF 0x80040300u     /* regs.txt:26 */
#define GPU_INTEL_DP_TP_STATUS_A_REF 0x00000000u  /* regs.txt:27 */
#define GPU_INTEL_REG_TRANS_DDI_FUNC_CTL_EDP 0x6F400u
#define GPU_INTEL_TRANS_DDI_FUNC_CTL_EDP_REF 0x82010002u

/* eDP transcoder timings (hw/gpu-regs.txt :75-:78, intel_reg_dump 0x7F008). */
#define GPU_INTEL_REG_TRANS_HTOTAL_EDP 0x6F000u
#define GPU_INTEL_REG_TRANS_HBLANK_EDP 0x6F008u
#define GPU_INTEL_REG_TRANS_VTOTAL_EDP 0x6F00Cu
#define GPU_INTEL_REG_TRANS_CONF_EDP 0x7F008u
#define GPU_INTEL_TRANS_HTOTAL_EDP_REF 0x085D077Fu /* 1920 active, 2142 total */
#define GPU_INTEL_TRANS_HBLANK_EDP_REF 0x07DB07BBu
#define GPU_INTEL_TRANS_VTOTAL_EDP_REF 0x044B0437u /* 1080 active, 1100 total */
#define GPU_INTEL_TRANS_CONF_EDP_REF 0xC0000000u   /* enabled, active */

/* Pipe A / plane 1 A (hw/gpu-regs.txt :120,:127 and intel_reg_dump.txt). */
#define GPU_INTEL_REG_PLANE_CTL_1_A 0x70180u
#define GPU_INTEL_REG_PLANE_STRIDE_1_A 0x70188u
#define GPU_INTEL_REG_PLANE_POS_1_A 0x7018Cu
#define GPU_INTEL_REG_PLANE_SIZE_1_A 0x70190u
#define GPU_INTEL_REG_PLANE_SURF_1_A 0x7019Cu
#define GPU_INTEL_REG_PLANE_OFFSET_1_A 0x701A4u
#define GPU_INTEL_REG_PLANE_SURFLIVE_1_A 0x701ACu
#define GPU_INTEL_PLANE_CTL_1_A_REF 0x8484B000u
#define GPU_INTEL_PLANE_STRIDE_1_A_REF 0x0000003Cu
#define GPU_INTEL_PLANE_SIZE_1_A_REF 0x0437077Fu /* 1080x1920 */
#define GPU_INTEL_PLANE_SURF_1_A_REF 0x01B00000u /* varies per frame */

/* Reference mode from i915_display_info: 1920x1080@60, 24bpp XR24, 2 lanes. */
#define GPU_INTEL_PANEL_W 1920u
#define GPU_INTEL_PANEL_H 1080u
#define GPU_INTEL_PANEL_BPP 24u
#define GPU_INTEL_PANEL_REFRESH 60u
#define GPU_INTEL_PANEL_LANES 2u
#define GPU_INTEL_PANEL_LINK_CLOCK 270000u

/* TODO(PRM, evening dump): DDI_AUX_CTL/DATA 0x64010-0x6402C, DP_TP_CTL/STATUS
 * 0x64040/0x64044, TRANS_HSYNC/VSYNC_EDP 0x6F010/0x6F014, TRANS_MSA_MISC_EDP
 * 0x6F410, PIPE_DATA_M/N/link 0x60030..0x60054, DBUF_CTL 0x45008/0x4500C,
 * plane/pipe watermarks 0x45270+/0x70140+, BLC_PWM_PCH_CTL1 0xC8250, SRD_CTL
 * 0x80000 (PSR), HPD 0xC4030. Values must come from metal/VBT, not guessed. */

#endif /* MICRO_OS_PORT_X86_64_GPU_INTEL_REGS_H */
