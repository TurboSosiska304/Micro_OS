/*
 * Micro OS — VBT/OPREGION decoder for Intel panels.
 *
 * VBT/BDB structure reference: i915 intel_vbt_defs.h / intel_bios.c
 * (GPL-2.0, Linux v6.12). EDID DTD layout: VESA EDID 1.4. This is an
 * independent implementation for Micro OS (MIT), validated against the
 * metal dump of this Kaby Lake-R machine (8086:5917, BDB v212).
 */
#include "gpu_intel_vbt.h"

#include "gpu_intel_regs.h"

#include <stdio.h>
#include <string.h>

static k_u16_t rd_le16(const k_u8_t *p)
{
    return (k_u16_t)((k_u16_t)p[0] | ((k_u16_t)p[1] << 8));
}

static k_u32_t rd_le32(const k_u8_t *p)
{
    return (k_u32_t)p[0] | ((k_u32_t)p[1] << 8) | ((k_u32_t)p[2] << 16) | ((k_u32_t)p[3] << 24);
}

static void copy_sig(char *dst, k_size_t dst_sz, const k_u8_t *src, k_size_t n)
{
    k_size_t i;
    k_size_t lim = n;

    if (dst == NULL || dst_sz == 0u) {
        return;
    }
    if (lim >= dst_sz) {
        lim = dst_sz - 1u;
    }
    for (i = 0; i < lim; i++) {
        k_u8_t c = src[i];

        dst[i] = (c >= 0x20u && c <= 0x7Eu) ? (char)c : ' ';
    }
    /* Trim trailing spaces. */
    while (lim > 0u && dst[lim - 1u] == ' ') {
        lim--;
    }
    dst[lim] = '\0';
}

static bool sig_eq(const k_u8_t *buf, k_size_t size, k_u32_t off, const char *sig, k_size_t n)
{
    if ((k_size_t)off + n > size) {
        return false;
    }
    return memcmp(buf + off, sig, n) == 0;
}

int gpu_intel_vbt_parse(const k_u8_t *buf, k_size_t size, struct gpu_intel_vbt_info *out)
{
    k_u32_t bdb_off;
    k_u32_t p;
    k_u32_t end;
    k_u16_t bhdr;
    k_u16_t bsz;

    if (buf == NULL || out == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));

    if (size < 48u) {
        return -2;
    }
    if (!sig_eq(buf, size, 0, "$VBT", 4)) {
        return -3;
    }

    copy_sig(out->vbt.signature, sizeof(out->vbt.signature), buf, 20u);
    out->vbt.version = rd_le16(buf + 20);
    out->vbt.header_size = rd_le16(buf + 22);
    out->vbt.vbt_size = rd_le16(buf + 24);
    out->vbt.checksum = buf[26];
    /* bdb_offset is at +28 (after checksum+reserved), per i915 vbt_header. */
    out->vbt.bdb_offset = rd_le32(buf + 28);
    out->vbt.valid = true;

    bdb_off = out->vbt.bdb_offset;
    if ((k_size_t)bdb_off + 22u > size) {
        return -4;
    }
    if (!sig_eq(buf, size, bdb_off, "BIOS_DATA_BLOCK ", 16)) {
        return -5;
    }

    copy_sig(out->bdb.signature, sizeof(out->bdb.signature), buf + bdb_off, 16u);
    out->bdb.version = rd_le16(buf + bdb_off + 16u);
    bhdr = rd_le16(buf + bdb_off + 18u);
    bsz = rd_le16(buf + bdb_off + 20u);
    out->bdb.header_size = bhdr;
    out->bdb.bdb_size = bsz;
    out->bdb.valid = true;

    if ((k_size_t)bdb_off + (k_size_t)bhdr > size) {
        return -6;
    }
    p = bdb_off + (k_u32_t)bhdr;
    end = bdb_off + (k_u32_t)bsz;
    if ((k_size_t)end > size) {
        end = (k_u32_t)size;
    }

    while (p + 3u <= end && out->block_count < GPU_INTEL_VBT_MAX_BLOCKS) {
        k_u8_t id = buf[p];
        k_u16_t blen = rd_le16(buf + p + 1u);
        struct gpu_intel_bdb_block *blk = &out->blocks[out->block_count];

        blk->id = id;
        blk->size = blen;
        blk->offset = p + 3u;
        out->block_count++;
        if (blen == 0u) {
            break;
        }
        p += 3u + (k_u32_t)blen;
    }

    /* Best-effort decodes; absence is not a parse error. */
    (void)gpu_intel_vbt_decode_panel_dtd(buf, size, out, &out->panel);
    (void)gpu_intel_vbt_decode_backlight(buf, size, out, &out->backlight);
    return 0;
}

