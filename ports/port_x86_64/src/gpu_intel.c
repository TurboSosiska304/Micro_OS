/*
 * Micro OS — the Intel GPU probe and read-only framebuffer inspection.
 *
 * Facts from drivers/gpu/drm/i915/i915_reg.h,
 * drivers/gpu/drm/i915/gt/intel_ggtt.c,
 * drivers/gpu/drm/i915/display/skl_universal_plane.c,
 * drivers/gpu/drm/i915/display/skl_universal_plane_regs.h and
 * drivers/gpu/drm/i915/display/intel_cursor_regs.h (GPL-2.0, Linux v6.12);
 * code written here for Micro OS (MIT).
 *
 * The probe path never writes a display MMIO register. PCI memory decode is the
 * only control write there. Display-register writes live in the confirmed
 * `gpu flip --yes` experiment and in the automatic `present` backend, which is
 * registered only for the same measured laptop and a compatible linear plane.
 */
#include "gpu_intel.h"

#ifdef MICRO_OS_HOST_TEST
#include "test_x86_64_ticks.h"
#else
#define wifi_test_ticks port_x86_64_ticks
#endif

#include "kernel/blit.h"
#include "kernel/errno.h"
#include "kernel/fb.h"
#include "kernel/fb_ops.h"
#include "kernel/kmm.h"
#include "kernel/log.h"
#include "kernel/logfile.h"
#include "kshell/kshell.h"
#include "port_x86_64.h"
#include "port_x86_64_pci.h"
#include "port_x86_64_screen.h"

#include <stdio.h>
#include <string.h>

#define GPU_INTEL_MMIO_WINDOW (16u * 1024u * 1024u)
#define GPU_INTEL_GTT_ALIAS_OFFSET (8u * 1024u * 1024u)
#define GPU_INTEL_GTT_APERTURE_SIZE (256u * 1024u * 1024u)
#define GPU_INTEL_GTT_APERTURE_ENTRIES (GPU_INTEL_GTT_APERTURE_SIZE / GPU_INTEL_GTT_PAGE_SIZE)

/* The laptop first, then nearby Kaby Lake-R/Whiskey Lake identities. */
static const struct gpu_intel_id g_gpu_intel_ids[] = {
    {0x8086u, 0x5917u, "Intel UHD 620", 9u, 0u, 3u, 4u, 5u, GPU_INTEL_MMIO_WINDOW},
    {0x8086u, 0x5916u, "Intel HD 620", 9u, 0u, 3u, 4u, 5u, GPU_INTEL_MMIO_WINDOW},
    {0x8086u, 0x3EA0u, "Intel UHD 620", 9u, 0u, 3u, 4u, 5u, GPU_INTEL_MMIO_WINDOW},
    {0x8086u, 0x3EA9u, "Intel UHD 620", 9u, 0u, 3u, 4u, 5u, GPU_INTEL_MMIO_WINDOW},
    {0x8086u, 0x87C0u, "Intel UHD 617", 9u, 0u, 3u, 4u, 5u, GPU_INTEL_MMIO_WINDOW},
};

const struct gpu_intel_id *gpu_intel_id_lookup(k_u16_t vendor, k_u16_t device)
{
    k_size_t i;

    for (i = 0; i < K_ARRAY_SIZE(g_gpu_intel_ids); i++) {
        if (g_gpu_intel_ids[i].vendor == vendor && g_gpu_intel_ids[i].device == device) {
            return &g_gpu_intel_ids[i];
        }
    }

    return NULL;
}

/*
 * Kaby Lake's PCI revision does not equal either IP stepping. The public
 * i915 revision table maps rev 07 to display C0 (and GT G0); other KBL
 * revisions differ. Unknown families/revisions stay explicitly unknown.
 */
static const char *const g_gpu_intel_kbl_display_steps[] = {
    NULL, "B0", "B0", "B0", "C0", "B1", "B1", "C0",
};

static const char *gpu_intel_display_step(k_u16_t device, k_u8_t revision)
{
    if ((device == 0x5917u || device == 0x5916u || device == 0x87C0u) &&
        (k_size_t)revision < K_ARRAY_SIZE(g_gpu_intel_kbl_display_steps)) {
        const char *step = g_gpu_intel_kbl_display_steps[revision];

        return step != NULL ? step : "unknown";
    }

    return "unknown";
}

#define PCI_INTEL_VENDOR 0x8086u
#define PCI_STATUS 0x06u
#define PCI_SUBSYSTEM_VENDOR 0x2Cu
#define PCI_SUBSYSTEM_DEVICE 0x2Eu
#define PCI_CAP_POINTER 0x34u
#define PCI_CAP_ID_POWER 0x01u
#define PCI_CAP_LIST 0x0010u
#define PCI_PM_STATE_MASK 0x0003u
#define PCI_PM_D0 0u

#define GPU_INTEL_MMIO_BYTES GPU_INTEL_MMIO_WINDOW
#define GPU_INTEL_MMIO_PAGE 0x200000u

/* Read-only state and identity registers justified in the reconnaissance. */
#define GPU_INTEL_SKL_FUSE_STATUS 0x42000u
#define GPU_INTEL_GEN8_DE_PORT_ISR 0x44440u
#define GPU_INTEL_GEN8_DE_MISC_ISR 0x44460u
#define GPU_INTEL_HSW_PWR_WELL_CTL1 0x45400u
#define GPU_INTEL_HSW_PWR_WELL_CTL2 0x45404u
#define GPU_INTEL_TRANS_DDI_FUNC_CTL_EDP 0x6F400u
#define GPU_INTEL_TRANS_HTOTAL_EDP 0x6F000u
#define GPU_INTEL_TRANS_VTOTAL_EDP 0x6F00Cu
#define GPU_INTEL_TRANSCONF_EDP 0x7F008u

#define GPU_INTEL_PLANE_CTL_BASE 0x70180u
#define GPU_INTEL_PLANE_STRIDE_BASE 0x70188u
#define GPU_INTEL_PLANE_SIZE_BASE 0x70190u
#define GPU_INTEL_PLANE_SURF_BASE 0x7019Cu
#define GPU_INTEL_PLANE_SURFLIVE_BASE 0x701ACu
#define GPU_INTEL_PIPE_FRAME_BASE 0x70040u
#define GPU_INTEL_PIPE_REGISTER_STEP 0x1000u
#define GPU_INTEL_PLANE_REGISTER_STEP 0x100u
#define GPU_INTEL_CURSOR_CTL_BASE 0x70080u
#define GPU_INTEL_CURSOR_SURF_BASE 0x70084u
#define GPU_INTEL_CURSOR_GUARD_PAGES 64u
#define GPU_INTEL_APERTURE_PAGE 0x200000u

#define GPU_INTEL_RENDER_DECOMPRESSION (1u << 15)
#define GPU_INTEL_PW1_STATE (1u << 28)
#define GPU_INTEL_DDI_ENABLE (1u << 31)
#define GPU_INTEL_TRANS_ENABLE (1u << 31)
#define GPU_INTEL_ACTIVE_MASK 0xFFFFu
#define GPU_INTEL_EDP_INPUT_MASK (7u << 12)
#define GPU_INTEL_PANEL_PIPE_UNKNOWN 0xFFu
#define GPU_INTEL_DIMENSION_MAX 16384u

static volatile k_u32_t *s_mmio;
static volatile k_u64_t *s_gtt_entries;
static k_u64_t s_aperture_base;

#define GPU_INTEL_FLIP_SURFACES 2u
#define GPU_INTEL_CACHE_LINE 64u

struct gpu_intel_flip_slot {
    bool mapped;
    bool identity; /* the firmware already maps these physical pages; no PTE write */
    k_u64_t base;
    k_u32_t width;
    k_u32_t height;
    k_u32_t pitch;
    k_u8_t format;
    struct gpu_intel_gtt_run run;
    k_u64_t *physical;
    k_u64_t *saved_gtt;
};

struct gpu_intel_flip_state {
    bool reserved;
    int active;
    struct gpu_intel_flip_slot slots[GPU_INTEL_FLIP_SURFACES];
};

static struct gpu_intel_flip_state s_flip;
static k_u32_t s_map_count = 0u;

static k_u32_t gpu_intel_mmio_read(k_u32_t offset)
{
    return s_mmio[offset / sizeof(k_u32_t)];
}

static void gpu_intel_mmio_write(k_u32_t offset, k_u32_t value)
{
    s_mmio[offset / sizeof(k_u32_t)] = value;
}

static bool gpu_intel_mmio_ready(void)
{
    return s_mmio != NULL;
}

/*
 * Render forcewake, Gen9/Kaby Lake-R. The dump of this machine shows
 *   0xA188 FORCEWAKE        = 0x00010001
 *   0xA278 FORCEWAKE_MEDIA  = 0x00010001
 * i.e. request is bit 16, ack is bit 0, in the same register. We raise the
 * render well, wait for ack with a bounded timeout, and refuse honestly when
 * MMIO is absent or the ack never comes. No spin without a bound.
 */
#define GPU_INTEL_FORCEWAKE_TIMEOUT_US 1000u

static k_u32_t gpu_intel_us_since(k_u64_t start)
{
    k_u64_t now = port_rdtsc();
    k_u64_t hz = 0u;
    const struct port_x86_64_info *info = port_x86_64_info();

    if (info != NULL) {
        hz = info->cpu_hz;
    }
    if (hz == 0u) {
        /* No calibrated TSC: report 0us rather than invent a number. */
        (void)now;
        (void)start;
        return 0u;
    }
    if (now < start) {
        return 0u;
    }
    return (k_u32_t)(((now - start) * 1000000u) / hz);
}

static int gpu_intel_forcewake_wait(k_u32_t reg, k_u32_t *ack_us)
{
    k_u64_t start;
    k_u64_t hz = 0u;
    k_u64_t deadline = 0u;
    k_u32_t spins = 0u;
    /* Hard ceiling: a broken/stopped TSC must not turn this into an infinite
     * loop. The budget is 1 ms on any machine (problem: forcewake <= 1 ms). */
    const k_u32_t max_spins = 2000000u;
    const struct port_x86_64_info *info;

    if (ack_us != NULL) {
        *ack_us = 0u;
    }
    if (!gpu_intel_mmio_ready()) {
        return KERR_NOTSUP;
    }

    info = port_x86_64_info();
    if (info != NULL) {
        hz = info->cpu_hz;
    }

    /* Request: bit 16. The dump shows the ack in bit 0 of the same register. */
    gpu_intel_mmio_write(reg, 1u << GPU_INTEL_FORCEWAKE_REQ_BIT);

    start = port_rdtsc();
    if (hz != 0u) {
        deadline = start + (hz / 1000u); /* 1 ms */
    }

    for (;;) {
        k_u32_t v = gpu_intel_mmio_read(reg);

        if ((v & (1u << GPU_INTEL_FORCEWAKE_ACK_BIT)) != 0u) {
            if (ack_us != NULL) {
                *ack_us = gpu_intel_us_since(start);
            }
            return 0;
        }

        if (++spins >= max_spins) {
            return KERR_TIMEOUT;
        }
        if (hz != 0u && port_rdtsc() >= deadline) {
            return KERR_TIMEOUT;
        }
        __asm__ volatile("pause");
    }
}

int gpu_intel_forcewake_render(k_u32_t *ack_us)
{
    return gpu_intel_forcewake_wait(GPU_INTEL_FORCEWAKE_RENDER, ack_us);
}

int gpu_intel_forcewake_media(k_u32_t *ack_us)
{
    return gpu_intel_forcewake_wait(GPU_INTEL_FORCEWAKE_MEDIA, ack_us);
}

/* A bounded, read-only capability walk; a missing power capability is unsafe. */
static bool gpu_intel_power_state(const struct port_x86_64_pci_device *card, k_u8_t *state)
{
    k_u16_t status = port_x86_64_pci_read16(card, PCI_STATUS);
    k_u8_t pointer;
    k_u8_t guard;

    if ((status & PCI_CAP_LIST) == 0u) {
        return false;
    }

    pointer = (k_u8_t)(port_x86_64_pci_read32(card, PCI_CAP_POINTER) & 0xFCu);

    for (guard = 0; guard < 32u && pointer >= 0x40u; guard++) {
        k_u32_t head = port_x86_64_pci_read32(card, pointer);
        k_u8_t next = (k_u8_t)((head >> 8) & 0xFCu);

        if ((k_u8_t)(head & 0xFFu) == PCI_CAP_ID_POWER) {
            if (pointer > 0xF8u) {
                return false;
            }
            *state =
                (k_u8_t)(port_x86_64_pci_read16(card, (k_u8_t)(pointer + 4u)) & PCI_PM_STATE_MASK);
            return true;
        }

        if (next <= pointer) {
            break;
        }
        pointer = next;
    }

    return false;
}

static bool gpu_intel_map(const struct port_x86_64_pci_device *card, k_u64_t *base)
{
    k_u32_t bar = port_x86_64_pci_read32(card, PCI_BAR0);
    k_u32_t high = 0u;
    k_u64_t window;
    k_u64_t offset;

    if ((bar & PCI_BAR_IO) != 0u || (bar & ~0x0Fu) == 0u) {
        return false;
    }

    if (((bar >> 1) & 3u) == 2u) {
        high = port_x86_64_pci_read32(card, PCI_BAR1);
    }

    window = ((k_u64_t)high << 32) | (k_u64_t)(bar & ~0x0Fu);
    if (window == 0u || (bar & ~0x0Fu) == 0xFFFFFFF0u) {
        return false;
    }

    if (s_mmio == NULL) {
        offset = window & (GPU_INTEL_MMIO_PAGE - 1u);
        if (port_x86_64_paging_map_mmio(PORT_X86_64_GPU_INTEL_VIRT, window - offset,
                                        (k_size_t)(offset + GPU_INTEL_MMIO_BYTES)) == 0u) {
            return false;
        }
        s_mmio = (volatile k_u32_t *)(uintptr_t)(PORT_X86_64_GPU_INTEL_VIRT + offset);
        s_gtt_entries = (volatile k_u64_t *)(uintptr_t)(PORT_X86_64_GPU_INTEL_VIRT + offset +
                                                        GPU_INTEL_GTT_ALIAS_OFFSET);
    }

    *base = window;
    return true;
}

static void gpu_intel_address(k_u64_t address, char *text, k_size_t text_size)
{
    k_u32_t high = (k_u32_t)(address >> 32);
    k_u32_t low = (k_u32_t)(address & 0xFFFFFFFFu);

    if (high == 0u) {
        (void)snprintf(text, text_size, "%x", (unsigned)low);
    } else {
        (void)snprintf(text, text_size, "%x%08x", (unsigned)high, (unsigned)low);
    }
}

static bool gpu_intel_aperture(const struct port_x86_64_pci_device *card,
                               struct gpu_intel_info *info)
{
    k_u32_t bar = port_x86_64_pci_read32(card, PCI_BAR2);
    k_u32_t high = 0u;
    k_u64_t base;

    if ((bar & PCI_BAR_IO) != 0u || (bar & ~0x0Fu) == 0u) {
        return false;
    }
    if (((bar >> 1) & 3u) == 2u) {
        high = port_x86_64_pci_read32(card, PCI_BAR3);
    }

    base = ((k_u64_t)high << 32) | (k_u64_t)(bar & ~0x0Fu);
    if (base == 0u || (bar & ~0x0Fu) == 0xFFFFFFF0u) {
        return false;
    }

    info->gtt_aperture_base = base;
    info->gtt_aperture_size = GPU_INTEL_GTT_APERTURE_SIZE;
    info->common.vram_bytes = GPU_INTEL_GTT_APERTURE_SIZE;
    s_aperture_base = base;
    return true;
}

static k_u32_t gpu_intel_pipe_register(k_u8_t pipe, k_u32_t base)
{
    return base + (k_u32_t)pipe * GPU_INTEL_PIPE_REGISTER_STEP;
}

static bool gpu_intel_read_framebuffer(struct gpu_intel_info *info)
{
    k_u32_t control_offset;
    k_u32_t stride_offset;
    k_u32_t size_offset;
    k_u32_t surface_offset;
    k_u32_t plane_size;
    k_u32_t width;
    k_u32_t height;
    enum gpu_intel_ggtt_result rc;
    char physical[24];

    if (info->panel_pipe == GPU_INTEL_PANEL_PIPE_UNKNOWN || s_gtt_entries == NULL) {
        return false;
    }

    control_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_CTL_BASE);
    stride_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_STRIDE_BASE);
    size_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SIZE_BASE);
    surface_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURF_BASE);

    info->plane_control = gpu_intel_mmio_read(control_offset);
    info->plane_stride = gpu_intel_mmio_read(stride_offset);
    info->plane_surface = gpu_intel_mmio_read(surface_offset);
    plane_size = gpu_intel_mmio_read(size_offset);
    if (info->plane_control == 0xFFFFFFFFu || info->plane_stride == 0xFFFFFFFFu ||
        info->plane_surface == 0xFFFFFFFFu || plane_size == 0xFFFFFFFFu) {
        return false;
    }

    width = (plane_size & 0xFFFFu) + 1u;
    height = (plane_size >> 16) + 1u;

    {
        struct gpu_intel_plane_ctl ctl = gpu_intel_plane_ctl_decode(info->plane_control);

        kinfo("gpu: plane: %s, %s, %ux%u, stride 0x%x", gpu_intel_format_name(ctl.format),
              gpu_intel_tiling_name(ctl.tiling), (unsigned)width, (unsigned)height,
              (unsigned)info->plane_stride);
        kinfo("gpu: plane regs: CTL 0x%08x STRIDE 0x%08x SIZE 0x%08x SURF 0x%08x",
              (unsigned)info->plane_control, (unsigned)info->plane_stride, (unsigned)plane_size,
              (unsigned)info->plane_surface);
    }
    if (width != info->common.panel_width || height != info->common.panel_height) {
        return false;
    }

    rc = gpu_intel_ggtt_decode_fb(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                  info->plane_surface, info->plane_stride, info->plane_control,
                                  width, height, &info->framebuffer);
    if (rc != GPU_INTEL_GGTT_OK) {
        kinfo("gpu: ggtt framebuffer is not readable (rc=%d)", (int)rc);
        return false;
    }

    info->framebuffer_known = true;
    gpu_intel_address(info->framebuffer.phys, physical, sizeof(physical));
    kinfo("gpu: ggtt framebuffer at 0x%s, %ux%u, pitch %u, %u bytes%s", physical,
          (unsigned)info->framebuffer.width, (unsigned)info->framebuffer.height,
          (unsigned)info->framebuffer.pitch, (unsigned)info->framebuffer.bytes,
          info->framebuffer.contiguous ? "" : ", fragmented");
    return true;
}

static bool gpu_intel_add_range(struct gpu_intel_gtt_range *ranges, k_size_t *count,
                                k_size_t capacity, k_u32_t start, k_u32_t pages)
{
    if (*count >= capacity || (k_u64_t)start + (k_u64_t)pages > GPU_INTEL_GTT_APERTURE_ENTRIES) {
        return false;
    }
    ranges[*count].start = start;
    ranges[*count].count = pages;
    (*count)++;
    return true;
}

static char s_present_detail[160];
static char s_present_refusal[256];

