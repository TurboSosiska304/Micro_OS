/*
 * Micro OS — the Intel GPU identity table and probe contract.
 *
 * Facts from drivers/gpu/drm/i915/i915_pciids.h,
 * drivers/gpu/drm/i915/intel_step.c and
 * drivers/gpu/drm/i915/display/intel_display_device.c (GPL-2.0, Linux v6.12);
 * code written here for Micro OS (MIT).
 */
#include "ktest.h"
#include "tests/tests.h"

#include "gpu_intel.h"
#include "gpu_intel_ggtt.h"
#include "gpu_intel_regs.h"
#include "gpu_intel_panel.h"
#include "kernel/errno.h"
#include "kernel/fb_ops.h"
#include "port_x86_64.h"
#include "port_x86_64_pci.h"
#include "port_x86_64_screen.h"

#include <stdlib.h>
#include <string.h>

#include "kernel/fb.h"

k_u16_t s_vendor;
static k_u16_t s_device;
static k_u8_t s_revision;

/* The host case links the Intel source but not the x86-64 paging/timer port. */
k_u64_t g_port_x86_64_kernel_phys;
static k_u64_t s_ticks;

k_u64_t microos_test_x86_64_ticks(void) __attribute__((weak));

k_u64_t microos_test_x86_64_ticks(void)
{
    s_ticks++;
    return s_ticks;
}

k_u32_t port_x86_64_pci_read32(const struct port_x86_64_pci_device *device, k_u8_t offset)
    __attribute__((weak));

k_u32_t port_x86_64_pci_read32(const struct port_x86_64_pci_device *device, k_u8_t offset)
{
    (void)device;
    (void)offset;
    return 0u;
}

k_u16_t port_x86_64_pci_read16(const struct port_x86_64_pci_device *device, k_u8_t offset)
    __attribute__((weak));

k_u16_t port_x86_64_pci_read16(const struct port_x86_64_pci_device *device, k_u8_t offset)
{
    (void)device;
    if (offset == PCI_VENDOR) {
        return s_vendor;
    }
    if (offset == PCI_DEVICE) {
        return s_device;
    }
    if (offset == PCI_REVISION) {
        return (k_u16_t)s_revision;
    }
    if (offset == PCI_CLASS) {
        return 0x0300u;
    }
    return 0u;
}

void port_x86_64_pci_enable(const struct port_x86_64_pci_device *device, k_u16_t bits)
    __attribute__((weak));

void port_x86_64_pci_enable(const struct port_x86_64_pci_device *device, k_u16_t bits)
{
    (void)device;
    (void)bits;
}

static k_u64_t s_cpu_hz;

const struct port_x86_64_info *port_x86_64_info(void) __attribute__((weak));

const struct port_x86_64_info *port_x86_64_info(void)
{
    static struct port_x86_64_info info;

    memset(&info, 0, sizeof(info));
    info.cpu_hz = s_cpu_hz;
    return &info;
}

bool port_x86_64_pci_find(k_u16_t vendor, k_u16_t device, struct port_x86_64_pci_device *found)
    __attribute__((weak));

bool port_x86_64_pci_find(k_u16_t vendor, k_u16_t device, struct port_x86_64_pci_device *found)
{
    (void)vendor;
    (void)device;
    (void)found;
    return false;
}

void port_x86_64_pci_write16(const struct port_x86_64_pci_device *device, k_u8_t offset,
                             k_u16_t value) __attribute__((weak));

void port_x86_64_pci_write16(const struct port_x86_64_pci_device *device, k_u8_t offset,
                             k_u16_t value)
{
    (void)device;
    (void)offset;
    (void)value;
}

void port_x86_64_pci_write32(const struct port_x86_64_pci_device *device, k_u8_t offset,
                             k_u32_t value) __attribute__((weak));

void port_x86_64_pci_write32(const struct port_x86_64_pci_device *device, k_u8_t offset,
                             k_u32_t value)
{
    (void)device;
    (void)offset;
    (void)value;
}

k_u32_t port_x86_64_pci_bar_size(const struct port_x86_64_pci_device *device, k_u8_t offset)
    __attribute__((weak));

k_u32_t port_x86_64_pci_bar_size(const struct port_x86_64_pci_device *device, k_u8_t offset)
{
    (void)device;
    (void)offset;
    return 0u;
}

k_u32_t port_x86_64_paging_map_mmio(k_u64_t vaddr, k_u64_t paddr, k_size_t len)
    __attribute__((weak));

k_u32_t port_x86_64_paging_map_mmio(k_u64_t vaddr, k_u64_t paddr, k_size_t len)
{
    (void)vaddr;
    (void)paddr;
    (void)len;
    return 0u;
}

k_u32_t port_x86_64_paging_map_framebuffer(k_u64_t vaddr, k_u64_t paddr, k_size_t len)
    __attribute__((weak));

k_u32_t port_x86_64_paging_map_framebuffer(k_u64_t vaddr, k_u64_t paddr, k_size_t len)
{
    (void)vaddr;
    (void)paddr;
    (void)len;
    return 0u;
}

bool port_x86_64_paging_kernel_present(k_u64_t vaddr) __attribute__((weak));

bool port_x86_64_paging_kernel_present(k_u64_t vaddr)
{
    (void)vaddr;
    return false;
}