const struct gpu_intel_bdb_block *gpu_intel_vbt_find_block(const struct gpu_intel_vbt_info *info,
                                                           k_u8_t id)
{
    k_u32_t i;

    if (info == NULL) {
        return NULL;
    }
    for (i = 0; i < info->block_count; i++) {
        if (info->blocks[i].id == id) {
            return &info->blocks[i];
        }
    }
    return NULL;
}

static bool decode_dtd(const k_u8_t *d, k_size_t size, k_u32_t o, struct gpu_intel_panel_timing *t)
{
    k_u16_t clock10k;

    if (t == NULL || (k_size_t)o + 18u > size) {
        return false;
    }
    clock10k = rd_le16(d + o);
    if (clock10k == 0u) {
        return false;
    }
    t->pixel_clock_khz = (k_u32_t)clock10k * 10u;
    t->hactive = (k_u16_t)((k_u16_t)d[o + 2u] | ((k_u16_t)(d[o + 4u] & 0xF0u) << 4));
    t->hblank = (k_u16_t)((k_u16_t)d[o + 3u] | ((k_u16_t)(d[o + 4u] & 0x0Fu) << 8));
    t->vactive = (k_u16_t)((k_u16_t)d[o + 5u] | ((k_u16_t)(d[o + 7u] & 0xF0u) << 4));
    t->vblank = (k_u16_t)((k_u16_t)d[o + 6u] | ((k_u16_t)(d[o + 7u] & 0x0Fu) << 8));
    t->hsync_offset = (k_u16_t)((k_u16_t)d[o + 8u] | ((k_u16_t)(d[o + 11u] & 0xC0u) << 2));
    t->hsync_pulse = (k_u16_t)((k_u16_t)d[o + 9u] | ((k_u16_t)(d[o + 11u] & 0x30u) << 4));
    t->vsync_offset =
        (k_u16_t)(((k_u16_t)(d[o + 10u] >> 4) & 0x0Fu) | ((k_u16_t)(d[o + 11u] & 0x0Cu) << 2));
    t->vsync_pulse =
        (k_u16_t)((k_u16_t)(d[o + 10u] & 0x0Fu) | ((k_u16_t)(d[o + 11u] & 0x03u) << 4));
    t->valid = (t->hactive != 0u && t->vactive != 0u);
    return t->valid;
}

bool gpu_intel_vbt_decode_panel_dtd(const k_u8_t *buf, k_size_t size,
                                    const struct gpu_intel_vbt_info *info,
                                    struct gpu_intel_panel_timing *out)
{
    const struct gpu_intel_bdb_block *blk;
    k_u32_t off;
    k_u32_t end;
    struct gpu_intel_panel_timing best;
    bool have_best = false;

    if (buf == NULL || info == NULL || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    memset(&best, 0, sizeof(best));

    blk = gpu_intel_vbt_find_block(info, 42u); /* BDB_LVDS_LFP_DATA */
    if (blk == NULL) {
        /* Fallback: scan the whole image for a 1920x1080 DTD. */
        off = 0u;
        end = (k_u32_t)size;
    } else {
        off = blk->offset;
        end = blk->offset + (k_u32_t)blk->size;
        if ((k_size_t)end > size) {
            end = (k_u32_t)size;
        }
    }

    /* Scan for an EDID DTD (18 bytes) that decodes to a plausible panel mode.
     * Prefer 1920x1080 (this machine) but accept the first valid DTD. */
    while (off + 18u <= end) {
        struct gpu_intel_panel_timing t;

        memset(&t, 0, sizeof(t));
        if (decode_dtd(buf, size, off, &t)) {
            if (!have_best) {
                best = t;
                have_best = true;
            }
            if (t.hactive == 1920u && t.vactive == 1080u) {
                *out = t;
                return true;
            }
        }
        off++;
    }

    if (have_best) {
        *out = best;
        return true;
    }
    return false;
}

bool gpu_intel_vbt_decode_backlight(const k_u8_t *buf, k_size_t size,
                                    const struct gpu_intel_vbt_info *info,
                                    struct gpu_intel_backlight *out)
{
    const struct gpu_intel_bdb_block *blk;

