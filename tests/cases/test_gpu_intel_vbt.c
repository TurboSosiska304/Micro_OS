/*
 * Micro OS — VBT/OPREGION decoder test on this machine's real dumps.
 *
 * The VBT/OPREGION files come from autopilot/laptop/extra/debugfs/ (metal
 * capture of the Kaby Lake-R 8086:5917 laptop). The test decodes them and
 * prints the panel numbers so the report carries facts, not guesses.
 */
#include "tests/tests.h"
#include "ktest.h"

#include "gpu_intel_vbt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef KTEST_VBT
#define KTEST_VBT "tests/corpus/i915_vbt.bin"
#endif
#ifndef KTEST_OPREGION
#define KTEST_OPREGION "tests/corpus/i915_opregion.bin"
#endif

static const char *VBT_PATH = KTEST_VBT;
static const char *OPREGION_PATH = KTEST_OPREGION;

static k_u8_t *read_file(const char *path, k_size_t *out_size)
{
    FILE *f;
    long n;
    k_u8_t *buf;

    if (out_size != NULL) {
        *out_size = 0u;
    }
    f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    n = ftell(f);
    if (n <= 0) {
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = (k_u8_t *)malloc((size_t)n);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1u, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    if (out_size != NULL) {
        *out_size = (k_size_t)n;
    }
    return buf;
}

static void test_vbt_headers_and_panel(void)
{
    struct gpu_intel_vbt_info info;
    struct gpu_intel_opregion_header op;
    k_u8_t *vbt;
    k_u8_t *opr;
    k_size_t vbt_sz = 0u;
    k_size_t opr_sz = 0u;
    char line[256];
    int rc;

    ktest_begin("gpu-intel-vbt: decode real VBT/OPREGION");

    vbt = read_file(VBT_PATH, &vbt_sz);
    KT_CHECK(vbt != NULL);
    KT_CHECK_INT_EQ((int)vbt_sz, 6144);

    rc = gpu_intel_vbt_parse(vbt, vbt_sz, &info);
    KT_CHECK_INT_EQ(rc, 0);

    /* VBT header facts (from the real dump). */
    KT_CHECK(info.vbt.valid);
    KT_CHECK(strcmp(info.vbt.signature, "$VBT SKYLAKE") == 0);
    KT_CHECK_INT_EQ((int)info.vbt.version, 100);
    KT_CHECK_INT_EQ((int)info.vbt.header_size, 48);
    KT_CHECK_INT_EQ((int)info.vbt.vbt_size, 4441);
    KT_CHECK_INT_EQ((int)info.vbt.bdb_offset, 48);

    /* BDB header facts. */
    KT_CHECK(info.bdb.valid);
    KT_CHECK(strcmp(info.bdb.signature, "BIOS_DATA_BLOCK") == 0);
    KT_CHECK_INT_EQ((int)info.bdb.version, 212);
    KT_CHECK_INT_EQ((int)info.bdb.header_size, 22);
    KT_CHECK_INT_EQ((int)info.bdb.bdb_size, 4392);
    KT_CHECK(info.block_count > 0u);

    /* Panel timing decoded from EDID DTD inside BDB block 42. */
    KT_CHECK(info.panel.valid);
    KT_CHECK_INT_EQ((int)info.panel.hactive, 1920);
    KT_CHECK_INT_EQ((int)info.panel.vactive, 1080);
    KT_CHECK_INT_EQ((int)info.panel.pixel_clock_khz, 148500);
    KT_CHECK_INT_EQ((int)info.panel.hblank, 280);
    KT_CHECK_INT_EQ((int)info.panel.vblank, 45);
    KT_CHECK_INT_EQ((int)info.panel.hsync_offset, 88);
    KT_CHECK_INT_EQ((int)info.panel.hsync_pulse, 45);
    KT_CHECK_INT_EQ((int)info.panel.vsync_offset, 3);
    KT_CHECK_INT_EQ((int)info.panel.vsync_pulse, 6);

    /* Backlight block present (BDB 43). */
    KT_CHECK(info.backlight.present);
    KT_CHECK_INT_EQ((int)info.backlight.entry_size, 6);
    KT_CHECK_INT_EQ((int)info.backlight.pwm_ctl2, (int)0x04240424u); /* regs.txt:9 */

    /* OPREGION header. */
    opr = read_file(OPREGION_PATH, &opr_sz);
    KT_CHECK(opr != NULL);
    KT_CHECK_INT_EQ((int)opr_sz, 8192);
    rc = gpu_intel_opregion_parse(opr, opr_sz, &op);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK(op.valid);
    KT_CHECK(strcmp(op.signature, "IntelGraphicsMem") == 0);

    gpu_intel_vbt_format_summary(&info, &op, line, sizeof(line));
    printf("vbt: panel %ux%u, clock=%u kHz, hsync=%u+%u vblank=%u vsync=%u+%u, bdb=v%u "
           "blocks=%u bl_entry=%u bl_pwm_raw=0x%04x pwm_ctl2=0x%08x opregion=%s ver=%s\n",
           (unsigned)info.panel.hactive, (unsigned)info.panel.vactive,
           (unsigned)info.panel.pixel_clock_khz, (unsigned)info.panel.hsync_offset,
           (unsigned)info.panel.hsync_pulse, (unsigned)info.panel.vblank,
           (unsigned)info.panel.vsync_offset, (unsigned)info.panel.vsync_pulse,
           (unsigned)info.bdb.version, (unsigned)info.block_count,
           (unsigned)info.backlight.entry_size, (unsigned)info.backlight.pwm_freq_hz_raw,
           (unsigned)info.backlight.pwm_ctl2, op.signature, op.version);
    printf("%s\n", line);

    free(opr);
    free(vbt);
}

static void test_vbt_rejects_bad(void)
{
    struct gpu_intel_vbt_info info;
    struct gpu_intel_opregion_header op;
    k_u8_t bad[32];

    ktest_begin("gpu-intel-vbt: rejects bad buffers");

    memset(bad, 0, sizeof(bad));
    KT_CHECK_INT_EQ(gpu_intel_vbt_parse(NULL, 0u, &info), -1);
    KT_CHECK_INT_EQ(gpu_intel_vbt_parse(bad, sizeof(bad), &info), -2); /* too small */
    KT_CHECK_INT_EQ(gpu_intel_opregion_parse(NULL, 0u, &op), -1);
    KT_CHECK_INT_EQ(gpu_intel_opregion_parse(bad, sizeof(bad), &op), -3);
}

void test_gpu_intel_vbt(void)
{
    test_vbt_headers_and_panel();
    test_vbt_rejects_bad();
}