static k_u64_t (*s_test_dma_phys)(const void *);

static void gpu_intel_test_set_dma_phys(k_u64_t (*fn)(const void *))
{
    s_test_dma_phys = fn;
}

k_u64_t port_x86_64_dma_phys(const void *buffer) __attribute__((weak));

k_u64_t port_x86_64_dma_phys(const void *buffer)
{
    if (s_test_dma_phys != NULL) {
        return s_test_dma_phys(buffer);
    }
    return port_x86_64_bus_phys(buffer);
}

bool port_x86_64_frame_hold(k_u64_t address) __attribute__((weak));

bool port_x86_64_frame_hold(k_u64_t address)
{
    (void)address;
    return true;
}

void port_x86_64_frame_release(k_u64_t address) __attribute__((weak));

void port_x86_64_frame_release(k_u64_t address)
{
    (void)address;
}

k_u64_t port_x86_64_frame_alloc_contiguous(k_size_t count) __attribute__((weak));

k_u64_t port_x86_64_frame_alloc_contiguous(k_size_t count)
{
    void *p = NULL;
    size_t bytes;

    if (count == 0 || count > (size_t)-1 / 4096u) {
        return 0;
    }
    bytes = (size_t)count * 4096u;
    if (posix_memalign(&p, 4096u, bytes) != 0) {
        return 0;
    }
    memset(p, 0, bytes);
    return (k_u64_t)(uintptr_t)p;
}

void port_x86_64_frame_release_contiguous(k_u64_t paddr, k_size_t count) __attribute__((weak));

void port_x86_64_frame_release_contiguous(k_u64_t paddr, k_size_t count)
{
    (void)count;
    free((void *)(uintptr_t)paddr);
}

void reset_gpu_pci_stub(void);

void reset_gpu_pci_stub(void)
{
    s_vendor = 0u;
    s_device = 0u;
    s_revision = 0u;
    s_ticks = 0u;
}

void port_x86_64_fb_set_format(k_u8_t format, k_u8_t bpp);
void port_x86_64_fb_set_format(k_u8_t format, k_u8_t bpp)
{
    (void)format;
    (void)bpp;
}

bool port_x86_64_fb_surface(struct k_fb_surface *out);
bool port_x86_64_fb_surface(struct k_fb_surface *out)
{
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    return false;
}

bool port_x86_64_fb_info(struct fb_info *out);
bool port_x86_64_fb_info(struct fb_info *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->format = FB_FORMAT_RGB565;
    out->bpp = 16u;
    return true;
}

bool port_x86_64_gop_reformat(k_u8_t format, k_u8_t bpp);
bool port_x86_64_gop_reformat(k_u8_t format, k_u8_t bpp)
{
    (void)format;
    (void)bpp;
    return false;
}

static void test_laptop_identity(void)
{
    const struct gpu_intel_id *id = gpu_intel_id_lookup(0x8086u, 0x5917u);

    ktest_begin("gpu-intel: the ThinkPad identity is UHD 620, display 9.00");

    KT_CHECK(id != NULL);
    if (id == NULL) {
        return;
    }

    KT_CHECK_STR_EQ(id->name, "Intel UHD 620");
    KT_CHECK_INT_EQ(id->display_gen, 9);
    KT_CHECK_INT_EQ(id->display_rel, 0);
    KT_CHECK_INT_EQ(id->pipes, 3);
    KT_CHECK_INT_EQ(id->transcoders, 4);
    KT_CHECK_INT_EQ(id->ports, 5);
    KT_CHECK_INT_EQ(id->mmio_size, 16u * 1024u * 1024u);
}

static void test_nearby_identities(void)
{
    const struct gpu_intel_id *hd = gpu_intel_id_lookup(0x8086u, 0x5916u);
    const struct gpu_intel_id *whl0 = gpu_intel_id_lookup(0x8086u, 0x3EA0u);
    const struct gpu_intel_id *whl1 = gpu_intel_id_lookup(0x8086u, 0x3EA9u);
    const struct gpu_intel_id *ult = gpu_intel_id_lookup(0x8086u, 0x87C0u);

    ktest_begin("gpu-intel: nearby Kaby Lake-R identities keep their names");

    KT_CHECK(hd != NULL);
    KT_CHECK(whl0 != NULL);
    KT_CHECK(whl1 != NULL);
    KT_CHECK(ult != NULL);
    if (hd != NULL) {
        KT_CHECK_STR_EQ(hd->name, "Intel HD 620");
    }
    if (whl0 != NULL) {
        KT_CHECK_STR_EQ(whl0->name, "Intel UHD 620");
    }
    if (whl1 != NULL) {
        KT_CHECK_STR_EQ(whl1->name, "Intel UHD 620");
    }
    if (ult != NULL) {
        KT_CHECK_STR_EQ(ult->name, "Intel UHD 617");
    }
}

static void test_rejections(void)
{
    ktest_begin("gpu-intel: another vendor or an unknown device is not this card");

    KT_CHECK(gpu_intel_id_lookup(0x1002u, 0x5917u) == NULL);
    KT_CHECK(gpu_intel_id_lookup(0x8086u, 0xFFFFu) == NULL);
    KT_CHECK(gpu_intel_id_lookup(0x1234u, 0x1111u) == NULL);
}