    if (buf == NULL || info == NULL || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->pwm_ctl2 = GPU_INTEL_BLC_PWM_PCH_CTL2_REF; /* confirmed by metal regs */

    blk = gpu_intel_vbt_find_block(info, 43u); /* BDB_LVDS_BLC / LFP backlight */
    if (blk == NULL || blk->size < 4u || (k_size_t)blk->offset + (k_size_t)blk->size > size) {
        return false;
    }

    /*
     * BDB block 43 layout varies by BDB version (i915 intel_bios.c lfp_backlight).
     * For BDB >= 191 the first byte is entry_size; following bytes are entries.
     * We expose raw fields and keep semantics as TODO(PRM) because the exact
     * mapping for BDB v212 on this SKU is not PRM-confirmed here.
     */
    out->present = true;
    out->entry_size = buf[blk->offset];
    out->pwm_freq_hz_raw = rd_le16(buf + blk->offset + 1u);    /* TODO(PRM): field name */
    out->min_brightness_raw = rd_le16(buf + blk->offset + 3u); /* TODO(PRM): field name */
    return true;
}

int gpu_intel_opregion_parse(const k_u8_t *buf, k_size_t size,
                             struct gpu_intel_opregion_header *out)
{
    k_size_t i;
    k_size_t n;

    if (buf == NULL || out == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (size < 32u) {
        return -2;
    }
    if (!sig_eq(buf, size, 0, "IntelGraphicsMem", 16)) {
        return -3;
    }

    copy_sig(out->signature, sizeof(out->signature), buf, 16u);
    out->size_kb = buf[16]; /* OpRegion size field (KB units, per i915 opregion) */
    /* Version string sits around offset 0x16.. in ASLE/OPREGION header; keep raw printable. */
    out->version_raw = rd_le32(buf + 20u);
    n = 0u;
    for (i = 22u; i < 32u && n + 1u < sizeof(out->version); i++) {
        k_u8_t c = buf[i];
        if (c == 0u) {
            break;
        }
        if (c >= 0x20u && c <= 0x7Eu) {
            out->version[n++] = (char)c;
        }
    }
    out->version[n] = '\0';
    out->valid = true;
    return 0;
}

void gpu_intel_vbt_format_summary(const struct gpu_intel_vbt_info *info,
                                  const struct gpu_intel_opregion_header *op, char *out,
                                  k_size_t out_size)
{
    const struct gpu_intel_panel_timing *p;

    if (out == NULL || out_size == 0u) {
        return;
    }
    if (info == NULL || !info->vbt.valid) {
        (void)snprintf(out, out_size, "vbt: invalid");
        return;
    }
    p = &info->panel;
    if (p->valid) {
        (void)snprintf(out, out_size,
                       "vbt: panel %ux%u clock=%u kHz hsync=%u+%u vsync=%u+%u "
                       "bdb=v%u bl=%u/0x%04x opregion=%s",
                       (unsigned)p->hactive, (unsigned)p->vactive, (unsigned)p->pixel_clock_khz,
                       (unsigned)p->hsync_offset, (unsigned)p->hsync_pulse,
                       (unsigned)p->vsync_offset, (unsigned)p->vsync_pulse,
                       (unsigned)info->bdb.version, (unsigned)info->backlight.entry_size,
                       (unsigned)info->backlight.pwm_freq_hz_raw,
                       (op != NULL && op->valid) ? op->signature : "none");
    } else {
        (void)snprintf(out, out_size, "vbt: panel unknown bdb=v%u blocks=%u opregion=%s",
                       (unsigned)info->bdb.version, (unsigned)info->block_count,
                       (op != NULL && op->valid) ? op->signature : "none");
    }
}