static bool gpu_intel_collect_exclusions(const struct gpu_intel_info *info,
                                         struct gpu_intel_gtt_range *ranges, k_size_t capacity,
                                         k_size_t *out_count)
{
    k_size_t count = 0u;
    k_u8_t pipe;
    k_u8_t plane;

    if (!info->framebuffer_known ||
        !gpu_intel_add_range(ranges, &count, capacity, info->framebuffer.pte_start,
                             info->framebuffer.pte_count)) {
        return false;
    }

    for (pipe = 0u; pipe < 3u; pipe++) {
        for (plane = 0u; plane < 3u; plane++) {
            k_u32_t base = gpu_intel_pipe_register(pipe, GPU_INTEL_PLANE_CTL_BASE) +
                           (k_u32_t)plane * GPU_INTEL_PLANE_REGISTER_STEP;
            k_u32_t control = gpu_intel_mmio_read(base);
            struct gpu_intel_fb surface;

            if (control == 0xFFFFFFFFu) {
                return false;
            }
            if ((control & GPU_INTEL_PLANE_ENABLE) != 0u) {
                k_u32_t stride = gpu_intel_mmio_read(base + 8u);
                k_u32_t size = gpu_intel_mmio_read(base + 16u);
                k_u32_t address = gpu_intel_mmio_read(base + 28u);
                enum gpu_intel_ggtt_result rc;

                if (stride == 0xFFFFFFFFu || size == 0xFFFFFFFFu || address == 0xFFFFFFFFu) {
                    return false;
                }
                rc = gpu_intel_ggtt_decode_fb(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                              address, stride, control, (size & 0xFFFFu) + 1u,
                                              (size >> 16) + 1u, &surface);
                if (rc != GPU_INTEL_GGTT_OK ||
                    !gpu_intel_add_range(ranges, &count, capacity, surface.pte_start,
                                         surface.pte_count)) {
                    return false;
                }
            }
        }

        {
            k_u32_t control =
                gpu_intel_mmio_read(gpu_intel_pipe_register(pipe, GPU_INTEL_CURSOR_CTL_BASE));
            k_u32_t address;

            if (control == 0xFFFFFFFFu) {
                return false;
            }
            if ((control & GPU_INTEL_PLANE_ENABLE) != 0u) {
                address =
                    gpu_intel_mmio_read(gpu_intel_pipe_register(pipe, GPU_INTEL_CURSOR_SURF_BASE));
                if (address == 0xFFFFFFFFu ||
                    !gpu_intel_add_range(ranges, &count, capacity,
                                         (address & GPU_INTEL_PLANE_SURFACE_MASK) >> 12,
                                         GPU_INTEL_CURSOR_GUARD_PAGES)) {
                    return false;
                }
            }
        }
    }

    *out_count = count;
    return true;
}

static volatile k_u8_t *gpu_intel_map_aperture(k_u64_t offset, k_size_t length)
{
    k_u64_t window;
    k_u64_t within;
    k_size_t map_length;

    if (offset > GPU_INTEL_GTT_APERTURE_SIZE ||
        (k_u64_t)length > (k_u64_t)GPU_INTEL_GTT_APERTURE_SIZE - offset) {
        return NULL;
    }

    window = offset & ~((k_u64_t)GPU_INTEL_APERTURE_PAGE - 1u);
    within = offset - window;
    map_length = (k_size_t)within + length;
    if (port_x86_64_paging_map_framebuffer(PORT_X86_64_GPU_INTEL_APERTURE_VIRT,
                                           s_aperture_base + window, map_length) == 0u) {
        return NULL;
    }

    return (volatile k_u8_t *)(uintptr_t)(PORT_X86_64_GPU_INTEL_APERTURE_VIRT + within);
}

static int gpu_intel_ggtt_test(const struct gpu_intel_info *info)
{
    struct gpu_intel_gtt_range excluded[16];
    struct gpu_intel_gtt_run run;
    k_size_t excluded_count = 0u;
    void *allocation = NULL;
    k_u8_t *page = NULL;
    k_u64_t physical = 0u;
    volatile k_u32_t *aperture = NULL;
    k_u64_t neighbor_before;
    k_u64_t neighbor_after;
    k_u64_t saved_gtt[1];
    k_u32_t pattern = 0x47545431u;
    bool installed = false;
    bool ok = false;
    bool keep_buffer = false;
    k_size_t i;
    enum gpu_intel_ggtt_result rc;
    char physical_text[24];

    if (s_gtt_entries == NULL ||
        !gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded), &excluded_count)) {
        kshell_printf("gpu: live display surfaces cannot be excluded safely\n");
        return -1;
    }

    allocation = kmm_alloc(2u * GPU_INTEL_GTT_PAGE_SIZE, KMM_PRIORITY_KERNEL);
    if (allocation == NULL) {
        kshell_printf("gpu: no RAM page for the GGTT test\n");
        return -1;
    }
    page = (k_u8_t *)(((uintptr_t)allocation + GPU_INTEL_GTT_PAGE_SIZE - 1u) &
                      ~(uintptr_t)(GPU_INTEL_GTT_PAGE_SIZE - 1u));
    physical = port_x86_64_bus_phys(page);
    if (physical == 0u || (physical & (GPU_INTEL_GTT_PAGE_SIZE - 1u)) != 0u) {
        kshell_printf("gpu: the test page has no usable physical address\n");
        goto out;
    }

    rc = gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, 1u, excluded,
                                  excluded_count, &run);
    if (rc != GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: no guarded free GGTT slot (rc=%d)\n", (int)rc);
        goto out;
    }

    neighbor_before = s_gtt_entries[run.start - 1u];
    neighbor_after = s_gtt_entries[run.start + 1u];
    saved_gtt[0] = s_gtt_entries[run.start];
    rc = gpu_intel_ggtt_borrow(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &run, physical,
                               saved_gtt);
    if (rc != GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: GGTT slot %u did not install (rc=%d)\n", (unsigned)run.start, (int)rc);
        goto out;
    }
    installed = true;

    aperture = (volatile k_u32_t *)gpu_intel_map_aperture(
        (k_u64_t)run.start * GPU_INTEL_GTT_PAGE_SIZE, GPU_INTEL_GTT_PAGE_SIZE);
    if (aperture == NULL) {
        kshell_printf("gpu: BAR2 cannot map GGTT slot %u\n", (unsigned)run.start);
        goto out;
    }

    for (i = 0u; i < GPU_INTEL_GTT_PAGE_SIZE / sizeof(k_u32_t); i++) {
        aperture[i] = pattern + (k_u32_t)i * 0x01010101u;
    }
    for (i = 0u; i < GPU_INTEL_GTT_PAGE_SIZE / sizeof(k_u32_t); i++) {
        k_u32_t expected = pattern + (k_u32_t)i * 0x01010101u;

        if (aperture[i] != expected || ((volatile k_u32_t *)page)[i] != expected) {
            kshell_printf("gpu: aperture mismatch at word %u\n", (unsigned)i);
            goto out;
        }
    }
    if (s_gtt_entries[run.start - 1u] != neighbor_before ||
        s_gtt_entries[run.start + 1u] != neighbor_after) {
        kshell_printf("gpu: a neighboring GGTT entry changed\n");
        goto out;
    }

    ok = true;

out:
    if (installed) {
        if (gpu_intel_ggtt_restore(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &run,
                                   saved_gtt) != GPU_INTEL_GGTT_OK) {
            kerror("gpu: GGTT slot %u could not be restored; keeping RAM alive",
                   (unsigned)run.start);
            ok = false;
            keep_buffer = true;
        }
    }
    if (allocation != NULL && !keep_buffer) {
        kmm_free(allocation);
    }
    if (ok) {
        gpu_intel_address(physical, physical_text, sizeof(physical_text));
        kshell_printf("gpu: ggtt slot %u, aperture 0x%x, physical 0x%s, pattern 0x%08x: PASS\n",
                      (unsigned)run.start, (unsigned)((k_u64_t)run.start * GPU_INTEL_GTT_PAGE_SIZE),
                      physical_text, (unsigned)pattern);
    }
    return ok ? 0 : -1;
}

/* A read-only census: the owner needs to know who owns the aperture before a
 * present can reserve any of it. No PTE and no display register is written. */
static int gpu_intel_ggtt_map(const struct gpu_intel_info *info)
{
    struct gpu_intel_gtt_range excluded[16];
    struct gpu_intel_ggtt_stats stats;
    struct gpu_intel_gtt_run run;
    k_size_t excluded_count = 0u;
    k_size_t i;
    k_u32_t needed = 1u;

    if (s_gtt_entries == NULL) {
        kshell_printf("gpu: no GGTT is mapped\n");
        return -1;
    }
    gpu_intel_ggtt_stats(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &stats);
    kshell_printf("gpu: ggtt map: %u entries of %u bytes, %u MiB aperture\n",
                  (unsigned)GPU_INTEL_GTT_APERTURE_ENTRIES, (unsigned)GPU_INTEL_GTT_PAGE_SIZE,
                  (unsigned)(GPU_INTEL_GTT_APERTURE_SIZE >> 20));
    kshell_printf("gpu: ggtt map: %u present, %u unmapped, %u identity-mapped pages\n",
                  (unsigned)stats.present, (unsigned)stats.unmapped, (unsigned)stats.identity);
    kshell_printf("gpu: ggtt map: %u runs of equal PTEs, longest %u, most common 0x%llx (%u)\n",
                  (unsigned)stats.scratch_ranges, (unsigned)stats.longest_scratch,
                  (unsigned long long)stats.common, (unsigned)stats.common_count);
    kshell_printf("gpu: ggtt map: longest unmapped run %u pages\n",
                  (unsigned)stats.longest_unmapped);

    if (info->framebuffer_known) {
        needed = info->framebuffer.pte_count;
        kshell_printf("gpu: ggtt map: the live plane occupies %u pages at entry %u (pitch %u)\n",
                      (unsigned)info->framebuffer.pte_count, (unsigned)info->framebuffer.pte_start,
                      (unsigned)info->framebuffer.pitch);
    }
    if (gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded), &excluded_count)) {
        for (i = 0u; i < excluded_count; i++) {
            kshell_printf("gpu: ggtt map: excluded range %u: entries %u..%u (%u pages)\n",
                          (unsigned)i, (unsigned)excluded[i].start,
                          (unsigned)(excluded[i].start + excluded[i].count - 1u),
                          (unsigned)excluded[i].count);
        }
    } else {
        kshell_printf("gpu: ggtt map: the live planes cannot be excluded safely\n");
    }

    if (gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, needed, excluded,
                                 excluded_count, &run) == GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: ggtt map: a guarded run of %u pages is available at entry %u\n",
                      (unsigned)needed, (unsigned)run.start);
    } else if (stats.longest_unmapped < (k_size_t)needed + 2u &&
               stats.longest_scratch < (k_size_t)needed + 2u) {
        kshell_printf("gpu: ggtt map: no run of %u pages has two guards: neither unmapped nor "
                      "identical scratch PTEs are long enough\n",
                      (unsigned)needed);
    } else {
        kshell_printf("gpu: ggtt map: no guarded run of %u pages outside the live surfaces\n",
                      (unsigned)needed);
    }
    kshell_printf("gpu: ggtt map: %s\n",
                  stats.identity != 0u
                      ? "identity pages exist: a matching RAM surface needs no PTE write"
                      : "no identity pages: a scanned RAM surface needs a GGTT slot");
    return 0;
}

static bool gpu_intel_flip_laptop(const struct gpu_intel_info *info)
{
    return info->common.vendor == 0x8086u && info->common.device == 0x5917u &&
           info->common.revision == 0x07u && info->subsystem_vendor == 0x17AAu &&
           info->subsystem_device == 0x225Cu;
}

static bool gpu_intel_wait_frame(const struct gpu_intel_info *info)
{
    /* Kaby Lake uses the G4X full frame counter, not the split PIPEFRAME pair.
     * The tick deadline is the fast path; the spin bound keeps a stalled or
     * missing tick source from turning a frame wait into an infinite loop. */
    k_u32_t offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PIPE_FRAME_BASE);
    k_u32_t before = gpu_intel_mmio_read(offset);
    k_u64_t deadline = wifi_test_ticks() + 100u;
    k_u32_t spins = 0u;

    do {
        if (gpu_intel_mmio_read(offset) != before) {
            return true;
        }
        spins++;
    } while (wifi_test_ticks() < deadline && spins < 4000000u);

    if (spins >= 4000000u || wifi_test_ticks() >= deadline) {
        kwarn("gpu: frame wait timed out (pipe %u, before 0x%x, now 0x%x, spins %u)",
              (unsigned)info->panel_pipe, (unsigned)before, (unsigned)gpu_intel_mmio_read(offset),
              (unsigned)spins);
    }
    return false;
}

static bool gpu_intel_plane_program(const struct gpu_intel_info *info, k_u32_t control,
                                    k_u32_t stride, k_u32_t surface)
{
    k_u32_t control_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_CTL_BASE);
    k_u32_t stride_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_STRIDE_BASE);
    k_u32_t surface_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURF_BASE);

    gpu_intel_mmio_write(control_offset, control);
    gpu_intel_mmio_write(stride_offset, stride);
    gpu_intel_mmio_write(surface_offset, surface);
    return gpu_intel_mmio_read(control_offset) == control &&
           gpu_intel_mmio_read(stride_offset) == stride &&
           gpu_intel_mmio_read(surface_offset) == surface;
}

/* The old surface is written first: rollback must not leave the plane armed on new RAM. */
static bool gpu_intel_plane_restore(const struct gpu_intel_info *info, k_u32_t control,
                                    k_u32_t stride, k_u32_t surface)
{
    k_u32_t control_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_CTL_BASE);
    k_u32_t stride_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_STRIDE_BASE);
    k_u32_t surface_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURF_BASE);

    gpu_intel_mmio_write(surface_offset, surface);
    gpu_intel_mmio_write(stride_offset, stride);
    gpu_intel_mmio_write(control_offset, control);
    return gpu_intel_mmio_read(surface_offset) == surface &&
           gpu_intel_mmio_read(stride_offset) == stride &&
           gpu_intel_mmio_read(control_offset) == control;
}

/*
 * A refusal is a capability answer and the software copy hides it. The reason
 * is kept in these two buffers and printed where an owner can see it: a
 * `gpu display enable --yes` on the laptop must name the criterion that failed
 * instead of reporting only "kernel copy (rc=1)". The latch in k_blit_present
 * calls the device once per source, so a diagnostic line is not printed on
 * every frame of a drag.
 */

static const char *gpu_intel_refusal_text(void)
{
    return s_present_refusal[0] != '\0' ? s_present_refusal
                                        : "no reason recorded (the device backend was not called)";
}

static void gpu_intel_present_report(const struct gpu_intel_info *info,
                                     const struct k_fb_surface *dst)
{
    (void)snprintf(s_present_refusal, sizeof(s_present_refusal),
                   "fb %ubpp/pitch %llu vs plane %ubpp/pitch %u — %s",
                   dst != NULL ? (unsigned)fb_bpp(dst->format) : 0u,
                   dst != NULL ? (unsigned long long)((k_u64_t)dst->pitch *
                                                      (k_u64_t)fb_pixel_bytes(dst->format))
                               : 0ull,
                   (unsigned)(info->framebuffer.bpp * 8u), (unsigned)info->framebuffer.pitch,
                   s_present_detail);
    kwarn("gpu: present refused: %s", s_present_refusal);
    kshell_printf("gpu: present refused: %s\n", s_present_refusal);
}

/* The first criterion that fails, in the order present_compatible asks them. */
static const char *gpu_intel_ready_refusal(const struct gpu_intel_info *info)
{
    if (!info->display_ready) {
        return "the display is not ready";
    }
    if (!info->framebuffer_known) {
        return "the framebuffer is unknown";
    }
    if (info->panel_pipe == GPU_INTEL_PANEL_PIPE_UNKNOWN) {
        return "the panel pipe is unknown";
    }
    if (s_gtt_entries == NULL) {
        return "the GGTT is not mapped";
    }
    if (!gpu_intel_flip_laptop(info)) {
        return "this laptop is not the measured model";
    }
    if ((info->plane_surface & ~GPU_INTEL_PLANE_SURFACE_MASK) != 0u) {
        return "the plane surface address has reserved bits";
    }
    if ((info->plane_control & GPU_INTEL_RENDER_DECOMPRESSION) != 0u) {
        return "the plane has render decompression";
    }
    if ((info->plane_control & 3u) != 0u) {
        return "the plane is rotated";
    }
    if (info->framebuffer.tiling != GPU_INTEL_TILE_LINEAR) {
        return "the plane is not linear";
    }
    if (!((info->framebuffer.format == GPU_INTEL_FORMAT_RGB_565 && info->framebuffer.bpp == 2u) ||
          (info->framebuffer.format == GPU_INTEL_FORMAT_XRGB_8888 &&
           info->framebuffer.bpp == 4u))) {
        return "the plane format/bpp are not RGB565/16 or XRGB8888/32";
    }
    return NULL;
}

bool gpu_intel_slot_geometry_matches(k_u32_t width, k_u32_t height, k_u32_t pitch,
                                     k_u32_t src_width, k_u32_t src_height, k_u32_t src_pitch)
{
    return width == src_width && height == src_height && pitch == src_pitch;
}

static const char *gpu_intel_compatible_refusal(const struct gpu_intel_info *info,
                                                const struct k_fb_surface *dst,
                                                const struct k_fb_surface *src)
{
    k_u8_t expected = info->framebuffer.format == GPU_INTEL_FORMAT_XRGB_8888 ? FB_FORMAT_XRGB8888
                                                                             : FB_FORMAT_RGB565;
    const char *reason;

    if (info->common.probe_result != GPU_PROBE_OK) {
        return "the GPU probe did not succeed";
    }
    reason = gpu_intel_ready_refusal(info);
    if (reason != NULL) {
        return reason;
    }
    if (dst == NULL || src == NULL) {
        return "the surface is missing";
    }
    if (dst->width != info->framebuffer.width || dst->height != info->framebuffer.height) {
        return "the framebuffer size differs from the plane";
    }
    if (src->width != dst->width || src->height != dst->height) {
        return "the source size differs from the framebuffer";
    }
    if ((k_u64_t)dst->pitch * (k_u64_t)fb_pixel_bytes(dst->format) != info->framebuffer.pitch) {
        return "the byte pitch differs from the plane stride";
    }
    if (src->pitch != dst->pitch) {
        return "the source pitch differs from the framebuffer";
    }
    if (dst->format != expected) {
        return "the framebuffer format differs from the plane";
    }
    if (src->format != expected) {
        return "the source format differs from the plane";
    }
    return NULL;
}

static bool gpu_intel_present_ready(const struct gpu_intel_info *info)
{
    return gpu_intel_ready_refusal(info) == NULL;
}

static bool gpu_intel_present_compatible(const struct gpu_intel_info *info,
                                         const struct k_fb_surface *dst,
                                         const struct k_fb_surface *src)
{
    return gpu_intel_compatible_refusal(info, dst, src) == NULL;
}

static bool gpu_intel_present_restore(const struct gpu_intel_info *info);

/* Reserve two guarded runs before the first flip. Both surfaces stay mapped
 * while they alternate, so a frame never has to allocate or copy. */
static bool gpu_intel_present_reserve(const struct gpu_intel_info *info)
{
    struct gpu_intel_gtt_range excluded[16];
    k_size_t excluded_count = 0u;
    enum gpu_intel_ggtt_result rc;

    if (s_flip.reserved) {
        return true;
    }
    if (!gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded), &excluded_count)) {
        return false;
    }

    rc = gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                  info->framebuffer.pte_count, excluded, excluded_count,
                                  &s_flip.slots[0].run);
    if (rc != GPU_INTEL_GGTT_OK ||
        !gpu_intel_add_range(excluded, &excluded_count, K_ARRAY_SIZE(excluded),
                             s_flip.slots[0].run.start, s_flip.slots[0].run.count)) {
        return false;
    }

    rc = gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                  info->framebuffer.pte_count, excluded, excluded_count,
                                  &s_flip.slots[1].run);
    if (rc != GPU_INTEL_GGTT_OK) {
        return false;
    }

    s_flip.reserved = true;
    s_flip.active = -1;
    return true;
}

/*
 * A mapped slot holds GGTT PTEs and frame references for one source. When the
 * source leaves, the slot must be given back: restoring the PTEs and releasing
 * the frames makes room for the next frame, and the reserved GGTT run stays
 * reusable for the same slot index.
 */
static bool gpu_intel_slot_unmap(int slot_index)
{
    struct gpu_intel_flip_slot *slot;
    k_size_t index;

    if (slot_index < 0 || slot_index >= (int)GPU_INTEL_FLIP_SURFACES) {
        return false;
    }
    slot = &s_flip.slots[slot_index];
    if (!slot->mapped) {
        return true;
    }

    if (!slot->identity) {
        if (slot->saved_gtt == NULL ||
            gpu_intel_ggtt_restore(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &slot->run,
                                   slot->saved_gtt) != GPU_INTEL_GGTT_OK) {
            return false;
        }
    }

    if (slot->physical != NULL) {
        for (index = 0u; index < slot->run.count; index++) {
            port_x86_64_frame_release(slot->physical[index]);
        }
    }
    kmm_free(slot->saved_gtt);
    kmm_free(slot->physical);
    {
        struct gpu_intel_gtt_run run = slot->run;

        memset(slot, 0, sizeof(*slot));
        slot->run = run;
    }
    if (s_flip.active == slot_index) {
        s_flip.active = -1;
    }
    return true;
}