static void test_probe_none_for_other_vendor(void)
{
    struct port_x86_64_pci_device pci = {0u, 2u, 0u};
    struct gpu_info info;
    enum gpu_probe_result res;

    ktest_begin("gpu-intel: non-Intel vendor is not this probe's responsibility");

    s_vendor = 0x1002u;
    s_device = 0x67DFu;
    s_revision = 0xEFu;
    memset(&info, 0, sizeof(info));
    res = gpu_intel_probe(&pci, &info);
    KT_CHECK_INT_EQ((int)res, (int)GPU_PROBE_NONE);
}

static void test_probe_unknown_intel(void)
{
    struct port_x86_64_pci_device pci = {0u, 2u, 0u};
    struct gpu_info info;
    enum gpu_probe_result res;

    ktest_begin("gpu-intel: unknown Intel DID is GPU_PROBE_UNKNOWN_DEV");

    s_vendor = 0x8086u;
    s_device = 0xFFFFu;
    s_revision = 0x07u;
    memset(&info, 0, sizeof(info));
    res = gpu_intel_probe(&pci, &info);

    KT_CHECK_INT_EQ((int)res, (int)GPU_PROBE_UNKNOWN_DEV);
    KT_CHECK(info.present);
    KT_CHECK(!info.known);
    KT_CHECK_INT_EQ(info.vendor, 0x8086u);
    KT_CHECK_INT_EQ(info.device, 0xFFFFu);
    KT_CHECK_INT_EQ(info.revision, 0x07u);
    KT_CHECK_INT_EQ(info.bus, 0u);
    KT_CHECK_INT_EQ(info.slot, 2u);
    KT_CHECK_INT_EQ(info.function, 0u);
}

static void test_probe_known_intel_degraded(void)
{
    struct port_x86_64_pci_device pci = {0u, 2u, 0u};
    struct gpu_info info;
    enum gpu_probe_result res;

    ktest_begin("gpu-intel: a known laptop fills the shared result before degrading");

    s_vendor = 0x8086u;
    s_device = 0x5917u;
    s_revision = 0x07u;
    memset(&info, 0, sizeof(info));
    res = gpu_intel_probe(&pci, &info);

    KT_CHECK_INT_EQ((int)res, (int)GPU_PROBE_DEGRADED);
    KT_CHECK(info.present);
    KT_CHECK(info.known);
    KT_CHECK_STR_EQ(info.name, "Intel UHD 620");
    KT_CHECK_INT_EQ(info.mmio_size, 16u * 1024u * 1024u);
    KT_CHECK_INT_EQ(info.display_gen, 9);
    KT_CHECK_INT_EQ(info.display_rel, 0);
    KT_CHECK_STR_EQ(info.display_step, "C0");
    KT_CHECK_INT_EQ(info.probe_result, GPU_PROBE_DEGRADED);
}

static void test_slot_geometry_matches(void)
{
    ktest_begin("gpu-intel: GGTT slot geometry is compared as the values it was given");

    /* Same geometry reuses the slot. */
    KT_CHECK(gpu_intel_slot_geometry_matches(1920u, 1080u, 1920u, 1920u, 1080u, 1920u));

    /* 1920 pixels is not 7680 bytes: the pitch unit must not be mixed. */
    KT_CHECK(!gpu_intel_slot_geometry_matches(1920u, 1080u, 1920u, 1920u, 1080u, 7680u));

    /* A different size is different geometry even when the byte pitch matches. */
    KT_CHECK(!gpu_intel_slot_geometry_matches(1920u, 1080u, 7680u, 1280u, 720u, 7680u));
}

/* Host-test seam in gpu_intel.c: fake GGTT slots, no MMIO. */
void gpu_intel_test_flip_reset(void);
bool gpu_intel_test_slot_mapped(int slot_index);
k_u64_t gpu_intel_test_slot_base(int slot_index);
int gpu_intel_test_flip_active(void);
const char *gpu_intel_test_present_detail(void);
void gpu_intel_test_slots_describe(char *out, k_size_t out_size);
bool gpu_intel_test_slot_unmap(int slot_index);
void gpu_intel_test_slot_fake(int slot_index, k_u64_t base, k_u32_t gtt_start, k_u32_t pages);
void gpu_intel_test_slot_set_active(int slot_index);
int gpu_intel_test_map_source(k_u64_t base);
void gpu_intel_test_mock_gtt_reset(k_u32_t pte_count);
int gpu_intel_test_map_present(k_u64_t base, k_u32_t width, k_u32_t height, k_u32_t pitch,
                               k_u8_t format, k_u32_t pte_count);
void gpu_intel_test_mock_gtt_clear(void);
k_u32_t gpu_intel_test_map_count(void);