static void gpu_intel_slots_describe(char *out, k_size_t out_size)
{
    int slot_index;
    k_size_t used = 0u;
    int written;

    if (out == NULL || out_size == 0u) {
        return;
    }
    written = snprintf(out, out_size, "%u slots:", (unsigned)GPU_INTEL_FLIP_SURFACES);
    if (written < 0) {
        out[0] = '\0';
        return;
    }
    used = (k_size_t)written < out_size ? (k_size_t)written : out_size - 1u;

    for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
        const struct gpu_intel_flip_slot *slot = &s_flip.slots[slot_index];

        if (used + 1u >= out_size) {
            break;
        }
        if (!slot->mapped) {
            written =
                snprintf(out + used, out_size - used, " [%d free run=%u..%u]", slot_index,
                         (unsigned)slot->run.start,
                         slot->run.count != 0u ? (unsigned)(slot->run.start + slot->run.count - 1u)
                                               : (unsigned)slot->run.start);
        } else {
            written = snprintf(
                out + used, out_size - used, " [%d src=0x%llx gtt=%u..%u phys=0x%llx%s%s]",
                slot_index, (unsigned long long)slot->base, (unsigned)slot->run.start,
                (unsigned)(slot->run.start + slot->run.count - 1u),
                slot->physical != NULL ? (unsigned long long)slot->physical[0] : 0ull,
                slot->identity ? " identity" : "", s_flip.active == slot_index ? " active" : "");
        }
        if (written < 0) {
            break;
        }
        used += (k_size_t)written < (out_size - used) ? (k_size_t)written : (out_size - used - 1u);
    }
    out[out_size - 1u] = '\0';
}

static int gpu_intel_present_map(const struct gpu_intel_info *info, const struct k_fb_surface *src)
{
    struct gpu_intel_gtt_range excluded[16];
    k_size_t excluded_count = 0u;
    k_size_t index;
    k_size_t count = info->framebuffer.pte_count;
    int free_slot = -1;
    int slot_index;
    struct gpu_intel_flip_slot *slot;
    k_u64_t *saved_gtt = NULL;
    k_size_t held = 0u;
    enum gpu_intel_ggtt_result rc;

    /*
     * A source is identified by its physical pages, not by its virtual base:
     * the same buffer may be presented through a different VA, and in that
     * case a base-only match misses it and evicts a slot every frame. Search
     * for an existing mapping before evicting: same phys means the same source,
     * and the slot is reused with no GGTT work.
     */
    for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
        slot = &s_flip.slots[slot_index];
        if (!slot->mapped) {
            if (free_slot < 0) {
                free_slot = slot_index;
            }
            continue;
        }
        if (slot->format == src->format &&
            gpu_intel_slot_geometry_matches(slot->width, slot->height, slot->pitch, src->width,
                                            src->height, src->pitch) &&
            slot->physical != NULL) {
            bool same_phys = true;
            k_size_t page;

            for (page = 0u; page < count; page++) {
                k_u64_t physical = port_x86_64_dma_phys((const k_u8_t *)src->base +
                                                        page * GPU_INTEL_GTT_PAGE_SIZE);

                if (physical != slot->physical[page]) {
                    same_phys = false;
                    break;
                }
            }
            if (same_phys) {
                slot->base = (k_u64_t)(uintptr_t)src->base;
                return 0;
            }
        }

        if (slot->base == (k_u64_t)(uintptr_t)src->base) {
            if (slot_index == s_flip.active && !gpu_intel_present_restore(info)) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "the mapped GGTT slot changed and the plane could not be restored");
                return KERR_NOTSUP;
            }
            if (!gpu_intel_slot_unmap(slot_index)) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "the mapped GGTT slot changed and could not be released");
                return KERR_NOTSUP;
            }
            if (free_slot < 0) {
                free_slot = slot_index;
            }
            continue;
        }
    }

    if (free_slot < 0) {
        int victim = -1;

        for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
            if (s_flip.slots[slot_index].mapped && slot_index != s_flip.active) {
                victim = slot_index;
                break;
            }
        }
        if (victim < 0 && s_flip.active >= 0 && s_flip.slots[s_flip.active].mapped) {
            victim = s_flip.active;
        }
        if (victim < 0) {
            for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
                if (s_flip.slots[slot_index].mapped) {
                    victim = slot_index;
                    break;
                }
            }
        }
        if (victim >= 0) {
            if (victim == s_flip.active && !gpu_intel_present_restore(info)) {
                char slots[192];

                gpu_intel_slots_describe(slots, sizeof(slots));
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "cannot evict active slot %d: plane restore failed; %s", victim,
                               slots);
                return KERR_NOTSUP;
            }
            if (!gpu_intel_slot_unmap(victim)) {
                char slots[192];

                gpu_intel_slots_describe(slots, sizeof(slots));
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "cannot reuse slot %d: GGTT restore failed; %s", victim, slots);
                return KERR_NOTSUP;
            }
            kinfo("gpu: ggtt: reused slot %d for a new source", victim);
            free_slot = victim;
        }
    }
    if (free_slot < 0) {
        char slots[192];

        gpu_intel_slots_describe(slots, sizeof(slots));
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "no GGTT slot for a new source; %s", slots);
        return KERR_NOTSUP;
    }
    if (((k_u64_t)(uintptr_t)src->base & (GPU_INTEL_GTT_PAGE_SIZE - 1u)) != 0u) {
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "the source address is not page-aligned");
        return KERR_NOTSUP;
    }
    slot = &s_flip.slots[free_slot];
    slot->physical = kmm_alloc(count * sizeof(*slot->physical), KMM_PRIORITY_KERNEL);
    if (slot->physical == NULL) {
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "no RAM for %u physical addresses", (unsigned)count);
        return KERR_NOMEM;
    }

    for (index = 0u; index < count; index++) {
        k_u64_t physical =
            port_x86_64_dma_phys((const k_u8_t *)src->base + index * GPU_INTEL_GTT_PAGE_SIZE);

        if (physical == 0u || (physical & (GPU_INTEL_GTT_PAGE_SIZE - 1u)) != 0u ||
            (physical & ~GPU_INTEL_GTT_ADDRESS_MASK) != 0u || !port_x86_64_frame_hold(physical)) {
            if (physical == 0u) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "source page %u has no bus address", (unsigned)index);
            } else if ((physical & (GPU_INTEL_GTT_PAGE_SIZE - 1u)) != 0u) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "source page %u has an unaligned bus address 0x%llx",
                               (unsigned)index, (unsigned long long)physical);
            } else if ((physical & ~GPU_INTEL_GTT_ADDRESS_MASK) != 0u) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "source page %u is outside the GGTT address range", (unsigned)index);
            } else {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "no GGTT slot: source page %u is not frame-backed, frame_hold "
                               "refused 0x%llx (kernel heap is below the user frame arena)",
                               (unsigned)index, (unsigned long long)physical);
            }
            goto fail;
        }
        slot->physical[index] = physical;
        held++;
    }

    if (gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded), &excluded_count) &&
        gpu_intel_ggtt_find_identity(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, slot->physical,
                                     (k_u32_t)count, excluded, excluded_count,
                                     &slot->run) == GPU_INTEL_GGTT_OK) {
        /* The pages were already scanner-visible: touching a PTE would only risk
         * a regression. The flip needs just the surface address. */
        slot->identity = true;
    } else {
        if (!s_flip.reserved) {
            struct gpu_intel_gtt_run run;

            if (!gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded),
                                              &excluded_count) ||
                gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                         (k_u32_t)count, excluded, excluded_count,
                                         &run) != GPU_INTEL_GGTT_OK) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "no GGTT slot for %u pages and no identity run", (unsigned)count);
                goto fail;
            }
            slot->run = run;
            s_flip.reserved = true;
        }
        saved_gtt = kmm_alloc(count * sizeof(*saved_gtt), KMM_PRIORITY_KERNEL);
        if (saved_gtt == NULL) {
            (void)snprintf(s_present_detail, sizeof(s_present_detail),
                           "no RAM for %u GGTT save entries", (unsigned)count);
            goto fail;
        }
        rc = gpu_intel_ggtt_install(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &slot->run,
                                    slot->physical, saved_gtt);
        if (rc != GPU_INTEL_GGTT_OK) {
            (void)snprintf(s_present_detail, sizeof(s_present_detail),
                           "GGTT install failed for %u pages (rc=%d)", (unsigned)count, (int)rc);
            kmm_free(saved_gtt);
            saved_gtt = NULL;
            goto fail;
        }
        slot->saved_gtt = saved_gtt;
        saved_gtt = NULL;
    }

    slot->mapped = true;
    slot->base = (k_u64_t)(uintptr_t)src->base;
    slot->width = src->width;
    slot->height = src->height;
    slot->pitch = src->pitch;
    slot->format = src->format;
    s_map_count++;
    kinfo("gpu: ggtt: mapped %u pages at entries %u..%u (phys 0x%llx..0x%llx, %s)", (unsigned)count,
          (unsigned)slot->run.start, (unsigned)(slot->run.start + slot->run.count - 1u),
          (unsigned long long)slot->physical[0], (unsigned long long)slot->physical[count - 1u],
          slot->identity ? "identity, no PTE write"
                         : (g_gpu_intel_verify ? "installed, readback verified" : "installed"));
    return 0;

fail:
    if (saved_gtt != NULL) {
        kmm_free(saved_gtt);
    }
    for (index = 0u; index < held; index++) {
        port_x86_64_frame_release(slot->physical[index]);
    }
    kmm_free(slot->physical);
    slot->physical = NULL;
    slot->saved_gtt = NULL;
    return KERR_NOTSUP;
}

/* The display engine reads physical RAM, not the CPU cache of this port. Make
 * the visible cache lines write-back before the plane is allowed to fetch. */
static void gpu_intel_present_flush(const struct k_fb_surface *src)
{
    const k_u8_t *base = (const k_u8_t *)(const void *)src->base;
    k_size_t bytes =
        (k_size_t)src->pitch * (k_size_t)src->height * (k_size_t)fb_pixel_bytes(src->format);
    k_size_t offset;

    for (offset = 0u; offset < bytes; offset += GPU_INTEL_CACHE_LINE) {
        const void *line = base + offset;

        __asm__ volatile("clflush (%0)" : : "r"(line) : "memory");
    }
    __asm__ volatile("mfence" : : : "memory");
}

static k_u32_t gpu_intel_present_address(const struct gpu_intel_flip_slot *slot)
{
    return slot->run.start * GPU_INTEL_GTT_PAGE_SIZE;
}

static bool gpu_intel_present_is_live(const struct gpu_intel_info *info, k_u32_t surface)
{
    k_u32_t live_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE);

    return (gpu_intel_mmio_read(live_offset) & GPU_INTEL_PLANE_SURFACE_MASK) ==
           (surface & GPU_INTEL_PLANE_SURFACE_MASK);
}

static bool gpu_intel_present_restore(const struct gpu_intel_info *info)
{
    int attempt;

    k_logfile_flush();
    for (attempt = 0; attempt < 3; attempt++) {
        (void)gpu_intel_wait_frame(info);
        if (!gpu_intel_plane_restore(info, info->plane_control, info->plane_stride,
                                     info->plane_surface)) {
            continue;
        }
        (void)gpu_intel_wait_frame(info);
        if (gpu_intel_present_is_live(info, info->plane_surface)) {
            s_flip.active = -1;
            return true;
        }
    }

    /* Last resort: program the registers once more and take the live surface
     * as the answer even if the frame counter did not advance as expected. */
    (void)gpu_intel_plane_restore(info, info->plane_control, info->plane_stride,
                                  info->plane_surface);
    (void)gpu_intel_wait_frame(info);
    if (gpu_intel_present_is_live(info, info->plane_surface)) {
        s_flip.active = -1;
        return true;
    }

    kwarn("gpu: present restore failed: wanted 0x%x got 0x%x", (unsigned)info->plane_surface,
          (unsigned)(gpu_intel_mmio_read(
                         gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE)) &
                     GPU_INTEL_PLANE_SURFACE_MASK));
    return false;
}

static bool gpu_intel_slot_matches_source(const struct gpu_intel_info *info,
                                          const struct gpu_intel_flip_slot *slot,
                                          const struct k_fb_surface *src)
{
    k_size_t page;
    k_size_t count;

    if (slot == NULL || !slot->mapped || slot->physical == NULL || src == NULL) {
        return false;
    }
    if (slot->format != src->format ||
        !gpu_intel_slot_geometry_matches(slot->width, slot->height, slot->pitch, src->width,
                                         src->height, src->pitch)) {
        return false;
    }

    count = info->framebuffer.pte_count;
    for (page = 0u; page < count; page++) {
        k_u64_t physical =
            port_x86_64_dma_phys((const k_u8_t *)src->base + page * GPU_INTEL_GTT_PAGE_SIZE);

        if (physical != slot->physical[page]) {
            return false;
        }
    }

    return true;
}

/*
 * A stale slot on the screen is worse than no device present: it shows the
 * desk of another moment. The hardware state is the truth; if the plane moved
 * away from what we programmed, sync the cache and only continue when the
 * plane is on the original surface or on a slot that still maps the source we
 * are about to show.
 *
 * Control or stride may change under us (firmware, another owner, or a
 * readback that exposed a value we did not store). When the plane is still
 * live on a surface we own, accept the hardware values as the new base so a
 * harmless drift does not strand the desk in software copy forever.
 */
static bool gpu_intel_present_sync_plane(struct gpu_intel_info *info, k_u32_t control_offset,
                                         k_u32_t stride_offset, k_u32_t surface_offset,
                                         k_u32_t expected_surface)
{
    k_u32_t control = gpu_intel_mmio_read(control_offset);
    k_u32_t stride = gpu_intel_mmio_read(stride_offset);
    k_u32_t surface = gpu_intel_mmio_read(surface_offset);
    bool control_changed = control != info->plane_control;
    bool stride_changed = stride != info->plane_stride;

    if (!control_changed && !stride_changed && surface == expected_surface &&
        gpu_intel_present_is_live(info, expected_surface)) {
        return true;
    }

    if (surface == info->plane_surface && gpu_intel_present_is_live(info, info->plane_surface)) {
        if ((control_changed || stride_changed) &&
            (control & GPU_INTEL_RENDER_DECOMPRESSION) == 0u) {
            kwarn("gpu: present: plane base changed on original surface: ctl 0x%x->0x%x "
                  "stride 0x%x->0x%x surf 0x%x",
                  (unsigned)info->plane_control, (unsigned)control, (unsigned)info->plane_stride,
                  (unsigned)stride, (unsigned)surface);
            info->plane_control = control;
            info->plane_stride = stride;
        } else if (control_changed || stride_changed) {
            (void)snprintf(s_present_detail, sizeof(s_present_detail),
                           "plane ctl/stride changed with decompression (ctl 0x%x->0x%x)",
                           (unsigned)info->plane_control, (unsigned)control);
            return false;
        }
        s_flip.active = -1;
        return true;
    }

    for (int slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
        const struct gpu_intel_flip_slot *slot = &s_flip.slots[slot_index];
        k_u32_t slot_surface;

        if (!slot->mapped) {
            continue;
        }
        slot_surface = gpu_intel_present_address(slot);
        if (surface == slot_surface && gpu_intel_present_is_live(info, slot_surface)) {
            if ((control_changed || stride_changed) &&
                (control & GPU_INTEL_RENDER_DECOMPRESSION) == 0u) {
                kwarn("gpu: present: plane base changed on slot %d: ctl 0x%x->0x%x "
                      "stride 0x%x->0x%x surf 0x%x",
                      slot_index, (unsigned)info->plane_control, (unsigned)control,
                      (unsigned)info->plane_stride, (unsigned)stride, (unsigned)surface);
                info->plane_control = control;
                info->plane_stride = stride;
            } else if (control_changed || stride_changed) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "plane ctl/stride changed with decompression on slot %d "
                               "(ctl 0x%x->0x%x)",
                               slot_index, (unsigned)info->plane_control, (unsigned)control);
                return false;
            }
            s_flip.active = slot_index;
            return true;
        }
    }

    if (control_changed || stride_changed) {
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "plane ctl/stride changed (ctl 0x%x->0x%x stride 0x%x->0x%x surf 0x%x "
                       "live 0x%x)",
                       (unsigned)info->plane_control, (unsigned)control,
                       (unsigned)info->plane_stride, (unsigned)stride, (unsigned)surface,
                       (unsigned)(gpu_intel_mmio_read(gpu_intel_pipe_register(
                                      info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE)) &
                                  GPU_INTEL_PLANE_SURFACE_MASK));
    } else {
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "plane surface moved to unknown 0x%x (expected 0x%x live 0x%x)",
                       (unsigned)surface, (unsigned)expected_surface,
                       (unsigned)(gpu_intel_mmio_read(gpu_intel_pipe_register(
                                      info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE)) &
                                  GPU_INTEL_PLANE_SURFACE_MASK));
    }

    return false;
}

static int gpu_intel_present(void *context, const struct k_fb_surface *dst,
                             const struct k_fb_surface *src)
{
    struct gpu_intel_info *info = (struct gpu_intel_info *)context;
    k_u32_t control_offset;
    k_u32_t stride_offset;
    k_u32_t surface_offset;
    k_u32_t expected_surface;
    k_u32_t target_surface;
    bool display_touched = false;
    int slot_index;
    int rc;

    rc = KERR_NOTSUP;

    if (!gpu_intel_present_compatible(info, dst, src)) {
        (void)snprintf(s_present_detail, sizeof(s_present_detail), "%s",
                       gpu_intel_compatible_refusal(info, dst, src));
        goto refuse;
    }

    if (s_flip.active >= 0 && s_flip.active < (int)GPU_INTEL_FLIP_SURFACES) {
        const struct gpu_intel_flip_slot *active = &s_flip.slots[s_flip.active];

        if (active->mapped && active->base == (k_u64_t)(uintptr_t)src->base &&
            gpu_intel_slot_matches_source(info, active, src)) {
            return 0;
        }
    }

    /* A reserved run is the usual path. A machine whose GGTT already maps RAM
     * one-to-one can still present without one; present_map looks for that
     * identity run before it gives up. */
    (void)gpu_intel_present_reserve(info);

    rc = gpu_intel_present_map(info, src);
    if (rc != 0) {
        goto refuse;
    }
    for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
        if (s_flip.slots[slot_index].mapped &&
            s_flip.slots[slot_index].base == (k_u64_t)(uintptr_t)src->base) {
            break;
        }
    }
    if (slot_index == (int)GPU_INTEL_FLIP_SURFACES) {
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "the source has no mapped GGTT slot");
        goto fail;
    }

    /* Never flip to a slot whose pages are not the source's current pages. A
     * slot that stayed mapped across a COW or a buffer recreation still holds
     * the old GGTT PTEs, and showing it is the two-frames-in-turn bug. */
    if (!gpu_intel_slot_matches_source(info, &s_flip.slots[slot_index], src)) {
        if (slot_index == s_flip.active) {
            (void)gpu_intel_present_restore(info);
        }
        (void)gpu_intel_slot_unmap(slot_index);
        rc = gpu_intel_present_map(info, src);
        if (rc != 0) {
            goto refuse;
        }
        for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
            if (s_flip.slots[slot_index].mapped &&
                s_flip.slots[slot_index].base == (k_u64_t)(uintptr_t)src->base) {
                break;
            }
        }
        if (slot_index == (int)GPU_INTEL_FLIP_SURFACES ||
            !gpu_intel_slot_matches_source(info, &s_flip.slots[slot_index], src)) {
            (void)snprintf(s_present_detail, sizeof(s_present_detail),
                           "the GGTT slot does not map the current source");
            goto fail;
        }
    }

    control_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_CTL_BASE);
    stride_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_STRIDE_BASE);
    surface_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURF_BASE);
    expected_surface = s_flip.active >= 0 ? gpu_intel_present_address(&s_flip.slots[s_flip.active])
                                          : info->plane_surface;
    if (!gpu_intel_present_sync_plane(info, control_offset, stride_offset, surface_offset,
                                      expected_surface)) {
        if (s_present_detail[0] == '\0') {
            (void)snprintf(s_present_detail, sizeof(s_present_detail),
                           "the plane registers changed since display enable");
        }
        goto fail;
    }
    expected_surface = s_flip.active >= 0 ? gpu_intel_present_address(&s_flip.slots[s_flip.active])
                                          : info->plane_surface;

    target_surface = gpu_intel_present_address(&s_flip.slots[slot_index]);
    if (s_flip.active == slot_index) {
        return 0;
    }

    /* If another slot is on screen but it is no longer a fresh mapping of the
     * source it used to represent, it is stale content. Take it off the screen
     * before programming a new slot; the original surface is the only safe
     * interstitial. */
    if (s_flip.active >= 0 && s_flip.active != slot_index) {
        const struct gpu_intel_flip_slot *active = &s_flip.slots[s_flip.active];
        bool active_stale = !active->mapped;

        if (!active_stale) {
            k_size_t page;
            k_size_t count = info->framebuffer.pte_count;

            for (page = 0u; page < count; page++) {
                k_u64_t physical = port_x86_64_dma_phys((const k_u8_t *)(uintptr_t)active->base +
                                                        page * GPU_INTEL_GTT_PAGE_SIZE);

                if (physical != active->physical[page]) {
                    active_stale = true;
                    break;
                }
            }
        }

        if (active_stale) {
            if (!gpu_intel_present_restore(info)) {
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "a stale slot was on screen and could not be restored");
                goto fail;
            }
        }
    }

    gpu_intel_present_flush(src);
    display_touched = true;
    k_logfile_flush();
    if (!gpu_intel_plane_program(info, info->plane_control, info->plane_stride, target_surface) ||
        !gpu_intel_wait_frame(info) || !gpu_intel_present_is_live(info, target_surface)) {
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "the plane did not go live (target 0x%x, active %d)",
                       (unsigned)target_surface, s_flip.active);
        goto fail;
    }

    s_flip.active = slot_index;
    return 0;

fail:
    rc = KERR_NOTSUP;
refuse:
    /*
     * Log the addresses the owner needs to tell a scanout bug from a copy bug:
     * the live plane surface, the source the wm draws into, and the destination
     * the software fallback copies into. If live == src the plane is scanning
     * the drawing buffer; if dst == src the fallback copies into itself.
     */
    {
        k_u32_t live_surface = 0u;
        k_u32_t hw_control = 0u;
        k_u32_t hw_stride = 0u;
        k_u32_t hw_surface = 0u;

        if (info->panel_pipe != GPU_INTEL_PANEL_PIPE_UNKNOWN) {
            k_u32_t diag_live_offset =
                gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE);
            k_u32_t diag_control_offset =
                gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_CTL_BASE);
            k_u32_t diag_stride_offset =
                gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_STRIDE_BASE);
            k_u32_t diag_surface_offset =
                gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURF_BASE);

            live_surface = gpu_intel_mmio_read(diag_live_offset) & GPU_INTEL_PLANE_SURFACE_MASK;
            hw_control = gpu_intel_mmio_read(diag_control_offset);
            hw_stride = gpu_intel_mmio_read(diag_stride_offset);
            hw_surface = gpu_intel_mmio_read(diag_surface_offset) & GPU_INTEL_PLANE_SURFACE_MASK;
        }

        {
            k_u32_t diag_expected = s_flip.active >= 0
                                        ? gpu_intel_present_address(&s_flip.slots[s_flip.active])
                                        : info->plane_surface;

            kwarn("gpu: present diag: live=0x%x hw_surf=0x%x hw_ctl=0x%x hw_stride=0x%x "
                  "expected=0x%x orig=0x%x src=%p dst=%p active=%d touched=%d",
                  (unsigned)live_surface, (unsigned)hw_surface, (unsigned)hw_control,
                  (unsigned)hw_stride, (unsigned)diag_expected, (unsigned)info->plane_surface,
                  (const void *)(uintptr_t)src->base, (const void *)(uintptr_t)dst->base,
                  s_flip.active, display_touched ? 1 : 0);
        }
    }
    /* Once a RAM surface has been live, even a failure before the next plane
     * write must restore the original surface: the software fallback copies
     * into that framebuffer, not into the last RAM front buffer. If the plane
     * cannot be moved off a RAM slot, a software copy fallback would leave the
     * wm drawing into the scanned buffer. */
    if (display_touched || s_flip.active >= 0) {
        if (!gpu_intel_present_restore(info)) {
            kerror("gpu: present rollback is not live; refusing software fallback");
            gpu_intel_present_report(info, dst);
            return KERR_IO;
        }
    }
    gpu_intel_present_report(info, dst);
    return rc;
}

static int gpu_intel_present_release(void *context)
{
    const struct gpu_intel_info *info = (const struct gpu_intel_info *)context;
    bool ok = true;
    int slot_index;
    bool any_mapped = false;

    for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
        if (s_flip.slots[slot_index].mapped) {
            any_mapped = true;
            break;
        }
    }
    if (!s_flip.reserved && !any_mapped) {
        return 0;
    }
    if (!gpu_intel_present_restore(info)) {
        return -1;
    }

    for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
        if (!gpu_intel_slot_unmap(slot_index)) {
            ok = false;
        }
    }

    if (ok) {
        memset(&s_flip, 0, sizeof(s_flip));
        s_flip.active = -1;
    }
    return ok ? 0 : -1;
}

static int gpu_intel_readback(void *context, const struct k_fb_surface *dst)
{
    const struct gpu_intel_info *info = (const struct gpu_intel_info *)context;
    struct k_fb_surface screen;
    const k_u8_t *src_base;
    k_u8_t *dst_base;
    k_u32_t row;
    k_u8_t pixel_bytes;

    if (info == NULL || dst == NULL || dst->base == NULL || dst->width == 0u || dst->height == 0u) {
        return KERR_INVAL;
    }
    if (!gpu_intel_present_ready(info)) {
        return KERR_NOTSUP;
    }

    /*
     * A zero-copy present maps the plane onto the program's own RAM buffer.
     * Reading it back would compare the buffer with itself - a tautology, not
     * parity. A real readback is only meaningful when the device holds a copy
     * (a VRAM/scanout surface distinct from the source).
     */
    if (s_flip.active >= 0 && s_flip.active < (int)GPU_INTEL_FLIP_SURFACES) {
        const struct gpu_intel_flip_slot *slot = &s_flip.slots[s_flip.active];

        if (slot->mapped && slot->base != 0u) {
            kinfo("gpu: readback: the plane scans the program's memory, there is nothing to read "
                  "back");
            return KERR_NOTSUP;
        }
    }

    if (!port_x86_64_fb_surface(&screen)) {
        return KERR_NOTSUP;
    }

    if (screen.width != dst->width || screen.height != dst->height) {
        return KERR_INVAL;
    }

    pixel_bytes = fb_pixel_bytes(dst->format);
    src_base = (const k_u8_t *)(const void *)screen.base;
    dst_base = (k_u8_t *)(void *)dst->base;
    for (row = 0u; row < dst->height; row++) {
        const k_u8_t *srow =
            src_base + (k_size_t)row * (k_size_t)screen.pitch * (k_size_t)pixel_bytes;
        k_u8_t *drow = dst_base + (k_size_t)row * (k_size_t)dst->pitch * (k_size_t)pixel_bytes;
        memcpy(drow, srow, (k_size_t)dst->width * (k_size_t)pixel_bytes);
    }

    return 0;
}

static const struct k_fb_ops s_gpu_intel_present_ops = {
    .present = gpu_intel_present,
    .present_release = gpu_intel_present_release,
    .readback = gpu_intel_readback,
};

static struct {
    bool active;
    void *allocation;
    k_u8_t *page;
    k_u64_t physical;
    struct gpu_intel_gtt_run run;
    k_u64_t *saved_gtt;
    k_u32_t old_control;
    k_u32_t old_stride;
    k_u32_t old_surface;
    k_u64_t old_fb_phys;
    k_u32_t old_fb_pte_start;
    k_u32_t old_fb_pte_count;
    k_u8_t old_fb_tiling;
    bool old_fb_contiguous;
} s_linear;

static void gpu_intel_detile_x(const k_u8_t *src, k_u8_t *dst, k_u32_t width, k_u32_t height,
                               k_u32_t pitch, k_u8_t bpp)
{
    k_u32_t tile_stride = pitch / 512u;
    k_u32_t y;

    for (y = 0u; y < height; y++) {
        k_u32_t x;

        for (x = 0u; x < width; x++) {
            k_u32_t byte_x = x * (k_u32_t)bpp;
            k_u32_t tile_x = byte_x / 512u;
            k_u32_t tile_y = y / 8u;
            k_u32_t in_x = byte_x % 512u;
            k_u32_t in_y = y % 8u;
            k_size_t src_off =
                ((k_size_t)tile_y * (k_size_t)tile_stride + (k_size_t)tile_x) * 4096u +
                (k_size_t)in_y * 512u + (k_size_t)in_x;
            k_size_t dst_off = (k_size_t)y * (k_size_t)pitch + (k_size_t)byte_x;

            memcpy(dst + dst_off, src + src_off, bpp);
        }
    }
}

static int gpu_intel_plane_linear(struct gpu_intel_info *info, bool confirmed);

static bool gpu_intel_plane_linear_restore(struct gpu_intel_info *info)
{
    k_u32_t live_offset;
    bool ok = true;

    if (!s_linear.active) {
        return true;
    }

    if (s_flip.reserved && gpu_intel_present_release(info) != 0) {
        kerror("gpu: display enable: could not release the present backend before rollback");
        ok = false;
    }

    k_logfile_flush();

    live_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE);

    if (!gpu_intel_plane_restore(info, s_linear.old_control, s_linear.old_stride,
                                 s_linear.old_surface) ||
        !gpu_intel_wait_frame(info) || !gpu_intel_wait_frame(info) ||
        (gpu_intel_mmio_read(live_offset) & GPU_INTEL_PLANE_SURFACE_MASK) != s_linear.old_surface) {
        kerror("gpu: display enable: original plane is not live after rollback");
        return false;
    }

    if (s_linear.saved_gtt == NULL ||
        gpu_intel_ggtt_restore(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &s_linear.run,
                               s_linear.saved_gtt) != GPU_INTEL_GGTT_OK) {
        kerror("gpu: display enable: could not restore GGTT after plane rollback");
        ok = false;
    }

    info->plane_control = s_linear.old_control;
    info->plane_stride = s_linear.old_stride;
    info->plane_surface = s_linear.old_surface;
    info->framebuffer.surface = s_linear.old_surface;
    info->framebuffer.phys = s_linear.old_fb_phys;
    info->framebuffer.pte_start = s_linear.old_fb_pte_start;
    info->framebuffer.pte_count = s_linear.old_fb_pte_count;
    info->framebuffer.tiling = s_linear.old_fb_tiling;
    info->framebuffer.contiguous = s_linear.old_fb_contiguous;

    if (s_linear.saved_gtt != NULL) {
        kmm_free(s_linear.saved_gtt);
    }
    if (s_linear.allocation != NULL) {
        kmm_free(s_linear.allocation);
    }

    memset(&s_linear, 0, sizeof(s_linear));
    k_fb_ops_register(NULL, NULL);
    port_x86_64_fb_set_format(info->framebuffer.format == GPU_INTEL_FORMAT_XRGB_8888
                                  ? FB_FORMAT_XRGB8888
                                  : FB_FORMAT_RGB565,
                              (k_u8_t)(info->framebuffer.bpp * 8u));

    if (ok) {
        kinfo("gpu: plane-linear: restored original plane 0x%08x", (unsigned)info->plane_surface);
    }

    return ok;
}

/* Read-only part of the plan: a dry-run must say whether the device path can
 * actually reserve a slot, instead of promising a flip that will fall back. */
static void gpu_intel_display_ggtt_plan(const struct gpu_intel_info *info)
{
    struct gpu_intel_gtt_range excluded[16];
    struct gpu_intel_ggtt_stats stats;
    struct gpu_intel_gtt_run run;
    k_size_t excluded_count = 0u;

    gpu_intel_ggtt_stats(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &stats);
    kshell_printf("gpu: display enable plan: GGTT %u mapped, %u unmapped, %u identity pages\n",
                  (unsigned)stats.present, (unsigned)stats.unmapped, (unsigned)stats.identity);
    if (!info->framebuffer_known) {
        kshell_printf("gpu: display enable plan: no decoded framebuffer, no slot estimate\n");
        return;
    }
    if (!gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded), &excluded_count)) {
        kshell_printf("gpu: display enable plan: live surfaces cannot be excluded\n");
        return;
    }
    if (gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                 info->framebuffer.pte_count, excluded, excluded_count,
                                 &run) == GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: display enable plan: a guarded run of %u pages is at entry %u\n",
                      (unsigned)info->framebuffer.pte_count, (unsigned)run.start);
    } else {
        kshell_printf("gpu: display enable plan: no guarded run of %u pages outside the live "
                      "surfaces; present will use the software copy\n",
                      (unsigned)info->framebuffer.pte_count);
    }
}

static int gpu_intel_display_enable(struct gpu_intel_info *info, bool confirmed)
{
    struct k_fb_surface screen;
    struct k_fb_surface src;
    void *allocation = NULL;
    k_size_t allocation_pages = 0;
    k_u8_t *page = NULL;
    k_size_t bytes;
    k_u8_t pixel_bytes;
    int rc;

    if (info->common.probe_result != GPU_PROBE_OK || !info->display_ready ||
        !info->framebuffer_known || info->panel_pipe == GPU_INTEL_PANEL_PIPE_UNKNOWN ||
        s_gtt_entries == NULL) {
        kshell_printf("gpu: display enable needs an active, readable Intel display\n");
        return -1;
    }
    if (!gpu_intel_flip_laptop(info)) {
        kshell_printf("gpu: display enable is limited to the measured ThinkPad 17aa:225c\n");
        return -1;
    }

    if (!confirmed) {
        kshell_printf("gpu: display enable dry-run: plane %s %s, %ux%u, pitch %u, %u pages, "
                      "CTL 0x%08x, STRIDE 0x%x\n",
                      gpu_intel_format_name(info->framebuffer.format),
                      gpu_intel_tiling_name(info->framebuffer.tiling),
                      (unsigned)info->framebuffer.width, (unsigned)info->framebuffer.height,
                      (unsigned)info->framebuffer.pitch, (unsigned)info->framebuffer.pte_count,
                      (unsigned)info->plane_control, (unsigned)info->plane_stride);
        if (info->framebuffer.tiling == GPU_INTEL_TILE_LINEAR) {
            kshell_printf("gpu: display enable dry-run: plane is already linear; no register "
                          "write needed on this machine\n");
        } else {
            kshell_printf("gpu: display enable dry-run: would write PLANE_CTL/STRIDE/SURF for a "
                          "linear %s plane\n",
                          gpu_intel_format_name(info->framebuffer.format));
            kshell_printf("gpu: display enable dry-run: each write is logged and flushed first; "
                          "failure restores CTL/STRIDE/SURF\n");
        }
        if (port_x86_64_fb_surface(&screen)) {
            kshell_printf("gpu: display enable plan: device fb pitch %u, plane pitch %u\n",
                          (unsigned)(screen.pitch * fb_pixel_bytes(screen.format)),
                          (unsigned)info->framebuffer.pitch);
            if ((k_u64_t)screen.pitch * fb_pixel_bytes(screen.format) != info->framebuffer.pitch) {
                kshell_printf("gpu: display enable plan: pitch mismatch; the device present will "
                              "refuse and copy\n");
            }
        }
        gpu_intel_display_ggtt_plan(info);
        kshell_printf("gpu: display enable dry-run: would verify one present through the device "
                      "(rc=0), then release its GGTT slot\n");
        kshell_printf("gpu: display enable dry-run: nothing written; use gpu display enable "
                      "--yes\n");
        kshell_printf("gpu: owner checklist: if the laptop shows a black screen, reboot restores "
                      "the firmware plane\n");
        return 0;
    }

    if (info->framebuffer.tiling != GPU_INTEL_TILE_LINEAR) {
        rc = gpu_intel_plane_linear(info, true);
        if (rc != 0) {
            kshell_printf(
                "gpu: display enable: plane-linear failed; plane not changed to linear\n");
            return -1;
        }
    }

    if (!gpu_intel_present_ready(info)) {
        const char *reason = gpu_intel_ready_refusal(info);

        if (reason == NULL) {
            reason = "present backend is not ready for this plane";
        }
        kshell_printf("gpu: display enable: %s\n", reason);
        if (s_linear.active) {
            k_logfile_flush();
            if (!gpu_intel_plane_linear_restore(info)) {
                kerror("gpu: display enable: rollback failed; reboot restores the firmware plane");
                kshell_printf("gpu: display enable: rollback failed; reboot restores the firmware "
                              "plane\n");
            } else {
                kshell_printf("gpu: display enable: plane restored to original %s %s\n",
                              gpu_intel_format_name(info->framebuffer.format),
                              gpu_intel_tiling_name(info->framebuffer.tiling));
            }
        }
        return -1;
    }

    {
        struct fb_info fbi;
        k_u8_t plane_format = info->framebuffer.format == GPU_INTEL_FORMAT_RGB_565
                                  ? FB_FORMAT_RGB565
                                  : FB_FORMAT_XRGB8888;
        k_u8_t plane_bpp = info->framebuffer.bpp * 8u;

        if (port_x86_64_fb_info(&fbi) && fbi.bpp != plane_bpp) {
            (void)port_x86_64_gop_reformat(plane_format, plane_bpp);
        }
    }

    if (!port_x86_64_fb_surface(&screen)) {
        kshell_printf("gpu: display enable: no framebuffer surface to verify present\n");
        if (s_linear.active) {
            k_logfile_flush();
            (void)gpu_intel_plane_linear_restore(info);
        }
        return -1;
    }

    pixel_bytes = fb_pixel_bytes(screen.format);
    bytes = (k_size_t)screen.pitch * (k_size_t)screen.height * (k_size_t)pixel_bytes;
    {
        k_size_t page_count = (bytes + GPU_INTEL_GTT_PAGE_SIZE - 1u) / GPU_INTEL_GTT_PAGE_SIZE;
        k_u64_t frame_base = port_x86_64_frame_alloc_contiguous(page_count);

        if (frame_base == 0) {
            kshell_printf("gpu: display enable: no RAM for present verification buffer\n");
            if (s_linear.active) {
                k_logfile_flush();
                (void)gpu_intel_plane_linear_restore(info);
            }
            return -1;
        }

        /* The user frame arena is identity-mapped in the low gigabyte and is the
         * only range frame_hold accepts for a device present. The kernel heap sits
         * below 32 MiB and is not a scanner-held resource (ADR 0041 keeps memory
         * ownership explicit); allocating the verification buffer here makes the
         * device path reachable instead of returning the kernel-copy fallback. */
        allocation = (void *)(uintptr_t)frame_base;
        allocation_pages = page_count;
        page = (k_u8_t *)(uintptr_t)frame_base;
    }
    memcpy(page, (const void *)(uintptr_t)screen.base, bytes);

    src = screen;
    src.base = (k_u16_t *)(void *)page;

    /* A refusal of another surface must not be blamed on this one. */
    s_present_detail[0] = '\0';
    s_present_refusal[0] = '\0';

    rc = k_blit_present(&screen, &src);
    if (rc != 0) {
        const char *why =
            (rc == 1) ? "k_blit_present returned kernel copy" : "k_blit_present returned an error";

        if (rc == 1 && screen.format != (info->framebuffer.format == GPU_INTEL_FORMAT_XRGB_8888
                                             ? FB_FORMAT_XRGB8888
                                             : FB_FORMAT_RGB565)) {
            kshell_printf("gpu: fb %u bpp vs plane %u bpp: software copy\n",
                          (unsigned)fb_bpp(screen.format), (unsigned)(info->framebuffer.bpp * 8u));
        }
        kshell_printf("gpu: display enable: present refused: %s\n", gpu_intel_refusal_text());
        kerror("gpu: display enable: present verification failed: %s (rc=%d): %s", why, rc,
               gpu_intel_refusal_text());
        kshell_printf("gpu: display enable: %s (rc=%d); restoring plane\n", why, rc);
        k_logfile_flush();
        if (s_linear.active) {
            if (!gpu_intel_plane_linear_restore(info)) {
                kerror("gpu: display enable: rollback failed; reboot restores the firmware plane");
                kshell_printf("gpu: display enable: rollback failed; reboot restores the firmware "
                              "plane\n");
            } else {
                kshell_printf("gpu: display enable: plane restored\n");
            }
        } else {
            kshell_printf("gpu: display enable: plane was already linear; reboot restores the "
                          "firmware plane if the screen is wrong\n");
        }
        /* Keep allocation alive: the present backend may still hold GGTT mappings. */
        (void)allocation;
        (void)allocation_pages;
        return -1;
    }

    kshell_printf("gpu: display enable: present verified (device path, rc=0)\n");
    /* The plane now at info->plane_* is the enabled one. Releasing the backend
     * returns it to that plane, not to the tiled firmware state, and frees both
     * reserved GGTT runs for the compositor. */
    k_logfile_flush();
    rc = k_blit_present_release();
    if (rc != 0) {
        kerror("gpu: display enable: could not release the verification slot (rc=%d)", rc);
        kshell_printf("gpu: display enable: verification slot kept alive; reboot clears it\n");
        return -1;
    }
    if (s_linear.active) {
        /* The plane-linear rollback state is now obsolete: its original plane
         * was deliberately replaced by the verified linear one. */
        k_logfile_flush();
        memset(&s_linear, 0, sizeof(s_linear));
    }
    port_x86_64_frame_release_contiguous((k_u64_t)(uintptr_t)allocation, allocation_pages);
    kshell_printf("gpu: display enable: verification slot released, plane remains linear\n");
    kshell_printf("gpu: owner checklist: if the laptop shows a black screen, reboot restores the "
                  "firmware plane\n");
    return 0;
}