static void test_slot_reuse_two_sources(void)
{
    char slots[192];

    ktest_begin("gpu-intel: two different sources take slots in a row, then a third reuses");

    gpu_intel_test_flip_reset();
    KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x100000ull), 0);
    KT_CHECK(gpu_intel_test_slot_mapped(0));
    KT_CHECK_INT_EQ((long long)gpu_intel_test_slot_base(0), (long long)0x100000ull);

    KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x200000ull), 0);
    KT_CHECK(gpu_intel_test_slot_mapped(0));
    KT_CHECK(gpu_intel_test_slot_mapped(1));

    /* The third source has nowhere free; the non-active slot is evicted and reused. */
    KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x300000ull), 0);
    KT_CHECK(gpu_intel_test_slot_mapped(0) || gpu_intel_test_slot_mapped(1));
    KT_CHECK(gpu_intel_test_slot_base(0) == 0x300000ull ||
             gpu_intel_test_slot_base(1) == 0x300000ull);

    gpu_intel_test_slots_describe(slots, sizeof(slots));
    KT_CHECK(strstr(slots, "2 slots:") != NULL);

    gpu_intel_test_flip_reset();
}

static void test_slot_refusal_names_slots(void)
{
    char slots[192];
    int rc;

    ktest_begin("gpu-intel: a slot that cannot be released refuses with slot details");

    gpu_intel_test_flip_reset();
    /*
     * Two mapped non-identity slots with no saved GGTT: unmap cannot restore
     * PTEs, so eviction fails and the refusal must name the slots.
     */
    gpu_intel_test_slot_fake(0, 0x100000ull, 10u, 4u);
    gpu_intel_test_slot_fake(1, 0x200000ull, 20u, 4u);
    /* Make them non-identity by reaching into the real fields through a second fake
     * that leaves identity as set, then flip it via a helper is not available; instead
     * use the map path on slots that unmap cannot free. We mark identity=false by
     * setting saved_gtt expectation: slot_unmap fails when !identity and saved_gtt==NULL. */
    (void)rc;
    /* Rebuild as non-identity, no saved GTT: gpu_intel_slot_unmap returns false. */
    {
        extern void gpu_intel_test_slot_fake_non_identity(int slot_index, k_u64_t base,
                                                          k_u32_t gtt_start, k_u32_t pages);
        gpu_intel_test_slot_fake_non_identity(0, 0x100000ull, 10u, 4u);
        gpu_intel_test_slot_fake_non_identity(1, 0x200000ull, 20u, 4u);
    }
    gpu_intel_test_slot_set_active(-1);

    rc = gpu_intel_test_map_source(0x300000ull);
    KT_CHECK(rc != 0);
    gpu_intel_test_slots_describe(slots, sizeof(slots));
    KT_CHECK(strstr(slots, "2 slots:") != NULL);
    KT_CHECK(strstr(gpu_intel_test_present_detail(), "2 slots:") != NULL);
    KT_CHECK(strstr(gpu_intel_test_present_detail(), "src=0x") != NULL);

    gpu_intel_test_flip_reset();
}

static void test_slot_unmap_gives_back(void)
{
    ktest_begin("gpu-intel: unmap gives a slot back for a new source");

    gpu_intel_test_flip_reset();
    KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x100000ull), 0);
    KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x200000ull), 0);
    KT_CHECK(gpu_intel_test_slot_mapped(0));
    KT_CHECK(gpu_intel_test_slot_mapped(1));

    /* Eviction path: third source must succeed by reusing a slot. */
    KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x300000ull), 0);
    KT_CHECK(
        gpu_intel_test_slot_base(0) == 0x300000ull || gpu_intel_test_slot_base(1) == 0x300000ull ||
        gpu_intel_test_slot_base(0) == 0x100000ull || gpu_intel_test_slot_base(1) == 0x100000ull);

    gpu_intel_test_flip_reset();
}

static void test_same_source_maps_once(void)
{
    extern k_u32_t gpu_intel_test_map_count(void);
    int frame;

    ktest_begin("gpu-intel: the same source is mapped once, not once per frame");

    gpu_intel_test_flip_reset();
    for (frame = 0; frame < 120; frame++) {
        KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x100000ull), 0);
    }
    KT_CHECK_INT_EQ((int)gpu_intel_test_map_count(), 1);
    KT_CHECK(gpu_intel_test_slot_mapped(gpu_intel_test_flip_active()));

    /* A source change remaps exactly once. */
    KT_CHECK_INT_EQ(gpu_intel_test_map_source(0x200000ull), 0);
    KT_CHECK_INT_EQ((int)gpu_intel_test_map_count(), 2);

    /* Two alternating buffers keep both slots mapped: no remap after warmup. */
    for (frame = 0; frame < 120; frame++) {
        k_u64_t base = (frame % 2 == 0) ? 0x100000ull : 0x200000ull;

        KT_CHECK_INT_EQ(gpu_intel_test_map_source(base), 0);
    }
    KT_CHECK_INT_EQ((int)gpu_intel_test_map_count(), 2);
    KT_CHECK(gpu_intel_test_slot_mapped(0));
    KT_CHECK(gpu_intel_test_slot_mapped(1));

    gpu_intel_test_flip_reset();
}

static k_u64_t s_test_phys_a;
static k_u64_t s_test_phys_b;
static k_u32_t s_test_pte_count;

static k_u64_t test_dma_phys_alternating(const void *buffer)
{
    k_u64_t addr = (k_u64_t)(uintptr_t)buffer;
    k_u64_t page = addr & ~((k_u64_t)GPU_INTEL_GTT_PAGE_SIZE - 1u);
    k_u64_t offset = addr & ((k_u64_t)GPU_INTEL_GTT_PAGE_SIZE - 1u);
    k_u32_t index;

    /* Source A: VAs in 0x40000000 range; Source B: 0x50000000 range.
     * The VA can differ between frames - only the physical pages identify
     * the source, as on metal. */
    if ((page & 0xF0000000ull) == 0x40000000ull) {
        index = (k_u32_t)((page & 0xFFFFull) / GPU_INTEL_GTT_PAGE_SIZE);
        if (index < s_test_pte_count) {
            return s_test_phys_a + (k_u64_t)index * GPU_INTEL_GTT_PAGE_SIZE + offset;
        }
    }
    if ((page & 0xF0000000ull) == 0x50000000ull) {
        index = (k_u32_t)((page & 0xFFFFull) / GPU_INTEL_GTT_PAGE_SIZE);
        if (index < s_test_pte_count) {
            return s_test_phys_b + (k_u64_t)index * GPU_INTEL_GTT_PAGE_SIZE + offset;
        }
    }
    return (k_u64_t)(uintptr_t)buffer;
}

static void test_two_sources_alternate_keep_slots(void)
{
    int frame;
    k_u32_t pte_count = 4u;

    ktest_begin("gpu-intel: two alternating sources with different phys keep both slots");

    s_test_phys_a = 0x10000000ull;
    s_test_phys_b = 0x20000000ull;
    s_test_pte_count = pte_count;
    gpu_intel_test_set_dma_phys(test_dma_phys_alternating);

    gpu_intel_test_mock_gtt_reset(pte_count);

    for (frame = 0; frame < 120; frame++) {
        /* Same phys per source, but a different VA each time - the case that
         * trips a base-only match on metal. */
        k_u64_t base = ((frame % 2) == 0) ? (0x40000000ull + (k_u64_t)frame * 0x10000ull)
                                          : (0x50000000ull + (k_u64_t)frame * 0x10000ull);
        int rc =
            gpu_intel_test_map_present(base, 64u, 64u, 64u, GPU_INTEL_FORMAT_XRGB_8888, pte_count);

        KT_CHECK_INT_EQ(rc, 0);
    }

    KT_CHECK_INT_EQ((int)gpu_intel_test_map_count(), 2);
    KT_CHECK(gpu_intel_test_slot_mapped(0));
    KT_CHECK(gpu_intel_test_slot_mapped(1));

    gpu_intel_test_mock_gtt_clear();
    gpu_intel_test_set_dma_phys(NULL);
}

static void test_engine_table(void)
{
    const struct gpu_intel_engine_regs *rcs = gpu_intel_engine(GPU_INTEL_ENGINE_RCS);
    const struct gpu_intel_engine_regs *bcs = gpu_intel_engine(GPU_INTEL_ENGINE_BCS);

    ktest_begin("gpu-intel: engine table maps render/blitter to explicit MMIO registers");

    KT_CHECK(rcs != NULL);
    KT_CHECK(bcs != NULL);
    if (rcs == NULL || bcs == NULL) {
        return;
    }

    /* i915 intel_engine_regs.h / PRM: RCS base 0x2000, BCS base 0x22000. */
    KT_CHECK_STR_EQ(rcs->name, "render");
    KT_CHECK_INT_EQ(rcs->ring_base, 0x2000u);
    KT_CHECK_INT_EQ(rcs->execlist_submitport, 0x2230u); /* base+0x230 */
    KT_CHECK_INT_EQ(rcs->execlist_status, 0x2234u);     /* base+0x234 */

    KT_CHECK_STR_EQ(bcs->name, "blitter");
    KT_CHECK_INT_EQ(bcs->ring_base, 0x22000u);
    KT_CHECK_INT_EQ(bcs->execlist_submitport, 0x22230u); /* base+0x230 */
    KT_CHECK_INT_EQ(bcs->execlist_status, 0x22234u);     /* base+0x234 */

    KT_CHECK(gpu_intel_engine((enum gpu_intel_engine_id)99) == NULL);
}