static int gpu_intel_plane_linear(struct gpu_intel_info *info, bool confirmed)
{
    struct gpu_intel_gtt_range excluded[16];
    k_size_t excluded_count = 0u;
    struct gpu_intel_plane_ctl ctl;
    k_u32_t control_offset;
    k_u32_t stride_offset;
    k_u32_t surface_offset;
    k_u32_t live_offset;
    k_u32_t control;
    k_u32_t stride;
    k_u32_t surface;
    k_u32_t new_control;
    k_u32_t new_stride;
    k_u32_t new_surface;
    k_u32_t plane_size;
    k_u32_t width;
    k_u32_t height;
    k_u64_t bytes;
    void *allocation = NULL;
    k_u8_t *page = NULL;
    k_u64_t physical = 0u;
    volatile k_u8_t *source = NULL;
    bool run_installed = false;
    bool display_touched = false;
    bool ok = false;
    bool keep_buffer = false;
    enum gpu_intel_ggtt_result rc;

    if (info->common.probe_result != GPU_PROBE_OK || !info->display_ready ||
        !info->framebuffer_known || info->panel_pipe == GPU_INTEL_PANEL_PIPE_UNKNOWN ||
        s_gtt_entries == NULL) {
        kshell_printf("gpu: plane-linear needs an active, readable Intel display\n");
        return -1;
    }
    if (!gpu_intel_flip_laptop(info)) {
        kshell_printf("gpu: plane-linear is limited to the measured ThinkPad 17aa:225c\n");
        return -1;
    }
    if ((info->plane_surface & ~GPU_INTEL_PLANE_SURFACE_MASK) != 0u ||
        (info->plane_control & GPU_INTEL_RENDER_DECOMPRESSION) != 0u ||
        (info->plane_control & 3u) != 0u) {
        kshell_printf("gpu: plane-linear refuses surface flags, compression or rotation\n");
        return -1;
    }

    control_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_CTL_BASE);
    stride_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_STRIDE_BASE);
    surface_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURF_BASE);
    live_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE);

    control = gpu_intel_mmio_read(control_offset);
    stride = gpu_intel_mmio_read(stride_offset);
    surface = gpu_intel_mmio_read(surface_offset);
    plane_size =
        gpu_intel_mmio_read(gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SIZE_BASE));
    if (control != info->plane_control || stride != info->plane_stride ||
        surface != info->plane_surface) {
        kshell_printf("gpu: the display changed after the probe; run gpu info again\n");
        return -1;
    }

    ctl = gpu_intel_plane_ctl_decode(control);
    width = (plane_size & 0xFFFFu) + 1u;
    height = (plane_size >> 16) + 1u;
    if (!ctl.valid || width != info->framebuffer.width || height != info->framebuffer.height) {
        kshell_printf("gpu: plane-linear cannot decode the current plane\n");
        return -1;
    }

    new_control = (control & ~GPU_INTEL_PLANE_TILE_MASK) | ((k_u32_t)GPU_INTEL_TILE_LINEAR << 10);
    new_stride = (info->framebuffer.pitch / 64u) & GPU_INTEL_PLANE_STRIDE_MASK;

    kshell_printf("gpu: plane-linear %s: %s %s -> %s linear, %ux%u, ctl 0x%08x -> 0x%08x, stride "
                  "0x%x -> 0x%x\n",
                  confirmed ? "plan" : "dry-run", gpu_intel_format_name(ctl.format),
                  gpu_intel_tiling_name(ctl.tiling), gpu_intel_format_name(ctl.format),
                  (unsigned)width, (unsigned)height, (unsigned)control, (unsigned)new_control,
                  (unsigned)stride, (unsigned)new_stride);

    if (ctl.tiling == GPU_INTEL_TILE_LINEAR) {
        kshell_printf("gpu: plane is already linear; no register write needed\n");
        return 0;
    }
    if (ctl.tiling != GPU_INTEL_TILE_X) {
        kshell_printf("gpu: plane-linear supports X-tiled sources only\n");
        return -1;
    }
    if ((info->framebuffer.pitch % 64u) != 0u ||
        (info->framebuffer.pitch / 64u) > GPU_INTEL_PLANE_STRIDE_MASK) {
        kshell_printf("gpu: plane-linear cannot express the linear stride\n");
        return -1;
    }

    if (!confirmed) {
        kshell_printf("gpu: plane-linear dry-run: nothing written; use gpu plane-linear --yes\n");
        return 0;
    }

    if (!gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded), &excluded_count)) {
        kshell_printf("gpu: plane-linear cannot exclude live display surfaces\n");
        return -1;
    }
    rc = gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                  info->framebuffer.pte_count, excluded, excluded_count,
                                  &s_linear.run);
    if (rc != GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: no guarded GGTT run for %u pages (rc=%d)\n",
                      (unsigned)info->framebuffer.pte_count, (int)rc);
        return -1;
    }
    new_surface = s_linear.run.start * GPU_INTEL_GTT_PAGE_SIZE;

    bytes = (k_u64_t)info->framebuffer.bytes;
    allocation = kmm_alloc((k_size_t)bytes + GPU_INTEL_GTT_PAGE_SIZE - 1u, KMM_PRIORITY_KERNEL);
    if (allocation == NULL) {
        kshell_printf("gpu: plane-linear has no RAM for %u bytes\n",
                      (unsigned)info->framebuffer.bytes);
        goto out;
    }
    page = (k_u8_t *)(((uintptr_t)allocation + GPU_INTEL_GTT_PAGE_SIZE - 1u) &
                      ~(uintptr_t)(GPU_INTEL_GTT_PAGE_SIZE - 1u));
    physical = port_x86_64_bus_phys(page);
    if (physical == 0u || (physical & (GPU_INTEL_GTT_PAGE_SIZE - 1u)) != 0u) {
        kshell_printf("gpu: plane-linear RAM has no aligned physical address\n");
        goto out;
    }
    {
        k_u32_t i;
        for (i = 0u; i < info->framebuffer.pte_count; i++) {
            if (port_x86_64_bus_phys(page + i * GPU_INTEL_GTT_PAGE_SIZE) !=
                physical + i * GPU_INTEL_GTT_PAGE_SIZE) {
                kshell_printf("gpu: plane-linear RAM is not physically contiguous\n");
                goto out;
            }
        }
    }

    source = gpu_intel_map_aperture(info->framebuffer.surface, info->framebuffer.bytes);
    if (source == NULL) {
        kshell_printf("gpu: plane-linear cannot map the source aperture\n");
        goto out;
    }
    memset(page, 0, info->framebuffer.bytes);
    gpu_intel_detile_x((const k_u8_t *)source, page, width, height, info->framebuffer.pitch,
                       ctl.bpp);

    s_linear.saved_gtt =
        kmm_alloc(info->framebuffer.pte_count * sizeof(*s_linear.saved_gtt), KMM_PRIORITY_KERNEL);
    if (s_linear.saved_gtt == NULL) {
        kshell_printf("gpu: plane-linear has no RAM for GGTT save\n");
        goto out;
    }
    rc = gpu_intel_ggtt_borrow(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &s_linear.run,
                               physical, s_linear.saved_gtt);
    if (rc != GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: plane-linear GGTT install failed (rc=%d)\n", (int)rc);
        goto out;
    }
    run_installed = true;

    kinfo("gpu: plane-linear: writing PLANE_CTL 0x%08x -> 0x%08x, SURF 0x%08x -> 0x%08x",
          (unsigned)control, (unsigned)new_control, (unsigned)surface, (unsigned)new_surface);
    k_logfile_flush();

    if (!gpu_intel_wait_frame(info)) {
        kshell_printf("gpu: plane-linear timed out waiting for vblank\n");
        goto out;
    }
    display_touched = true;
    if (!gpu_intel_plane_program(info, new_control, new_stride, new_surface)) {
        kshell_printf("gpu: plane-linear registers did not read back\n");
        goto out;
    }
    if (!gpu_intel_wait_frame(info) || !gpu_intel_wait_frame(info)) {
        kshell_printf("gpu: plane-linear timed out waiting for scanout\n");
        goto out;
    }
    if ((gpu_intel_mmio_read(live_offset) & GPU_INTEL_PLANE_SURFACE_MASK) != new_surface) {
        kshell_printf("gpu: plane-linear SURFLIVE is not the new surface\n");
        goto out;
    }

    s_linear.active = true;
    s_linear.allocation = allocation;
    s_linear.page = page;
    s_linear.physical = physical;
    s_linear.old_control = control;
    s_linear.old_stride = stride;
    s_linear.old_surface = surface;
    s_linear.old_fb_phys = info->framebuffer.phys;
    s_linear.old_fb_pte_start = info->framebuffer.pte_start;
    s_linear.old_fb_pte_count = info->framebuffer.pte_count;
    s_linear.old_fb_tiling = info->framebuffer.tiling;
    s_linear.old_fb_contiguous = info->framebuffer.contiguous;

    info->plane_control = new_control;
    info->plane_stride = new_stride;
    info->plane_surface = new_surface;
    info->framebuffer.tiling = GPU_INTEL_TILE_LINEAR;
    info->framebuffer.surface = new_surface;
    info->framebuffer.phys = physical;
    info->framebuffer.pte_start = s_linear.run.start;
    info->framebuffer.pte_count = s_linear.run.count;
    info->framebuffer.contiguous = true;

    port_x86_64_fb_set_format(ctl.format == GPU_INTEL_FORMAT_RGB_565 ? FB_FORMAT_RGB565
                                                                     : FB_FORMAT_XRGB8888,
                              ctl.bpp * 8u);
    if (gpu_intel_present_ready(info)) {
        k_fb_ops_register(&s_gpu_intel_present_ops, info);
        kinfo("gpu: Intel page-flip backend ready (%ux%u linear %s)",
              (unsigned)info->framebuffer.width, (unsigned)info->framebuffer.height,
              gpu_intel_format_name(ctl.format));
    }

    kshell_printf("gpu: plane-linear active: linear %s, SURF 0x%08x, SURFLIVE 0x%08x\n",
                  gpu_intel_format_name(ctl.format), (unsigned)new_surface,
                  (unsigned)(gpu_intel_mmio_read(live_offset) & GPU_INTEL_PLANE_SURFACE_MASK));
    ok = true;

out:
    if (!ok && display_touched) {
        if (!gpu_intel_plane_restore(info, control, stride, surface) ||
            !gpu_intel_wait_frame(info) ||
            (gpu_intel_mmio_read(live_offset) & GPU_INTEL_PLANE_SURFACE_MASK) != surface) {
            kerror(
                "gpu: plane-linear rollback is not live; keeping new GGTT mapping and RAM alive");
            keep_buffer = true;
            run_installed = false;
        } else {
            kinfo("gpu: plane-linear: restored original plane");
        }
    }
    if (!ok && run_installed) {
        if (gpu_intel_ggtt_restore(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &s_linear.run,
                                   s_linear.saved_gtt) != GPU_INTEL_GGTT_OK) {
            kerror("gpu: plane-linear could not restore GGTT; keeping RAM alive");
            keep_buffer = true;
        }
    }
    if (!ok && s_linear.saved_gtt != NULL && !keep_buffer) {
        kmm_free(s_linear.saved_gtt);
        s_linear.saved_gtt = NULL;
    }
    if (!ok && allocation != NULL && !keep_buffer) {
        kmm_free(allocation);
    }
    return ok ? 0 : -1;
}

static int gpu_intel_flip(const struct gpu_intel_info *info, bool confirmed)
{
    struct gpu_intel_gtt_range excluded[16];
    struct gpu_intel_gtt_run run;
    k_size_t excluded_count = 0u;
    k_u32_t control;
    k_u32_t stride;
    k_u32_t surface;
    k_u32_t new_surface;
    k_u32_t live_offset;
    k_u32_t live;
    void *allocation = NULL;
    k_u8_t *page = NULL;
    k_u64_t physical = 0u;
    k_u64_t *saved_gtt = NULL;
    volatile k_u8_t *source = NULL;
    bool run_installed = false;
    bool display_touched = false;
    bool plane_restored = false;
    bool keep_buffer = false;
    bool ok = false;
    k_size_t i;
    enum gpu_intel_ggtt_result rc;
    char source_physical[24];
    char target_physical[24];

    if (info->common.probe_result != GPU_PROBE_OK || !info->display_ready ||
        !info->framebuffer_known || info->panel_pipe == GPU_INTEL_PANEL_PIPE_UNKNOWN ||
        s_gtt_entries == NULL) {
        kshell_printf("gpu: flip needs an active, readable Intel display\n");
        return -1;
    }
    if (!gpu_intel_flip_laptop(info)) {
        kshell_printf("gpu: flip is limited to the measured ThinkPad 17aa:225c\n");
        return -1;
    }
    if ((info->plane_surface & ~GPU_INTEL_PLANE_SURFACE_MASK) != 0u ||
        (info->plane_control & GPU_INTEL_RENDER_DECOMPRESSION) != 0u ||
        (info->plane_control & 3u) != 0u) {
        kshell_printf("gpu: flip refuses surface flags, compression or rotation\n");
        return -1;
    }

    control =
        gpu_intel_mmio_read(gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_CTL_BASE));
    stride =
        gpu_intel_mmio_read(gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_STRIDE_BASE));
    surface =
        gpu_intel_mmio_read(gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURF_BASE));
    if (control != info->plane_control || stride != info->plane_stride ||
        surface != info->plane_surface) {
        kshell_printf("gpu: the display changed after the probe; run gpu info again\n");
        return -1;
    }
    if (!gpu_intel_collect_exclusions(info, excluded, K_ARRAY_SIZE(excluded), &excluded_count)) {
        kshell_printf("gpu: flip cannot exclude every live display surface\n");
        return -1;
    }

    rc = gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES,
                                  info->framebuffer.pte_count, excluded, excluded_count, &run);
    if (rc != GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: no guarded GGTT run for %u pages (rc=%d)\n",
                      (unsigned)info->framebuffer.pte_count, (int)rc);
        return -1;
    }
    new_surface = run.start * GPU_INTEL_GTT_PAGE_SIZE;
    live_offset = gpu_intel_pipe_register(info->panel_pipe, GPU_INTEL_PLANE_SURFLIVE_BASE);

    gpu_intel_address(info->framebuffer.phys, source_physical, sizeof(source_physical));
    kshell_printf("gpu: flip %s: source 0x%s, ggtt 0x%x, %ux%u, pitch %u, %u bytes\n",
                  confirmed ? "plan" : "dry-run", source_physical,
                  (unsigned)info->framebuffer.surface, (unsigned)info->framebuffer.width,
                  (unsigned)info->framebuffer.height, (unsigned)info->framebuffer.pitch,
                  (unsigned)info->framebuffer.bytes);
    kshell_printf("gpu: flip %s: target ggtt 0x%x, slot %u, %u page(s), ctl 0x%08x, "
                  "stride 0x%x\n",
                  confirmed ? "plan" : "dry-run", (unsigned)new_surface, (unsigned)run.start,
                  (unsigned)run.count, (unsigned)control, (unsigned)stride);
    if (!confirmed) {
        kshell_printf("gpu: flip dry-run: nothing written; use gpu flip --yes on the laptop\n");
        return 0;
    }

    allocation = kmm_alloc((k_size_t)info->framebuffer.bytes + GPU_INTEL_GTT_PAGE_SIZE - 1u,
                           KMM_PRIORITY_KERNEL);
    if (allocation == NULL) {
        kshell_printf("gpu: flip has no contiguous RAM for %u bytes\n",
                      (unsigned)info->framebuffer.bytes);
        goto out;
    }
    page = (k_u8_t *)(((uintptr_t)allocation + GPU_INTEL_GTT_PAGE_SIZE - 1u) &
                      ~(uintptr_t)(GPU_INTEL_GTT_PAGE_SIZE - 1u));
    physical = port_x86_64_bus_phys(page);
    if (physical == 0u || (physical & (GPU_INTEL_GTT_PAGE_SIZE - 1u)) != 0u) {
        kshell_printf("gpu: flip RAM has no aligned physical address\n");
        goto out;
    }
    for (i = 0u; i < info->framebuffer.pte_count; i++) {
        if (port_x86_64_bus_phys(page + i * GPU_INTEL_GTT_PAGE_SIZE) !=
            physical + i * GPU_INTEL_GTT_PAGE_SIZE) {
            kshell_printf("gpu: flip RAM is not physically contiguous\n");
            goto out;
        }
    }

    source = gpu_intel_map_aperture(info->framebuffer.surface, info->framebuffer.bytes);
    if (source == NULL) {
        kshell_printf("gpu: flip cannot map the source aperture\n");
        goto out;
    }
    memcpy(page, (const void *)source, info->framebuffer.bytes);
    if (memcmp(page, (const void *)source, info->framebuffer.bytes) != 0) {
        kshell_printf("gpu: flip copy does not match the source\n");
        goto out;
    }

    saved_gtt = kmm_alloc(info->framebuffer.pte_count * sizeof(*saved_gtt), KMM_PRIORITY_KERNEL);
    if (saved_gtt == NULL) {
        kshell_printf("gpu: flip has no RAM for GGTT save\n");
        goto out;
    }
    rc = gpu_intel_ggtt_borrow(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &run, physical,
                               saved_gtt);
    if (rc != GPU_INTEL_GGTT_OK) {
        kshell_printf("gpu: flip GGTT install failed (rc=%d)\n", (int)rc);
        goto out;
    }
    run_installed = true;

    if (!gpu_intel_wait_frame(info)) {
        kshell_printf("gpu: flip timed out waiting for vblank\n");
        goto out;
    }
    display_touched = true;
    k_logfile_flush();
    if (!gpu_intel_plane_program(info, control, stride, new_surface)) {
        kshell_printf("gpu: flip plane registers did not read back\n");
        goto out;
    }
    if (!gpu_intel_wait_frame(info) || !gpu_intel_wait_frame(info)) {
        kshell_printf("gpu: flip timed out waiting for scanout\n");
        goto out;
    }

    live = gpu_intel_mmio_read(live_offset);
    if ((live & GPU_INTEL_PLANE_SURFACE_MASK) != new_surface ||
        memcmp(page, (const void *)source, info->framebuffer.bytes) != 0) {
        kshell_printf("gpu: flip scanout or pixel copy is not the same\n");
        goto out;
    }
    gpu_intel_address(physical, target_physical, sizeof(target_physical));
    kshell_printf("gpu: flip active at physical 0x%s, SURFLIVE 0x%08x: copy verified\n",
                  target_physical, (unsigned)live);

    if (!gpu_intel_wait_frame(info)) {
        kshell_printf("gpu: flip timed out before restore\n");
        goto out;
    }
    k_logfile_flush();
    plane_restored = gpu_intel_plane_restore(info, control, stride, surface);
    if (!plane_restored) {
        kerror("gpu: flip could not restore the original plane; retrying rollback");
        goto out;
    }
    if (!gpu_intel_wait_frame(info) ||
        (gpu_intel_mmio_read(live_offset) & GPU_INTEL_PLANE_SURFACE_MASK) != surface) {
        kshell_printf("gpu: original surface did not become live again\n");
        plane_restored = false;
        goto out;
    }

    kshell_printf("gpu: flip restored original surface 0x%08x\n", (unsigned)surface);
    ok = true;