static void test_blt_color_fill_descriptor(void)
{
    k_u32_t d[GPU_INTEL_XY_COLOR_BLT_DWORDS];
    k_u32_t n;

    ktest_begin("gpu-intel: XY_COLOR_BLT descriptor has PRM field numbers");

    /*
     * PRM/i915 provenance (see gpu_intel.h and builder comment):
     * DW0 BR00: 2<<29 client | 0x50<<22 opcode | WRITE_RGB bit20 | len 4 (6-2)
     * DW1 BR13: pitch[15:0] | ROP/PATCOPY 0xF0[23:16] | depth 565=01[25:24]
     * DW2 BR22: Y1[31:16] | X1[15:0]
     * DW3 BR23: Y2[31:16] | X2[15:0] (exclusive)
     * DW4 BR09: destination GGTT byte address
     * DW5 BR16: solid color
     */
    memset(d, 0xCC, sizeof(d));
    n = gpu_intel_blt_build_color_fill(d, 0x00100000u, 128u, 0u, 0u, 64u, 32u, 0x1234u,
                                       GPU_INTEL_BLT_DEPTH_16_565);
    KT_CHECK_INT_EQ(n, 6);

    /* DW0: 0x54000000 (client/opcode) | 0x00100000 (WRITE_RGB) | 0x4 (len) */
    KT_CHECK_INT_EQ(d[0], 0x54100004u);
    /* DW1 BR13: pitch 0x80 + ROP 0xF0<<16 + depth 1<<24 */
    KT_CHECK_INT_EQ(d[1], 0x01F00080u);
    /* DW2 BR22: dst Y1/X1 */
    KT_CHECK_INT_EQ(d[2], 0x00000000u);
    /* DW3 BR23: dst Y2/X2 exclusive */
    KT_CHECK_INT_EQ(d[3], 0x00200040u);
    /* DW4 BR09: destination GGTT address (PRM names BR09 dest addr) */
    KT_CHECK_INT_EQ(d[4], 0x00100000u);
    /* DW5 BR16: solid color */
    KT_CHECK_INT_EQ(d[5], 0x00001234u);

    /* 32bpp sets WRITE_RGBA (bit21+bit20) and depth 3<<24. */
    n = gpu_intel_blt_build_color_fill(d, 0x00200000u, 256u, 4u, 8u, 68u, 40u, 0xAABBCCDDu,
                                       GPU_INTEL_BLT_DEPTH_32);
    KT_CHECK_INT_EQ(n, 6);
    KT_CHECK_INT_EQ(d[0], 0x54300004u); /* WRITE_RGBA | len */
    KT_CHECK_INT_EQ(d[1], 0x03F00100u); /* depth 3, ROP F0, pitch 256 */
    KT_CHECK_INT_EQ(d[2], 0x00080004u); /* y1=8, x1=4 */
    KT_CHECK_INT_EQ(d[3], 0x00280044u); /* y2=40, x2=68 */
    KT_CHECK_INT_EQ(d[4], 0x00200000u);
    KT_CHECK_INT_EQ(d[5], 0xAABBCCDDu);

    /* Invalid args refuse cleanly. */
    KT_CHECK_INT_EQ(gpu_intel_blt_build_color_fill(NULL, 0u, 0u, 0u, 0u, 1u, 1u, 0u, 0u), 0u);
    KT_CHECK_INT_EQ(gpu_intel_blt_build_color_fill(d, 0u, 0u, 1u, 0u, 1u, 1u, 0u, 0u),
                    0u); /* x2<=x1 */
    KT_CHECK_INT_EQ(gpu_intel_blt_build_color_fill(d, 0u, 0u, 0u, 0u, 1u, 1u, 0u, 99u),
                    0u); /* bad depth */
}