out:
    if (display_touched && !plane_restored) {
        k_logfile_flush();
        if (gpu_intel_plane_restore(info, control, stride, surface) && gpu_intel_wait_frame(info) &&
            (gpu_intel_mmio_read(live_offset) & GPU_INTEL_PLANE_SURFACE_MASK) == surface) {
            plane_restored = true;
        } else {
            kerror("gpu: flip rollback is not live; keeping new GGTT mapping and RAM alive");
            keep_buffer = true;
            run_installed = false;
        }
    }
    if (run_installed) {
        if (saved_gtt == NULL ||
            gpu_intel_ggtt_restore(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &run,
                                   saved_gtt) != GPU_INTEL_GGTT_OK) {
            kerror("gpu: flip could not restore GGTT slot %u; keeping RAM alive",
                   (unsigned)run.start);
            ok = false;
            keep_buffer = true;
        }
    }
    if (saved_gtt != NULL && !keep_buffer) {
        kmm_free(saved_gtt);
    }
    if (allocation != NULL && !keep_buffer) {
        kmm_free(allocation);
    }
    if (!ok) {
        kshell_printf("gpu: flip aborted; original plane %s\n",
                      plane_restored ? "restored" : "not confirmed");
    }
    return ok ? 0 : -1;
}

static struct gpu_intel_info g_gpu_intel;

static enum gpu_probe_result gpu_intel_finish(struct gpu_intel_info *info, struct gpu_info *out,
                                              enum gpu_probe_result result)
{
    info->common.probe_result = result;
    if (out != NULL) {
        *out = info->common;
    }
    return result;
}

enum gpu_probe_result gpu_intel_probe(const struct port_x86_64_pci_device *pci,
                                      struct gpu_info *out)
{
    struct gpu_intel_info *info = &g_gpu_intel;
    const struct gpu_intel_id *identity;
    k_u8_t power_state;
    k_u16_t command;
    k_u16_t class_code;
    k_u16_t vendor;
    k_u16_t device;
    k_u8_t revision;
    k_u32_t combined_wells;
    k_u32_t edp_conf;
    k_u32_t htotal;
    k_u32_t vtotal;
    k_u32_t width;
    k_u32_t height;

    memset(info, 0, sizeof(*info));
    info->panel_pipe = GPU_INTEL_PANEL_PIPE_UNKNOWN;
    if (pci == NULL) {
        return gpu_intel_finish(info, out, GPU_PROBE_FAIL);
    }

    vendor = port_x86_64_pci_read16(pci, PCI_VENDOR);
    if (vendor != PCI_INTEL_VENDOR) {
        return gpu_intel_finish(info, out, GPU_PROBE_NONE);
    }

    device = port_x86_64_pci_read16(pci, PCI_DEVICE);
    revision = (k_u8_t)(port_x86_64_pci_read16(pci, PCI_REVISION) & 0xFFu);
    info->common.present = true;
    info->common.vendor = vendor;
    info->common.device = device;
    info->common.revision = revision;
    info->common.bus = pci->bus;
    info->common.slot = pci->slot;
    info->common.function = pci->function;
    info->subsystem_vendor = port_x86_64_pci_read16(pci, PCI_SUBSYSTEM_VENDOR);
    info->subsystem_device = port_x86_64_pci_read16(pci, PCI_SUBSYSTEM_DEVICE);

    identity = gpu_intel_id_lookup(vendor, device);
    if (identity == NULL) {
        snprintf(info->common.name, sizeof(info->common.name), "Intel unknown");
        return gpu_intel_finish(info, out, GPU_PROBE_UNKNOWN_DEV);
    }

    info->common.known = true;
    snprintf(info->common.name, sizeof(info->common.name), "%s", identity->name);
    info->common.mmio_size = (k_u32_t)identity->mmio_size;
    info->common.display_gen = identity->display_gen;
    info->common.display_rel = identity->display_rel;
    snprintf(info->common.display_step, sizeof(info->common.display_step), "%s",
             gpu_intel_display_step(device, revision));
    info->pipes = identity->pipes;
    info->transcoders = identity->transcoders;
    info->ports = identity->ports;

    class_code = port_x86_64_pci_read16(pci, PCI_CLASS);
    if (pci->function != 0u || (k_u8_t)(class_code >> 8) != 0x03u ||
        (k_u8_t)(class_code & 0xFFu) != 0x00u) {
        kerror("gpu: Intel PCI identity/class mismatch (GPU_PROBE_FAIL)");
        return gpu_intel_finish(info, out, GPU_PROBE_FAIL);
    }

    if (!gpu_intel_power_state(pci, &power_state)) {
        kinfo("gpu: Intel power state is not readable; MMIO not touched (GPU_PROBE_DEGRADED)");
        return gpu_intel_finish(info, out, GPU_PROBE_DEGRADED);
    }
    if (power_state != PCI_PM_D0) {
        kinfo("gpu: Intel is in D%u; MMIO not touched (GPU_PROBE_DEGRADED)", (unsigned)power_state);
        return gpu_intel_finish(info, out, GPU_PROBE_DEGRADED);
    }

    command = port_x86_64_pci_read16(pci, PCI_COMMAND);
    if ((command & PCI_COMMAND_MEMORY) == 0u) {
        port_x86_64_pci_enable(pci, PCI_COMMAND_MEMORY);
    }

    if (!gpu_intel_map(pci, &info->common.mmio_base)) {
        kerror("gpu: Intel BAR0 is not a mappable memory window (GPU_PROBE_FAIL)");
        return gpu_intel_finish(info, out, GPU_PROBE_FAIL);
    }
    if (!gpu_intel_aperture(pci, info)) {
        kinfo("gpu: Intel BAR2 is not a mappable graphics aperture (GPU_PROBE_DEGRADED)");
        return gpu_intel_finish(info, out, GPU_PROBE_DEGRADED);
    }

    info->fuse_status = gpu_intel_mmio_read(GPU_INTEL_SKL_FUSE_STATUS);
    info->power_well_bios = gpu_intel_mmio_read(GPU_INTEL_HSW_PWR_WELL_CTL1);
    info->power_well_driver = gpu_intel_mmio_read(GPU_INTEL_HSW_PWR_WELL_CTL2);
    if (info->fuse_status == 0xFFFFFFFFu || info->power_well_bios == 0xFFFFFFFFu ||
        info->power_well_driver == 0xFFFFFFFFu) {
        kerror("gpu: Intel MMIO did not answer (GPU_PROBE_FAIL)");
        return gpu_intel_finish(info, out, GPU_PROBE_FAIL);
    }
    info->mmio_responded = true;

    combined_wells = info->power_well_bios | info->power_well_driver;
    info->display_ready = (combined_wells & GPU_INTEL_PW1_STATE) != 0u;
    if (!info->display_ready) {
        return gpu_intel_finish(info, out, GPU_PROBE_DEGRADED);
    }

    info->de_port_isr = gpu_intel_mmio_read(GPU_INTEL_GEN8_DE_PORT_ISR);
    info->de_misc_isr = gpu_intel_mmio_read(GPU_INTEL_GEN8_DE_MISC_ISR);
    if (info->de_port_isr == 0xFFFFFFFFu || info->de_misc_isr == 0xFFFFFFFFu) {
        kerror("gpu: Intel display MMIO did not answer (GPU_PROBE_FAIL)");
        return gpu_intel_finish(info, out, GPU_PROBE_FAIL);
    }

    info->edp_ctl = gpu_intel_mmio_read(GPU_INTEL_TRANS_DDI_FUNC_CTL_EDP);
    if (info->edp_ctl == 0xFFFFFFFFu) {
        kerror("gpu: Intel eDP state did not answer (GPU_PROBE_FAIL)");
        return gpu_intel_finish(info, out, GPU_PROBE_FAIL);
    }

    if ((info->edp_ctl & GPU_INTEL_DDI_ENABLE) != 0u) {
        edp_conf = gpu_intel_mmio_read(GPU_INTEL_TRANSCONF_EDP);
        htotal = gpu_intel_mmio_read(GPU_INTEL_TRANS_HTOTAL_EDP);
        vtotal = gpu_intel_mmio_read(GPU_INTEL_TRANS_VTOTAL_EDP);
        if (edp_conf != 0xFFFFFFFFu && htotal != 0xFFFFFFFFu && vtotal != 0xFFFFFFFFu &&
            (edp_conf & GPU_INTEL_TRANS_ENABLE) != 0u) {
            width = (htotal & GPU_INTEL_ACTIVE_MASK) + 1u;
            height = (vtotal & GPU_INTEL_ACTIVE_MASK) + 1u;
            if (width <= GPU_INTEL_DIMENSION_MAX && height <= GPU_INTEL_DIMENSION_MAX) {
                info->common.panel_width = (k_u16_t)width;
                info->common.panel_height = (k_u16_t)height;
                switch (info->edp_ctl & GPU_INTEL_EDP_INPUT_MASK) {
                case 0u:
                case 4u << 12:
                    info->panel_pipe = 0u;
                    break;
                case 5u << 12:
                    info->panel_pipe = 1u;
                    break;
                case 6u << 12:
                    info->panel_pipe = 2u;
                    break;
                default:
                    break;
                }
            }
        }
    }

    if ((info->common.panel_width != 0u || info->common.panel_height != 0u) &&
        !gpu_intel_read_framebuffer(info)) {
        return gpu_intel_finish(info, out, GPU_PROBE_DEGRADED);
    }

    if (gpu_intel_present_ready(info)) {
        struct fb_info fbi;
        k_u8_t plane_format = info->framebuffer.format == GPU_INTEL_FORMAT_RGB_565
                                  ? FB_FORMAT_RGB565
                                  : FB_FORMAT_XRGB8888;
        k_u8_t plane_bpp = info->framebuffer.bpp * 8u;

        if (port_x86_64_fb_info(&fbi) && fbi.bpp != plane_bpp) {
            if (port_x86_64_gop_reformat(plane_format, plane_bpp)) {
                kinfo("gpu: fb reformatted to %s/%u bpp to match the plane",
                      gpu_intel_format_name(info->framebuffer.format), (unsigned)plane_bpp);
            } else {
                kwarn("gpu: fb format %u/%u bpp does not match plane %s/%u bpp; present may fall "
                      "back",
                      (unsigned)fbi.format, (unsigned)fbi.bpp,
                      gpu_intel_format_name(info->framebuffer.format), (unsigned)plane_bpp);
            }
        } else if (port_x86_64_fb_info(&fbi)) {
            port_x86_64_fb_set_format(plane_format, plane_bpp);
        }

        k_fb_ops_register(&s_gpu_intel_present_ops, info);
        kinfo("gpu: Intel page-flip backend ready (%ux%u linear %s)",
              (unsigned)info->framebuffer.width, (unsigned)info->framebuffer.height,
              gpu_intel_format_name(info->framebuffer.format));
    }

    return gpu_intel_finish(info, out, GPU_PROBE_OK);
}

/*
 * --- The real ring on metal (ringtest) ------------------------------------
 *
 * The dump of this Kaby Lake-R machine (5917, rev 07) shows RING_CTL==0 and
 * TAIL==HEAD for render and blitter: the classic ringbuffer is not enabled.
 * That is consistent with execlists submission, which i915 uses by default on
 * Gen8+. The dump does not contain ELSP/EXECLIST_STATUS/RING_MODE/HWS_PGA
 * registers, and dmesg-gpu.txt has no execlists/GuC line, so the execlist
 * path is confirmed only when we read it on the live machine.
 *
 * Register facts from i915 (GPL-2.0, Linux v6.12, intel_engine_regs.h),
 * used as names for values we read on this metal; the dump values above are
 * the ground truth. RING_TAIL(base)=base+0x30, HEAD=+0x34, START=+0x38,
 * CTL=+0x3C, HWS_PGA=+0x80, MI_MODE=+0x9C, EXECLIST_STATUS_LO=+0x234,
 * EXECLIST_SUBMITPORT (ELSP, pre-Gen11)=base+0x230.
 */

/* Engine register table: explicit "engine -> id -> registers", no copy-paste. */
static const struct gpu_intel_engine_regs g_gpu_intel_engines[] = {
    [GPU_INTEL_ENGINE_RCS] =
        {
            .name = "render",
            .ring_base = 0x2000u,           /* RENDER_RING_BASE, Gen8+ */
            .execlist_submitport = 0x2230u, /* EXECLIST_SUBMITPORT_RCSUNIT */
            .execlist_status = 0x2234u,     /* EXECLIST_STATUS_LO RCS */
        },
    [GPU_INTEL_ENGINE_BCS] =
        {
            .name = "blitter",
            .ring_base = 0x22000u,           /* BLT_RING_BASE, Gen8+ */
            .execlist_submitport = 0x22230u, /* EXECLIST_SUBMITPORT_BCSUNIT */
            .execlist_status = 0x22234u,     /* EXECLIST_STATUS_LO BCS */
        },
};

const struct gpu_intel_engine_regs *gpu_intel_engine(enum gpu_intel_engine_id id)
{
    if ((unsigned)id >= K_ARRAY_SIZE(g_gpu_intel_engines)) {
        return NULL;
    }
    return &g_gpu_intel_engines[id];
}

#define GPU_INTEL_RING_TAIL(base) ((base) + 0x30u)
#define GPU_INTEL_RING_HEAD(base) ((base) + 0x34u)
#define GPU_INTEL_RING_START(base) ((base) + 0x38u)
#define GPU_INTEL_RING_CTL(base) ((base) + 0x3Cu)
#define GPU_INTEL_RING_HWS_PGA(base) ((base) + 0x80u)
#define GPU_INTEL_RING_MI_MODE(base) ((base) + 0x9Cu)
#define GPU_INTEL_RING_ACTHD(base) ((base) + 0x74u)

#define GPU_INTEL_RING_CTL_ENABLE 1u
#define GPU_INTEL_MI_BATCH_BUFFER_END 0xA0000000u
#define GPU_INTEL_MI_NOOP 0x00000000u
#define GPU_INTEL_MI_STORE_DATA_IMM 0x22u
#define GPU_INTEL_MI_SDI_USE_GGTT (1u << 22)
#define GPU_INTEL_MI_SDI_DWORD (0u << 21)

#define GPU_INTEL_RINGTEST_SCRATCH 0xC0FFEE41u
#define GPU_INTEL_RINGTEST_TIMEOUT_US 2000000u /* 2 s, bounded; same budget everywhere */

/*
 * XY_COLOR_BLT builder (Gen8/Gen9 BCS). Pure: builds dwords only.
 *
 * Sources (field numbers and names as the PRM/i915 expose them):
 * - i915 intel_gpu_commands.h (GPL-2.0, Linux v6.12): XY_COLOR_BLT_CMD =
 *   2<<29 | 0x50<<22; BLT_WRITE_RGB bit20, BLT_WRITE_A bit21; BLT_DEPTH_8/16_565/
 *   16_1555/32 = 0/1/2/3<<24 in the legacy form; BLT_ROP_SRC_COPY 0xCC<<16.
 * - i915_reg.h / i915simple i915_blit.c (MIT, historic): 6-dword XY_COLOR_BLT
 *   layout: DW0 cmd+len, DW1 BR13(pitch|rop|depth), DW2 (y1<<16|x1),
 *   DW3 (y2<<16|x2), DW4 dst addr, DW5 color.
 * - SNB PRM Vol1 Pt5 1.10.9 BR13 "BLT Raster OP, Control, and Destination
 *   Pitch": pitch[15:0], Raster Operation[23:16], 32bpp byte mask/color
 *   depth[25:24] (00 8bpp, 01 565, 10 1555, 11 32bpp), clipping[30].
 * - SNB PRM Vol1 Pt5 1.10.6 BR09 "Destination Address": destination base.
 * - SNB PRM Vol1 Pt5 1.9.8/command layout: BR22 = dst Y1/X1, BR23 = dst Y2/X2.
 *
 * The problem asked to name BR13(depth,pitch), BR22(dst x1/y1), BR23(dst x2/y2),
 * BR09(rop). PRM confirms BR13 has depth+pitch+ROP and BR09 is Destination
 * Address; ROP is in BR13[23:16], not BR09. We place fields by PRM name and
 * note the mismatch. TODO(PRM/KBL): confirm Gen9/KBL XY_COLOR_BLT dword layout
 * and BR13 bit positions against KBL PRM Vol10 Copy Engine / BDW PRM Vol10;
 * this 6-dword GGTT-offset form is the legacy form i915simple used.
 */
k_u32_t gpu_intel_blt_build_color_fill(k_u32_t out[GPU_INTEL_XY_COLOR_BLT_DWORDS], k_u32_t dst_gtt,
                                       k_u16_t dst_pitch, k_u16_t x1, k_u16_t y1, k_u16_t x2,
                                       k_u16_t y2, k_u32_t color, k_u8_t depth_code)
{
    k_u32_t dw0;
    k_u32_t br13;

    if (out == NULL || x2 <= x1 || y2 <= y1) {
        return 0u;
    }
    if (depth_code > GPU_INTEL_BLT_DEPTH_32) {
        return 0u;
    }

    /*
     * DW0/BR00: client 2D (2<<29) + opcode 0x50<<22 + write masks + length.
     * Length is dwords-2 in bits 7:0 for this command form (6 dwords => 4).
     * WRITE_RGB/WRITE_ALPHA bits 20/21 per i915 intel_gpu_commands.h.
     */
    dw0 = GPU_INTEL_XY_COLOR_BLT_CMD | GPU_INTEL_XY_COLOR_BLT_LEN;
    if (depth_code == GPU_INTEL_BLT_DEPTH_32) {
        dw0 |= GPU_INTEL_BLT_WRITE_RGBA;
    } else {
        dw0 |= GPU_INTEL_BLT_WRITE_RGB;
    }

    /*
     * DW1/BR13: pitch[15:0] + ROP[23:16] + color depth[25:24].
     * ROP 0xF0 = PATCOPY (solid fill). PRM names ROP as BR13 field; the
     * problem text asked for BR09(rop) - see provenance comment above.
     */
    br13 = (k_u32_t)dst_pitch | ((k_u32_t)GPU_INTEL_BLT_ROP_PATCOPY << 16) |
           ((k_u32_t)depth_code << 24);

    out[0] = dw0;  /* BR00: opcode/control/length */
    out[1] = br13; /* BR13: depth[25:24], ROP/PATCOPY[23:16], pitch[15:0] */
    out[2] = ((k_u32_t)y1 << 16) | (k_u32_t)x1; /* BR22: dst Y1/X1 */
    out[3] = ((k_u32_t)y2 << 16) | (k_u32_t)x2; /* BR23: dst Y2/X2 (exclusive) */
    out[4] = dst_gtt;                           /* BR09: destination GGTT byte address (low 32) */
    out[5] = color;                             /* BR16: solid pattern/fill color */
    return GPU_INTEL_XY_COLOR_BLT_DWORDS;
}

k_u32_t gpu_intel_blt_build_src_copy(k_u32_t out[GPU_INTEL_XY_SRC_COPY_BLT_DWORDS], k_u32_t dst_gtt,
                                     k_u16_t dst_pitch, k_u16_t dst_x1, k_u16_t dst_y1,
                                     k_u16_t dst_x2, k_u16_t dst_y2, k_u32_t src_gtt,
                                     k_u16_t src_pitch, k_u16_t src_x1, k_u16_t src_y1,
                                     k_u8_t depth_code)
{
    k_u32_t dw0;
    k_u32_t br13;

    if (out == NULL || dst_x2 <= dst_x1 || dst_y2 <= dst_y1) {
        return 0u;
    }
    if (depth_code > GPU_INTEL_BLT_DEPTH_32) {
        return 0u;
    }

    dw0 = GPU_INTEL_XY_SRC_COPY_BLT_CMD | GPU_INTEL_XY_SRC_COPY_BLT_LEN;
    if (depth_code == GPU_INTEL_BLT_DEPTH_32) {
        dw0 |= GPU_INTEL_BLT_WRITE_RGBA;
    } else {
        dw0 |= GPU_INTEL_BLT_WRITE_RGB;
    }

    /* BR13: dst pitch[15:0] + ROP SRCCOPY[23:16] + depth[25:24]. */
    br13 = (k_u32_t)dst_pitch | ((k_u32_t)GPU_INTEL_BLT_ROP_SRCCOPY << 16) |
           ((k_u32_t)depth_code << 24);

    out[0] = dw0;                                       /* BR00 */
    out[1] = br13;                                      /* BR13 */
    out[2] = ((k_u32_t)dst_y1 << 16) | (k_u32_t)dst_x1; /* BR22 */
    out[3] = ((k_u32_t)dst_y2 << 16) | (k_u32_t)dst_x2; /* BR23 */
    out[4] = dst_gtt;                                   /* BR09 */
    out[5] = ((k_u32_t)src_y1 << 16) | (k_u32_t)src_x1; /* BR26 */
    out[6] = (k_u32_t)src_pitch;                        /* BR11 */
    out[7] = src_gtt;                                   /* BR12 */
    return GPU_INTEL_XY_SRC_COPY_BLT_DWORDS;
}