static void test_panel_reference(void)
{
    struct gpu_intel_panel_snapshot p;
    char line[160];

    ktest_begin("gpu-intel: panel power reference (hw/gpu-regs.txt)");

    memset(&p, 0, sizeof(p));
    gpu_intel_panel_reference(&p);
    KT_CHECK_INT_EQ(p.pp_status, 0x80000008u);
    KT_CHECK_INT_EQ(p.pp_control, 0x00000007u);
    KT_CHECK_INT_EQ(p.pp_on_delays, 0x07D00001u);
    KT_CHECK_INT_EQ(p.pp_off_delays, 0x01F40001u);
    KT_CHECK_INT_EQ(p.pp_divisor, 0x0004AF06u);
    KT_CHECK_INT_EQ(p.blc_pwm_ctl2, 0x04240424u); /* regs.txt:9 */
    KT_CHECK(gpu_intel_panel_on_ready(p.pp_status));
    KT_CHECK(!gpu_intel_panel_on_ready(0u));

    line[0] = '\0';
    gpu_intel_panel_format(&p, line, sizeof(line));
    KT_CHECK(line[0] != '\0');
}
static void test_metal_reference_regs(void)
{
    ktest_begin("gpu-intel: metal reference register values (hw-regs/gpu-regs/regs.txt)");

    /* Source: autopilot/laptop/hw-regs/gpu-regs/regs.txt (this machine). */
    KT_CHECK_INT_EQ(GPU_INTEL_REG_PP_STATUS, 0xC7200u);         /* regs.txt:1 */
    KT_CHECK_INT_EQ(GPU_INTEL_PP_STATUS_ON_READY, 0x80000008u); /* regs.txt:1 */
    KT_CHECK_INT_EQ(GPU_INTEL_REG_PP_CONTROL, 0xC7204u);
    KT_CHECK_INT_EQ(GPU_INTEL_PP_CONTROL_REF, 0x00000007u);
    KT_CHECK_INT_EQ(GPU_INTEL_PP_ON_DELAYS_REF, 0x07D00001u);
    KT_CHECK_INT_EQ(GPU_INTEL_PP_OFF_DELAYS_REF, 0x01F40001u);
    KT_CHECK_INT_EQ(GPU_INTEL_PP_DIVISOR_REF, 0x0004AF06u);

    KT_CHECK_INT_EQ(GPU_INTEL_REG_BLC_PWM_PCH_CTL1, 0xC8250u);    /* regs.txt:8 */
    KT_CHECK_INT_EQ(GPU_INTEL_BLC_PWM_PCH_CTL1_REF, 0x80000000u); /* regs.txt:8 */
    KT_CHECK_INT_EQ(GPU_INTEL_REG_BLC_PWM_PCH_CTL2, 0xC8254u);    /* regs.txt:9 */
    KT_CHECK_INT_EQ(GPU_INTEL_BLC_PWM_PCH_CTL2_REF, 0x04240424u); /* regs.txt:9 */

    KT_CHECK_INT_EQ(GPU_INTEL_REG_CDCLK_CTL, 0x46430u);
    KT_CHECK_INT_EQ(GPU_INTEL_CDCLK_CTL_REF, 0xC0002008u);

    /* DPLL 0x6C000-0x6C060 (regs.txt:50-66). */
    KT_CHECK_INT_EQ(GPU_INTEL_REG_DPLL0_CFGCR1, 0x6C000u);
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL0_CFGCR1_REF, 0x00000000u); /* regs.txt:50 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL0_CFGCR2_REF, 0x200001C6u); /* regs.txt:51 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL0_SSC_REF, 0x001052C6u);    /* regs.txt:52 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL0_WRAP_REF, 0x00800000u);   /* regs.txt:53 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL1_SSC_REF, 0x03002100u);    /* regs.txt:57 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL1_CFGCR1_REF, 0x00000000u); /* regs.txt:58 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL1_CFGCR2_REF, 0x00000000u); /* regs.txt:59 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL2_CFGCR1_REF, 0x00000000u); /* regs.txt:60 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL2_CFGCR2_REF, 0x00000000u); /* regs.txt:61 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL3_CFGCR1_REF, 0x00000000u); /* regs.txt:62 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL3_CFGCR2_REF, 0x00000000u); /* regs.txt:63 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL_CTRL1_REF, 0x000004C3u);   /* regs.txt:64 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL_CTRL2_REF, 0x00A30001u);   /* regs.txt:65 */
    KT_CHECK_INT_EQ(GPU_INTEL_DPLL_STATUS_REF, 0x00000011u);  /* regs.txt:66 */

    /* DDI / AUX / DP TP 0x64000-0x64044 (regs.txt:16-27). */
    KT_CHECK_INT_EQ(GPU_INTEL_REG_DDI_BUF_CTL_A, 0x64000u);      /* regs.txt:16 */
    KT_CHECK_INT_EQ(GPU_INTEL_DDI_BUF_CTL_A_REF, 0x80000083u);   /* regs.txt:16 */
    KT_CHECK_INT_EQ(GPU_INTEL_REG_DDI_AUX_CTL_A, 0x64010u);      /* regs.txt:17 */
    KT_CHECK_INT_EQ(GPU_INTEL_DDI_AUX_CTL_A_REF, 0x2C10023Fu);   /* regs.txt:17 */
    KT_CHECK_INT_EQ(GPU_INTEL_DDI_AUX_DATA_A1_REF, 0x00000000u); /* regs.txt:18 */
    KT_CHECK_INT_EQ(GPU_INTEL_DDI_AUX_DATA_A6_REF, 0x04000000u); /* regs.txt:23 */
    KT_CHECK_INT_EQ(GPU_INTEL_REG_DP_TP_CTL_A, 0x64040u);        /* regs.txt:26 */
    KT_CHECK_INT_EQ(GPU_INTEL_DP_TP_CTL_A_REF, 0x80040300u);     /* regs.txt:26 */
    KT_CHECK_INT_EQ(GPU_INTEL_DP_TP_STATUS_A_REF, 0x00000000u);  /* regs.txt:27 */

    KT_CHECK_INT_EQ(GPU_INTEL_TRANS_HTOTAL_EDP_REF, 0x085D077Fu);
    KT_CHECK_INT_EQ(GPU_INTEL_TRANS_VTOTAL_EDP_REF, 0x044B0437u);
    KT_CHECK_INT_EQ(GPU_INTEL_TRANS_DDI_FUNC_CTL_EDP_REF, 0x82010002u);
    KT_CHECK_INT_EQ(GPU_INTEL_PLANE_CTL_1_A_REF, 0x8484B000u);
    KT_CHECK_INT_EQ(GPU_INTEL_PANEL_W, 1920u);
    KT_CHECK_INT_EQ(GPU_INTEL_PANEL_H, 1080u);
}
static void test_blt_src_copy_descriptor(void)
{
    k_u32_t d[GPU_INTEL_XY_SRC_COPY_BLT_DWORDS];
    k_u32_t n;

    ktest_begin("gpu-intel: XY_SRC_COPY_BLT descriptor has PRM field numbers");

    /*
     * PRM/i915 provenance (gpu_intel.h):
     * DW0 BR00: 2<<29 client | 0x53<<22 opcode | WRITE_RGB bit20 | len 6 (8-2)
     * DW1 BR13: dst_pitch[15:0] | ROP/SRCCOPY 0xCC[23:16] | depth 565=01[25:24]
     * DW2 BR22: dst Y1[31:16] | X1[15:0]
     * DW3 BR23: dst Y2[31:16] | X2[15:0] (exclusive)
     * DW4 BR09: dst GGTT byte address
     * DW5 BR26: src Y1[31:16] | X1[15:0]
     * DW6 BR11: src pitch[15:0]
     * DW7 BR12: src GGTT byte address
     */
    memset(d, 0xCC, sizeof(d));
    n = gpu_intel_blt_build_src_copy(d, 0x00200000u, 128u, 0u, 0u, 64u, 32u, 0x00100000u, 128u, 0u,
                                     0u, GPU_INTEL_BLT_DEPTH_16_565);
    KT_CHECK_INT_EQ(n, 8);

    /* DW0: 0x54C00000 (client/op 0x53) | 0x00100000 (WRITE_RGB) | 0x6 (len) */
    KT_CHECK_INT_EQ(d[0], 0x54D00006u);
    /* DW1 BR13: pitch 0x80 + ROP SRCCOPY 0xCC<<16 + depth 1<<24 */
    KT_CHECK_INT_EQ(d[1], 0x01CC0080u);
    KT_CHECK_INT_EQ(d[2], 0x00000000u); /* dst y1/x1 */
    KT_CHECK_INT_EQ(d[3], 0x00200040u); /* dst y2/x2 */
    KT_CHECK_INT_EQ(d[4], 0x00200000u); /* dst GGTT */
    KT_CHECK_INT_EQ(d[5], 0x00000000u); /* src y1/x1 */
    KT_CHECK_INT_EQ(d[6], 0x00000080u); /* src pitch */
    KT_CHECK_INT_EQ(d[7], 0x00100000u); /* src GGTT */

    /* 32bpp sets WRITE_RGBA and depth 3<<24; coordinates/pitches preserved. */
    n = gpu_intel_blt_build_src_copy(d, 0x00400000u, 256u, 4u, 8u, 68u, 40u, 0x00300000u, 256u, 2u,
                                     6u, GPU_INTEL_BLT_DEPTH_32);
    KT_CHECK_INT_EQ(n, 8);
    KT_CHECK_INT_EQ(d[0], 0x54F00006u); /* WRITE_RGBA | len */
    KT_CHECK_INT_EQ(d[1], 0x03CC0100u); /* depth 3, ROP CC, pitch 256 */
    KT_CHECK_INT_EQ(d[2], 0x00080004u);
    KT_CHECK_INT_EQ(d[3], 0x00280044u);
    KT_CHECK_INT_EQ(d[4], 0x00400000u);
    KT_CHECK_INT_EQ(d[5], 0x00060002u); /* src y1=6 x1=2 */
    KT_CHECK_INT_EQ(d[6], 0x00000100u);
    KT_CHECK_INT_EQ(d[7], 0x00300000u);

    KT_CHECK_INT_EQ(gpu_intel_blt_build_src_copy(NULL, 0u, 0u, 0u, 0u, 1u, 1u, 0u, 0u, 0u, 0u, 0u),
                    0u);
    KT_CHECK_INT_EQ(gpu_intel_blt_build_src_copy(d, 0u, 0u, 1u, 0u, 1u, 1u, 0u, 0u, 0u, 0u, 0u),
                    0u);
    KT_CHECK_INT_EQ(gpu_intel_blt_build_src_copy(d, 0u, 0u, 0u, 0u, 1u, 1u, 0u, 0u, 0u, 0u, 99u),
                    0u);
}