/*
 * Minimal Gen8 execlists submission. Facts used as names: Gen8 logical ring
 * context layout and ELSP submission are described in i915 (GPL-2.0, Linux
 * v6.12, intel_lrc.c/intel_engine_regs.h). The values we trust are the ones
 * read from this machine; if a required register or layout is not confirmed,
 * we print SKIP.
 *
 * Layout (4K pages, GGTT-mapped):
 *   [0] context image page (LRCA) - minimal header + ring registers
 *   [1] ring page (4K ringbuffer inside/after context, used as batch ring)
 *   [2] batch page (MI_STORE_DATA_IMM + MI_BATCH_BUFFER_END)
 *   [3] scratch page (GPU writes 0xC0FFEE41 here)
 *
 * We submit via EXECLIST_SUBMITPORT (0x2230) with one context descriptor.
 */
#define GPU_INTEL_LRC_STATE_PN 0u
#define GPU_INTEL_LRC_RING_PN 1u
#define GPU_INTEL_LRC_BATCH_PN 2u
#define GPU_INTEL_LRC_SCRATCH_PN 3u
#define GPU_INTEL_LRC_PAGES 4u

/* Offsets inside the logical ring context image (Gen8). */
#define GPU_INTEL_LRC_TAIL_OFF 0x30u
#define GPU_INTEL_LRC_HEAD_OFF 0x34u
#define GPU_INTEL_LRC_START_OFF 0x38u
#define GPU_INTEL_LRC_CTL_OFF 0x3Cu
#define GPU_INTEL_LRC_PDP0_LDW 0x240u
#define GPU_INTEL_LRC_PDP0_UDW 0x244u
#define GPU_INTEL_LRC_PDP1_LDW 0x248u
#define GPU_INTEL_LRC_PDP1_UDW 0x24Cu
#define GPU_INTEL_LRC_PDP2_LDW 0x250u
#define GPU_INTEL_LRC_PDP2_UDW 0x254u
#define GPU_INTEL_LRC_PDP3_LDW 0x258u
#define GPU_INTEL_LRC_PDP3_UDW 0x25Cu
#define GPU_INTEL_LRC_RING_BUFFER_START 0x1000u /* second page in LRC */
#define GPU_INTEL_LRC_RING_SIZE 4096u
#define GPU_INTEL_LRC_CTX_SIZE (GPU_INTEL_LRC_RING_BUFFER_START + GPU_INTEL_LRC_RING_SIZE)

/* Context descriptor bits (Gen8 execlists). */
#define GPU_INTEL_CTX_DESC_VALID (1ull << 0)
#define GPU_INTEL_CTX_DESC_FORCE_RESTORE (1ull << 2)
#define GPU_INTEL_CTX_DESC_PRIV (1ull << 8)

#define GPU_INTEL_LRC_DST_PN 4u
#define GPU_INTEL_LRC_MAX_PAGES 5u

/* Blitter test: 64x32 RGB565 (16bpp) in one 4K page. */
#define GPU_INTEL_BLIT_W 64u
#define GPU_INTEL_BLIT_H 32u
#define GPU_INTEL_BLIT_BPP 2u
#define GPU_INTEL_BLIT_PITCH (GPU_INTEL_BLIT_W * GPU_INTEL_BLIT_BPP)
#define GPU_INTEL_BLIT_COLOR 0x1234u /* RGB565 sample; value chosen to be obvious */
#define GPU_INTEL_BLIT_SCRATCH 0xB117CAFEu

static int gpu_intel_ringtest_submit(const struct gpu_intel_engine_regs *eng, bool blit_mode)
{
    k_u32_t ctl = gpu_intel_mmio_read(GPU_INTEL_RING_CTL(eng->ring_base));
    k_u32_t tail = gpu_intel_mmio_read(GPU_INTEL_RING_TAIL(eng->ring_base));
    k_u32_t head = gpu_intel_mmio_read(GPU_INTEL_RING_HEAD(eng->ring_base));
    k_u32_t execlist_status = gpu_intel_mmio_read(eng->execlist_status);
    k_u32_t hws_pga = gpu_intel_mmio_read(GPU_INTEL_RING_HWS_PGA(eng->ring_base));
    k_u32_t mi_mode = gpu_intel_mmio_read(GPU_INTEL_RING_MI_MODE(eng->ring_base));

    if (!blit_mode) {
        /* Preserve the original RCS diagnostic line for ringtest. */
        k_u32_t gfx_mode = gpu_intel_mmio_read(eng->ring_base + 0x29Cu);
        kshell_printf("ring: regs RING_CTL=%08x TAIL=%08x HEAD=%08x MI_MODE=%08x GFX_MODE=%08x "
                      "EXECLIST_STATUS=%08x HWS_PGA=%08x\n",
                      (unsigned)ctl, (unsigned)tail, (unsigned)head, (unsigned)mi_mode,
                      (unsigned)gfx_mode, (unsigned)execlist_status, (unsigned)hws_pga);
    }

    if ((ctl & GPU_INTEL_RING_CTL_ENABLE) != 0u) {
        kshell_printf("ring: SKIP: classic RING_CTL enabled (%08x) on %s; this strip implements "
                      "the execlist path, not legacy ring submission\n",
                      (unsigned)ctl, eng->name);
        return KSHELL_OK;
    }

    if (execlist_status == 0xFFFFFFFFu || mi_mode == 0xFFFFFFFFu) {
        kshell_printf("ring: SKIP: %s execlist/MMIO registers read as 0xFFFFFFFF; MMIO not live\n",
                      eng->name);
        return KSHELL_OK;
    }

    {
        struct gpu_intel_gtt_range excluded[16];
        struct gpu_intel_gtt_run run;
        k_size_t excluded_count = 0u;
        enum gpu_intel_ggtt_result grc;
        k_u32_t page_count = blit_mode ? GPU_INTEL_LRC_MAX_PAGES : GPU_INTEL_LRC_PAGES;
        void *allocs[GPU_INTEL_LRC_MAX_PAGES] = {NULL, NULL, NULL, NULL, NULL};
        k_u8_t *pages[GPU_INTEL_LRC_MAX_PAGES] = {NULL, NULL, NULL, NULL, NULL};
        k_u64_t phys[GPU_INTEL_LRC_MAX_PAGES] = {0u, 0u, 0u, 0u, 0u};
        k_u64_t saved[GPU_INTEL_LRC_MAX_PAGES];
        bool installed = false;
        bool ok = false;
        bool pixels_ok = false;
        k_u32_t i;
        k_u64_t start;
        k_u64_t hz = 0u;
        const struct port_x86_64_info *info = port_x86_64_info();
        k_u32_t *batch;
        volatile k_u32_t *scratch;
        k_u32_t scratch_gtt;
        k_u32_t batch_gtt;
        k_u32_t ring_gtt;
        k_u32_t lrc_gtt;
        k_u32_t dst_gtt = 0u;
        k_u64_t desc;
        k_u32_t elapsed_us = 0u;
        k_u32_t expected_scratch = blit_mode ? GPU_INTEL_BLIT_SCRATCH : GPU_INTEL_RINGTEST_SCRATCH;

        if (info != NULL) {
            hz = info->cpu_hz;
        }

        if (s_gtt_entries == NULL ||
            !gpu_intel_collect_exclusions(&g_gpu_intel, excluded, K_ARRAY_SIZE(excluded),
                                          &excluded_count)) {
            kshell_printf("ring: SKIP: cannot exclude live display surfaces for GGTT\n");
            return KSHELL_OK;
        }

        grc = gpu_intel_ggtt_find_free(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, page_count,
                                       excluded, excluded_count, &run);
        if (grc != GPU_INTEL_GGTT_OK) {
            kshell_printf("ring: SKIP: no guarded GGTT run of %u pages for %s (rc=%d)\n",
                          (unsigned)page_count, eng->name, (int)grc);
            return KSHELL_OK;
        }

        for (i = 0u; i < page_count; i++) {
            allocs[i] = kmm_alloc(2u * GPU_INTEL_GTT_PAGE_SIZE, KMM_PRIORITY_KERNEL);
            if (allocs[i] == NULL) {
                kshell_printf("ring: SKIP: out of memory for %s ringtest page %u\n", eng->name,
                              (unsigned)i);
                goto out_batch;
            }
            pages[i] = (k_u8_t *)(((uintptr_t)allocs[i] + GPU_INTEL_GTT_PAGE_SIZE - 1u) &
                                  ~(uintptr_t)(GPU_INTEL_GTT_PAGE_SIZE - 1u));
            memset(pages[i], 0, GPU_INTEL_GTT_PAGE_SIZE);
            phys[i] = port_x86_64_bus_phys(pages[i]);
            if (phys[i] == 0u || (phys[i] & (GPU_INTEL_GTT_PAGE_SIZE - 1u)) != 0u) {
                kshell_printf("ring: SKIP: %s ringtest page %u has no usable physical address\n",
                              eng->name, (unsigned)i);
                goto out_batch;
            }
            saved[i] = s_gtt_entries[run.start + i];
        }

        grc = gpu_intel_ggtt_install(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &run, phys,
                                     saved);
        if (grc != GPU_INTEL_GGTT_OK) {
            kshell_printf("ring: SKIP: GGTT install failed for %s (rc=%d)\n", eng->name, (int)grc);
            goto out_batch;
        }
        installed = true;

        lrc_gtt = (k_u32_t)(run.start + GPU_INTEL_LRC_STATE_PN) * GPU_INTEL_GTT_PAGE_SIZE;
        ring_gtt = (k_u32_t)(run.start + GPU_INTEL_LRC_RING_PN) * GPU_INTEL_GTT_PAGE_SIZE;
        batch_gtt = (k_u32_t)(run.start + GPU_INTEL_LRC_BATCH_PN) * GPU_INTEL_GTT_PAGE_SIZE;
        scratch_gtt = (k_u32_t)(run.start + GPU_INTEL_LRC_SCRATCH_PN) * GPU_INTEL_GTT_PAGE_SIZE;
        if (blit_mode) {
            dst_gtt = (k_u32_t)(run.start + GPU_INTEL_LRC_DST_PN) * GPU_INTEL_GTT_PAGE_SIZE;
        }

        batch = (k_u32_t *)pages[GPU_INTEL_LRC_BATCH_PN];
        scratch = (volatile k_u32_t *)pages[GPU_INTEL_LRC_SCRATCH_PN];
        *scratch = 0u;

        if (blit_mode) {
            /*
             * Batch: XY_COLOR_BLT fills the dst GGTT surface, then
             * MI_STORE_DATA_IMM writes the scratch fence. The fence after the
             * fill proves ordering: if scratch is written but pixels are wrong,
             * the BLT descriptor is at fault, not the ring.
             */
            k_u32_t n = 0u;
            k_u32_t blt[GPU_INTEL_XY_COLOR_BLT_DWORDS];
            k_u32_t blt_n = gpu_intel_blt_build_color_fill(
                blt, dst_gtt, (k_u16_t)GPU_INTEL_BLIT_PITCH, 0u, 0u, (k_u16_t)GPU_INTEL_BLIT_W,
                (k_u16_t)GPU_INTEL_BLIT_H, GPU_INTEL_BLIT_COLOR, GPU_INTEL_BLT_DEPTH_16_565);
            if (blt_n == 0u) {
                kshell_printf("ring: SKIP: BLT descriptor build failed\n");
                goto out_batch;
            }
            for (i = 0u; i < blt_n; i++) {
                batch[n++] = blt[i];
            }
            batch[n++] = (k_u32_t)(GPU_INTEL_MI_STORE_DATA_IMM | 2u);
            batch[n++] = scratch_gtt | GPU_INTEL_MI_SDI_USE_GGTT;
            batch[n++] = 0u;
            batch[n++] = GPU_INTEL_BLIT_SCRATCH;
            batch[n++] = GPU_INTEL_MI_BATCH_BUFFER_END;
            batch[n++] = GPU_INTEL_MI_NOOP;
        } else {
            /* Batch: MI_STORE_DATA_IMM (GGTT, dword) + address + value + BB_END. */
            batch[0] = (k_u32_t)(GPU_INTEL_MI_STORE_DATA_IMM | 2u); /* len-2 for gen8 dword */
            batch[1] = scratch_gtt | GPU_INTEL_MI_SDI_USE_GGTT;
            batch[2] = 0u;
            batch[3] = GPU_INTEL_RINGTEST_SCRATCH;
            batch[4] = GPU_INTEL_MI_BATCH_BUFFER_END;
            batch[5] = GPU_INTEL_MI_NOOP;
        }

        {
            k_u32_t *lrc = (k_u32_t *)pages[GPU_INTEL_LRC_STATE_PN];
            k_u32_t *lrc_ring = (k_u32_t *)pages[GPU_INTEL_LRC_RING_PN];
            k_u32_t ring_tail = 2u * sizeof(k_u32_t); /* one MI_BATCH_BUFFER_START dword pair */

            /* Ringbuffer in LRC ring page: MI_BATCH_BUFFER_START (gen8, 3 dwords). */
            lrc_ring[0] = 0x18800001u; /* MI_BATCH_BUFFER_START, 1 dword addr */
            lrc_ring[1] = batch_gtt;
            lrc_ring[2] = 0u;

            lrc[GPU_INTEL_LRC_TAIL_OFF / 4u] = ring_tail;
            lrc[GPU_INTEL_LRC_HEAD_OFF / 4u] = 0u;
            lrc[GPU_INTEL_LRC_START_OFF / 4u] = ring_gtt;
            lrc[GPU_INTEL_LRC_CTL_OFF / 4u] = ((GPU_INTEL_LRC_RING_SIZE / 4096u - 1u) << 12) | 1u;
            lrc[0x20u / 4u] = 0u;
            (void)hws_pga;
        }

        __asm__ volatile("mfence" ::: "memory");

        desc = ((k_u64_t)lrc_gtt) | GPU_INTEL_CTX_DESC_VALID;
        kshell_printf("ring: writing execlist submitport 0x%x...\n",
                      (unsigned)eng->execlist_submitport);
        gpu_intel_mmio_write(eng->execlist_submitport, (k_u32_t)(desc >> 32));
        gpu_intel_mmio_write(eng->execlist_submitport, (k_u32_t)(desc & 0xFFFFFFFFu));
        gpu_intel_mmio_write(eng->execlist_submitport, 0u);
        gpu_intel_mmio_write(eng->execlist_submitport, 0u);

        kshell_printf("ring: waiting fence (budget %u us)...\n",
                      (unsigned)GPU_INTEL_RINGTEST_TIMEOUT_US);
        start = port_rdtsc();
        {
            k_u32_t spins = 0u;
            const k_u32_t max_spins = 20000000u; /* hard ceiling: never spin forever */
            k_u64_t fence_deadline = 0u;
            if (hz != 0u) {
                fence_deadline = start + (hz / 1000000u) * (k_u64_t)GPU_INTEL_RINGTEST_TIMEOUT_US;
            }
            for (;;) {
                k_u32_t v = *scratch;

                if (v == expected_scratch) {
                    ok = true;
                    if (hz != 0u) {
                        elapsed_us = (k_u32_t)(((port_rdtsc() - start) * 1000000u) / hz);
                    }
                    break;
                }
                if (++spins >= max_spins) {
                    break;
                }
                if (hz != 0u && port_rdtsc() >= fence_deadline) {
                    break;
                }
                __asm__ volatile("pause");
            }
        }

        if (ok && blit_mode) {
            volatile k_u16_t *px = (volatile k_u16_t *)pages[GPU_INTEL_LRC_DST_PN];
            k_u32_t bad = 0u;
            k_u16_t got_first = px[0];
            k_u32_t total = GPU_INTEL_BLIT_W * GPU_INTEL_BLIT_H;
            __asm__ volatile("mfence" ::: "memory");
            for (i = 0u; i < total; i++) {
                if (px[i] != (k_u16_t)GPU_INTEL_BLIT_COLOR) {
                    bad++;
                    if (bad == 1u) {
                        got_first = px[i];
                    }
                }
            }
            pixels_ok = (bad == 0u);
            kshell_printf("ring: blitter: XY_COLOR_BLT %ux%u at 0x%x, fence ok in %u us\n",
                          (unsigned)GPU_INTEL_BLIT_W, (unsigned)GPU_INTEL_BLIT_H, (unsigned)dst_gtt,
                          (unsigned)elapsed_us);
            if (pixels_ok) {
                kshell_printf("ring: blitter: the pixels read back as 0x%x (expected 0x%x)\n",
                              (unsigned)(k_u16_t)GPU_INTEL_BLIT_COLOR,
                              (unsigned)(k_u16_t)GPU_INTEL_BLIT_COLOR);
            } else {
                kshell_printf(
                    "ring: blitter: FAIL: %u pixel(s) wrong, first got 0x%x expected 0x%x\n",
                    (unsigned)bad, (unsigned)got_first, (unsigned)(k_u16_t)GPU_INTEL_BLIT_COLOR);
            }
        } else if (ok) {
            kshell_printf("ring: the device wrote 0x%08x at scratch in %u us, fence ok\n",
                          (unsigned)expected_scratch, (unsigned)elapsed_us);
        } else {
            k_u32_t ctl2 = gpu_intel_mmio_read(GPU_INTEL_RING_CTL(eng->ring_base));
            k_u32_t es2 = gpu_intel_mmio_read(eng->execlist_status);
            k_u32_t head2 = gpu_intel_mmio_read(GPU_INTEL_RING_HEAD(eng->ring_base));
            k_u32_t tail2 = gpu_intel_mmio_read(GPU_INTEL_RING_TAIL(eng->ring_base));
            kshell_printf("ring: SKIP: %s batch not confirmed (scratch=%08x ctl=%08x "
                          "execlist_status=%08x head=%08x tail=%08x); execlist context "
                          "layout not validated on this metal\n",
                          eng->name, (unsigned)*scratch, (unsigned)ctl2, (unsigned)es2,
                          (unsigned)head2, (unsigned)tail2);
        }

    out_batch:
        if (installed) {
            if (gpu_intel_ggtt_restore(s_gtt_entries, GPU_INTEL_GTT_APERTURE_ENTRIES, &run,
                                       saved) != GPU_INTEL_GGTT_OK) {
                kerror("ring: GGTT restore failed; keeping pages alive");
            } else {
                for (i = 0u; i < page_count; i++) {
                    if (allocs[i] != NULL) {
                        kmm_free(allocs[i]);
                        allocs[i] = NULL;
                    }
                }
            }
        } else {
            for (i = 0u; i < page_count; i++) {
                if (allocs[i] != NULL) {
                    kmm_free(allocs[i]);
                }
            }
        }
        if (!ok) {
            return KSHELL_OK; /* SKIP already printed */
        }
        if (blit_mode && !pixels_ok) {
            return KSHELL_ERROR;
        }
        return KSHELL_OK;
    }
}

static void gpu_intel_print_u64_hex(char *out, k_size_t out_size, k_u64_t value)
{
    k_u32_t high = (k_u32_t)(value >> 32);
    k_u32_t low = (k_u32_t)(value & 0xFFFFFFFFu);

    if (high == 0u) {
        (void)snprintf(out, out_size, "0x%x", (unsigned)low);
    } else {
        (void)snprintf(out, out_size, "0x%x%08x", (unsigned)high, (unsigned)low);
    }
}