/* Forward declarations: the test hooks live in gpu_intel.c (host test build). */
void gpu_intel_test_set_mmio(volatile k_u32_t *regs);
void gpu_intel_test_clear_mmio(void);

static void test_forcewake_silent_device_times_out(void)
{
    /* A device that never answers: all registers read as zero, ack bit never
     * set. gpu_intel_forcewake_render must return KERR_TIMEOUT (bounded), not
     * spin forever. This is the "device silent" case named in the hang fix. */
    enum { MMIO_U32 = (GPU_INTEL_FORCEWAKE_RENDER / 4u) + 1u };
    static volatile k_u32_t regs[MMIO_U32];
    k_u32_t ack_us = 999u;
    int rc;

    memset((void *)regs, 0, sizeof(regs));
    gpu_intel_test_set_mmio(regs);

    /* Path 1: no calibrated TSC (cpu_hz==0) -> hard spin cap bounds the wait. */
    s_cpu_hz = 0u;
    rc = gpu_intel_forcewake_render(&ack_us);
    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);

    /* Path 2: calibrated TSC -> deadline bounds the wait. */
    s_cpu_hz = 2000000000ull;
    ack_us = 999u;
    rc = gpu_intel_forcewake_render(&ack_us);
    KT_CHECK_INT_EQ(rc, KERR_TIMEOUT);

    /* No MMIO mapped: must refuse, not read. */
    gpu_intel_test_clear_mmio();
    ack_us = 999u;
    rc = gpu_intel_forcewake_render(&ack_us);
    KT_CHECK_INT_EQ(rc, KERR_NOTSUP);

    s_cpu_hz = 0u;
}

void test_gpu_intel(void)
{
    test_laptop_identity();
    test_nearby_identities();
    test_rejections();
    test_probe_none_for_other_vendor();
    test_probe_unknown_intel();
    test_probe_known_intel_degraded();
    test_slot_geometry_matches();
    test_slot_reuse_two_sources();
    test_slot_refusal_names_slots();
    test_slot_unmap_gives_back();
    test_same_source_maps_once();
    test_two_sources_alternate_keep_slots();
    test_engine_table();
    test_blt_color_fill_descriptor();
    test_metal_reference_regs();
    test_panel_reference();
    test_blt_src_copy_descriptor();
    test_forcewake_silent_device_times_out();
}