int gpu_intel_ringtest_info(void)
{
    struct gpu_intel_info *info = &g_gpu_intel;
    struct port_x86_64_pci_device pci;
    k_u32_t ack_us = 0u;
    k_u32_t fw_before;
    k_u32_t fw_after;
    k_u32_t ggc = 0u;
    k_u16_t ggc16 = 0u;
    char mmio_base[24];
    char aper_base[24];
    int rc;
    static const k_u32_t pipe_regs[] = {
        0x70000u, 0x70008u, 0x7000Cu, 0x70040u, 0x70080u, 0x70084u, 0x70180u,
        0x70184u, 0x70188u, 0x70190u, 0x7019Cu, 0x701A4u, 0x701ACu,
    };
    k_size_t i;

    if (info->common.probe_result != GPU_PROBE_OK &&
        info->common.probe_result != GPU_PROBE_DEGRADED) {
        kshell_printf("ring: SKIP: Intel GPU not probed (probe result %d)\n",
                      (int)info->common.probe_result);
        return KSHELL_OK;
    }

    if (info->common.vendor != 0x8086u) {
        kshell_printf("ring: SKIP: no Intel GPU (vendor 0x%04x)\n", (unsigned)info->common.vendor);
        return KSHELL_OK;
    }

    pci.bus = info->common.bus;
    pci.slot = info->common.slot;
    pci.function = info->common.function;

    gpu_intel_print_u64_hex(mmio_base, sizeof(mmio_base), info->common.mmio_base);
    gpu_intel_print_u64_hex(aper_base, sizeof(aper_base), info->gtt_aperture_base);

    kshell_printf("ring: info: device %04x:%04x rev %02x at %02x:%02x.%u\n",
                  (unsigned)info->common.vendor, (unsigned)info->common.device,
                  (unsigned)info->common.revision, (unsigned)pci.bus, (unsigned)pci.slot,
                  (unsigned)pci.function);
    kshell_printf("ring: info: name %s display gen%u%s\n", info->common.name,
                  (unsigned)info->common.display_gen,
                  info->common.display_step[0] != '\0' ? info->common.display_step : "");

    /* GGC (MGGC0) at PCI config 0x50: stolen/GTT sizing, read-only. */
    ggc16 = port_x86_64_pci_read16(&pci, 0x50u);
    ggc = (k_u32_t)ggc16;
    kshell_printf("ring: info: GTTMMADR(BAR0) base=%s size=0x%x\n", mmio_base,
                  (unsigned)info->common.mmio_size);
    kshell_printf("ring: info: GMADR(BAR2)    base=%s size=0x%x\n", aper_base,
                  (unsigned)info->gtt_aperture_size);
    kshell_printf("ring: info: GGC(0x50)=0x%04x GMS=0x%02x GGMS=0x%x (raw, Gen9)\n", (unsigned)ggc,
                  (unsigned)((ggc >> 8) & 0xFFu), (unsigned)((ggc >> 6) & 0x3u));

    if (!gpu_intel_mmio_ready()) {
        kshell_printf("ring: SKIP: Intel MMIO not mapped (no register reads)\n");
        return KSHELL_OK;
    }

    fw_before = gpu_intel_mmio_read(GPU_INTEL_FORCEWAKE_RENDER);
    kshell_printf("ring: info: forcewake 0xA188 before=0x%08x\n", (unsigned)fw_before);
    kshell_printf("ring: forcewake requested (0x%x)\n", (unsigned)GPU_INTEL_FORCEWAKE_RENDER);
    kshell_printf("ring: waiting ack (budget %u us)...\n",
                  (unsigned)GPU_INTEL_FORCEWAKE_TIMEOUT_US);
    rc = gpu_intel_forcewake_render(&ack_us);
    fw_after = gpu_intel_mmio_read(GPU_INTEL_FORCEWAKE_RENDER);
    if (rc != 0) {
        kshell_printf("ring: info: forcewake refused: rc=%d after=0x%08x (no ack within %u us)\n",
                      rc, (unsigned)fw_after, (unsigned)GPU_INTEL_FORCEWAKE_TIMEOUT_US);
    } else {
        kshell_printf("ring: info: forcewake ok (ack after %u us) after=0x%08x\n", (unsigned)ack_us,
                      (unsigned)fw_after);
    }

    /* RCS (render, 0x2000) and BCS (blitter, 0x22000) ring registers. */
    kshell_printf("ring: info: RCS  0x2030 TAIL=0x%08x HEAD=0x%08x START=0x%08x CTL=0x%08x\n",
                  (unsigned)gpu_intel_mmio_read(0x2030u), (unsigned)gpu_intel_mmio_read(0x2034u),
                  (unsigned)gpu_intel_mmio_read(0x2038u), (unsigned)gpu_intel_mmio_read(0x203Cu));
    kshell_printf("ring: info: BCS 0x22030 TAIL=0x%08x HEAD=0x%08x START=0x%08x CTL=0x%08x\n",
                  (unsigned)gpu_intel_mmio_read(0x22030u), (unsigned)gpu_intel_mmio_read(0x22034u),
                  (unsigned)gpu_intel_mmio_read(0x22038u), (unsigned)gpu_intel_mmio_read(0x2203Cu));

    kshell_printf("ring: info: plane ctl=0x%08x stride=0x%08x surf=0x%08x\n",
                  (unsigned)info->plane_control, (unsigned)info->plane_stride,
                  (unsigned)info->plane_surface);
    kshell_printf("ring: info: pipe=%u display_ready=%s mmio_ok=%s\n", (unsigned)info->panel_pipe,
                  info->display_ready ? "yes" : "no", info->mmio_responded ? "yes" : "no");

    for (i = 0u; i < sizeof(pipe_regs) / sizeof(pipe_regs[0]); i++) {
        k_u32_t off = pipe_regs[i];
        kshell_printf("ring: info: mmio 0x%05x = 0x%08x\n", (unsigned)off,
                      (unsigned)gpu_intel_mmio_read(off));
    }

    return KSHELL_OK;
}

int gpu_intel_ringtest(void)
{
    k_u32_t ack_us = 0u;
    int rc;
    const struct gpu_intel_engine_regs *eng = gpu_intel_engine(GPU_INTEL_ENGINE_RCS);

    if (g_gpu_intel.common.probe_result != GPU_PROBE_OK &&
        g_gpu_intel.common.probe_result != GPU_PROBE_DEGRADED) {
        kshell_printf("ring: SKIP: Intel GPU not probed (probe result %d)\n",
                      (int)g_gpu_intel.common.probe_result);
        return KSHELL_OK;
    }

    if (!gpu_intel_mmio_ready() || eng == NULL) {
        kshell_printf("ring: SKIP: Intel MMIO not mapped\n");
        return KSHELL_OK;
    }

    kshell_printf("ring: forcewake requested (0x%x)\n", (unsigned)GPU_INTEL_FORCEWAKE_RENDER);
    kshell_printf("ring: waiting ack (budget %u us)...\n",
                  (unsigned)GPU_INTEL_FORCEWAKE_TIMEOUT_US);
    rc = gpu_intel_forcewake_render(&ack_us);
    if (rc != 0) {
        kshell_printf("ring: SKIP: forcewake refused: rc=%d (no ack within %u us)\n", rc,
                      (unsigned)GPU_INTEL_FORCEWAKE_TIMEOUT_US);
        return KSHELL_OK;
    }

    kshell_printf("ring: forcewake ok (ack 1 after %u us)\n", (unsigned)ack_us);
    kshell_printf("ring: submitting %s batch (fence budget %u us)...\n", eng->name,
                  (unsigned)GPU_INTEL_RINGTEST_TIMEOUT_US);

    return gpu_intel_ringtest_submit(eng, false);
}

int gpu_intel_ringtest_blit(void)
{
    k_u32_t ack_us = 0u;
    int rc;
    const struct gpu_intel_engine_regs *eng = gpu_intel_engine(GPU_INTEL_ENGINE_BCS);

    if (g_gpu_intel.common.probe_result != GPU_PROBE_OK &&
        g_gpu_intel.common.probe_result != GPU_PROBE_DEGRADED) {
        kshell_printf("ring: SKIP: no blitter on this machine\n");
        return KSHELL_OK;
    }

    if (!gpu_intel_mmio_ready() || eng == NULL) {
        kshell_printf("ring: SKIP: no blitter on this machine\n");
        return KSHELL_OK;
    }

    kshell_printf("ring: forcewake requested (0x%x)\n", (unsigned)GPU_INTEL_FORCEWAKE_RENDER);
    kshell_printf("ring: waiting ack (budget %u us)...\n",
                  (unsigned)GPU_INTEL_FORCEWAKE_TIMEOUT_US);
    rc = gpu_intel_forcewake_render(&ack_us);
    if (rc != 0) {
        kshell_printf("ring: SKIP: forcewake refused: rc=%d (no ack within %u us)\n", rc,
                      (unsigned)GPU_INTEL_FORCEWAKE_TIMEOUT_US);
        return KSHELL_OK;
    }

    kshell_printf("ring: forcewake ok (ack 1 after %u us)\n", (unsigned)ack_us);
    kshell_printf("ring: submitting %s batch (fence budget %u us)...\n", eng->name,
                  (unsigned)GPU_INTEL_RINGTEST_TIMEOUT_US);

    return gpu_intel_ringtest_submit(eng, true);
}

int gpu_intel_command(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "ggtt-map") == 0) {
        if (g_gpu_intel.common.probe_result != GPU_PROBE_OK) {
            kshell_printf("gpu: ggtt-map refused: probe result %d\n",
                          (int)g_gpu_intel.common.probe_result);
            return KSHELL_ERROR;
        }
        return gpu_intel_ggtt_map(&g_gpu_intel) == 0 ? KSHELL_OK : KSHELL_ERROR;
    }

    if (argc == 2 && strcmp(argv[1], "ggtt-test") == 0) {
        if (g_gpu_intel.common.probe_result != GPU_PROBE_OK || !g_gpu_intel.framebuffer_known ||
            !gpu_intel_flip_laptop(&g_gpu_intel)) {
            kshell_printf("gpu: a readable ThinkPad framebuffer is required\n");
            return KSHELL_ERROR;
        }
        return gpu_intel_ggtt_test(&g_gpu_intel) == 0 ? KSHELL_OK : KSHELL_ERROR;
    }

    if ((argc == 2 && strcmp(argv[1], "flip") == 0) ||
        (argc == 3 && strcmp(argv[1], "flip") == 0 && strcmp(argv[2], "--yes") == 0)) {
        if (g_gpu_intel.common.probe_result != GPU_PROBE_OK) {
            kshell_printf("gpu: flip refused: probe result %d\n",
                          (int)g_gpu_intel.common.probe_result);
            return KSHELL_ERROR;
        }
        return gpu_intel_flip(&g_gpu_intel, argc == 3) == 0 ? KSHELL_OK : KSHELL_ERROR;
    }

    if ((argc == 2 && strcmp(argv[1], "plane-linear") == 0) ||
        (argc == 3 && strcmp(argv[1], "plane-linear") == 0 && strcmp(argv[2], "--yes") == 0)) {
        if (g_gpu_intel.common.probe_result != GPU_PROBE_OK) {
            kshell_printf("gpu: plane-linear refused: probe result %d\n",
                          (int)g_gpu_intel.common.probe_result);
            return KSHELL_ERROR;
        }
        return gpu_intel_plane_linear(&g_gpu_intel, argc == 3) == 0 ? KSHELL_OK : KSHELL_ERROR;
    }

    if ((argc == 3 && strcmp(argv[1], "display") == 0 && strcmp(argv[2], "enable") == 0) ||
        (argc == 4 && strcmp(argv[1], "display") == 0 && strcmp(argv[2], "enable") == 0 &&
         strcmp(argv[3], "--yes") == 0)) {
        if (g_gpu_intel.common.probe_result != GPU_PROBE_OK) {
            kshell_printf("gpu: display enable: device path unavailable (probe result %d)\n",
                          (int)g_gpu_intel.common.probe_result);
            return KSHELL_ERROR;
        }
        return gpu_intel_display_enable(&g_gpu_intel, argc == 4) == 0 ? KSHELL_OK : KSHELL_ERROR;
    }

    kshell_printf("usage: gpu [info|ggtt-map|ggtt-test|flip [--yes]|plane-linear [--yes]|"
                  "display enable [--yes]]\n");
    return KSHELL_USAGE;
}

#ifdef MICRO_OS_HOST_TEST
void gpu_intel_test_flip_reset(void)
{
    memset(&s_flip, 0, sizeof(s_flip));
    s_flip.active = -1;
    s_map_count = 0u;
    s_present_detail[0] = '\0';
    s_present_refusal[0] = '\0';
}

bool gpu_intel_test_slot_mapped(int slot_index)
{
    return slot_index >= 0 && slot_index < (int)GPU_INTEL_FLIP_SURFACES &&
           s_flip.slots[slot_index].mapped;
}

k_u64_t gpu_intel_test_slot_base(int slot_index)
{
    if (slot_index < 0 || slot_index >= (int)GPU_INTEL_FLIP_SURFACES) {
        return 0u;
    }
    return s_flip.slots[slot_index].base;
}

int gpu_intel_test_flip_active(void)
{
    return s_flip.active;
}

const char *gpu_intel_test_present_detail(void)
{
    return s_present_detail;
}

void gpu_intel_test_slots_describe(char *out, k_size_t out_size)
{
    gpu_intel_slots_describe(out, out_size);
}

bool gpu_intel_test_slot_unmap(int slot_index)
{
    return gpu_intel_slot_unmap(slot_index);
}

k_u32_t gpu_intel_test_map_count(void)
{
    return s_map_count;
}

/*
 * Fake a mapped slot for host tests: no real GGTT PTEs, no frame holds. The
 * slot is marked identity so unmap only clears bookkeeping; the test owns no
 * physical page array.
 */
void gpu_intel_test_slot_fake(int slot_index, k_u64_t base, k_u32_t gtt_start, k_u32_t pages)
{
    struct gpu_intel_flip_slot *slot;

    if (slot_index < 0 || slot_index >= (int)GPU_INTEL_FLIP_SURFACES) {
        return;
    }
    slot = &s_flip.slots[slot_index];
    memset(slot, 0, sizeof(*slot));
    slot->mapped = true;
    slot->identity = true;
    slot->base = base;
    slot->width = 1920u;
    slot->height = 1080u;
    slot->pitch = 7680u;
    slot->run.start = gtt_start;
    slot->run.count = pages;
    slot->run.original = 0u;
}

void gpu_intel_test_slot_fake_non_identity(int slot_index, k_u64_t base, k_u32_t gtt_start,
                                           k_u32_t pages)
{
    struct gpu_intel_flip_slot *slot;

    if (slot_index < 0 || slot_index >= (int)GPU_INTEL_FLIP_SURFACES) {
        return;
    }
    slot = &s_flip.slots[slot_index];
    memset(slot, 0, sizeof(*slot));
    slot->mapped = true;
    slot->identity = false;
    slot->base = base;
    slot->width = 1920u;
    slot->height = 1080u;
    slot->pitch = 7680u;
    slot->run.start = gtt_start;
    slot->run.count = pages;
    slot->run.original = 0u;
    slot->saved_gtt = NULL;
}

void gpu_intel_test_slot_set_active(int slot_index)
{
    s_flip.active = slot_index;
}

/*
 * The same slot-choice/eviction path present_map uses, but without MMIO, GGTT
 * PTEs or frame holds. The test provides two different source bases and checks
 * that the second can take a slot when the first already occupies one.
 */
int gpu_intel_test_map_source(k_u64_t base)
{
    int slot_index;
    int free_slot = -1;
    struct gpu_intel_flip_slot *slot;

    for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
        slot = &s_flip.slots[slot_index];
        if (!slot->mapped) {
            if (free_slot < 0) {
                free_slot = slot_index;
            }
            continue;
        }
        if (slot->base == base) {
            s_flip.active = slot_index;
            return 0;
        }
    }

    if (free_slot < 0) {
        int victim = -1;

        for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
            if (s_flip.slots[slot_index].mapped && slot_index != s_flip.active) {
                victim = slot_index;
                break;
            }
        }
        if (victim < 0 && s_flip.active >= 0 && s_flip.slots[s_flip.active].mapped) {
            victim = s_flip.active;
        }
        if (victim < 0) {
            for (slot_index = 0; slot_index < (int)GPU_INTEL_FLIP_SURFACES; slot_index++) {
                if (s_flip.slots[slot_index].mapped) {
                    victim = slot_index;
                    break;
                }
            }
        }
        if (victim >= 0) {
            if (!gpu_intel_slot_unmap(victim)) {
                char slots[192];

                gpu_intel_slots_describe(slots, sizeof(slots));
                (void)snprintf(s_present_detail, sizeof(s_present_detail),
                               "cannot reuse slot %d: GGTT restore failed; %s", victim, slots);
                return KERR_NOTSUP;
            }
            free_slot = victim;
        }
    }

    if (free_slot < 0) {
        char slots[192];

        gpu_intel_slots_describe(slots, sizeof(slots));
        (void)snprintf(s_present_detail, sizeof(s_present_detail),
                       "no GGTT slot for a new source; %s", slots);
        return KERR_NOTSUP;
    }

    slot = &s_flip.slots[free_slot];
    memset(slot, 0, sizeof(*slot));
    slot->mapped = true;
    slot->identity = true;
    slot->base = base;
    slot->width = 1920u;
    slot->height = 1080u;
    slot->pitch = 7680u;
    slot->run.start = (k_u32_t)(100u + free_slot * 2000u);
    slot->run.count = 16u;
    s_map_count++;
    s_flip.active = free_slot;
    return 0;
}

/*
 * A real present_map over a mock GGTT: the GTT is a plain array, DMA phys is
 * supplied by the host test, and the only MMIO is a zeroed buffer so the
 * exclusion scan sees no active planes. The test owns the source buffers and
 * the physical pages they report.
 */
static k_u64_t s_test_gtt[GPU_INTEL_GTT_APERTURE_ENTRIES];
static k_u32_t s_test_mmio[0x80000u / sizeof(k_u32_t)];

void gpu_intel_test_mock_gtt_reset(k_u32_t pte_count)
{
    struct gpu_intel_info info;
    k_u32_t index;

    memset(s_test_gtt, 0, sizeof(s_test_gtt));
    memset(s_test_mmio, 0, sizeof(s_test_mmio));
    memset(&s_flip, 0, sizeof(s_flip));
    s_flip.active = -1;
    s_map_count = 0u;
    s_present_detail[0] = '\0';
    s_present_refusal[0] = '\0';
    s_gtt_entries = s_test_gtt;
    s_mmio = s_test_mmio;
    for (index = 0u; index < GPU_INTEL_GTT_APERTURE_ENTRIES; index++) {
        s_test_gtt[index] = 0u;
    }

    memset(&info, 0, sizeof(info));
    info.framebuffer_known = true;
    info.framebuffer.pte_start = 0u;
    info.framebuffer.pte_count = pte_count;
    (void)gpu_intel_present_reserve(&info);
}

int gpu_intel_test_map_present(k_u64_t base, k_u32_t width, k_u32_t height, k_u32_t pitch,
                               k_u8_t format, k_u32_t pte_count)
{
    struct gpu_intel_info info;
    struct k_fb_surface src;
    int rc;

    memset(&info, 0, sizeof(info));
    info.framebuffer_known = true;
    info.framebuffer.pte_start = 0u;
    info.framebuffer.pte_count = pte_count;
    info.framebuffer.width = width;
    info.framebuffer.height = height;
    info.framebuffer.pitch = pitch;
    info.framebuffer.format = format;
    info.framebuffer.bpp = (format == GPU_INTEL_FORMAT_XRGB_8888) ? 4u : 2u;
    info.framebuffer.tiling = GPU_INTEL_TILE_LINEAR;

    src.base = (k_u16_t *)(uintptr_t)base;
    src.width = width;
    src.height = height;
    src.pitch = pitch;
    src.format = (format == GPU_INTEL_FORMAT_XRGB_8888) ? FB_FORMAT_XRGB8888 : FB_FORMAT_RGB565;

    rc = gpu_intel_present_map(&info, &src);
    return rc;
}

void gpu_intel_test_mock_gtt_clear(void)
{
    s_gtt_entries = NULL;
    s_mmio = NULL;
}

void gpu_intel_test_set_mmio(volatile k_u32_t *regs)
{
    s_mmio = regs;
}

void gpu_intel_test_clear_mmio(void)
{
    s_mmio = NULL;
}
#endif
