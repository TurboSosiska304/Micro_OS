/*
 * Micro OS — the virtual Intel 8265 and the stage 2 loader tests.
 *
 * The device is a small model of the registers the loader touches: CSR, PRPH
 * and the FH DMA door. It accepts ucode, checks that the image arrived whole,
 * counts a CRC32 over the loaded bytes, and posts an ALIVE notification. The
 * model lives only in tests; no production code includes it.
 *
 * Facts from drivers/net/wireless/intel/iwlwifi/pcie/trans.c,
 * pcie/ctxt-info.c, iwl-fh.h and iwl-prph.h (GPL-2.0, Linux v6.12);
 * code written here (MIT).
 */
#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/errno.h"
#include "kernel/log.h"
#include "kernel/port.h"
#include "port_x86_64_wifi.h"
#include "wifi/iwl8265_fw.h"
#include "wifi/iwl8265_loader.h"

/* CSR offsets the loader and the model share. */
#define V_CSR_INT 0x008u
#define V_CSR_INT_MASK 0x00Cu
#define V_CSR_FH_INT_STATUS 0x010u
#define V_CSR_RESET 0x020u
#define V_CSR_GP_CNTRL 0x024u
#define V_CSR_HW_REV 0x028u
#define V_CSR_EEPROM_REG 0x02Cu
#define V_CSR_EEPROM_GP 0x030u
#define V_CSR_OTP_GP_REG 0x034u
#define V_CSR_HW_IF_CONFIG 0x000u

#define V_RESET_SW_RESET 0x00000080u

#define V_CSR_INT_FH_TX (1u << 27)
#define V_CSR_INT_FH_RX (1u << 31)
#define V_CSR_INT_ALIVE (1u << 0)
#define V_CSR_FH_TX_MASK 0x3u
#define V_CSR_GP_MAC_ACCESS_REQ 0x80000000u
#define V_CSR_GP_CLOCK_READY 0x1u
#define V_CSR_GP_INIT_DONE 0x4u

#define V_FH_TCSR_CONFIG(q) (0x1D00u + 0x20u * (q))
#define V_FH_TCSR_BUF_STATUS(q) (0x1D00u + 0x20u * (q) + 0x08u)
#define V_FH_TFDIB_CTRL0(q) (0x1900u + 0x08u * (q))
#define V_FH_TFDIB_CTRL1(q) (0x1904u + 0x08u * (q))
#define V_FH_SRVC_SRAM_ADDR 0x19C8u

#define V_TCSR_DMA_ENABLE 0x80000000u
#define V_TCSR_CIRQ_ENDTFD 0x00100000u

#define V_PRPH_RELEASE_CPU_RESET 0x300Cu
#define V_RELEASE_CPU_RESET_BIT (1u << 24)
#define V_PRPH_FH_UCODE_LOAD_STATUS 0x1AF0u
#define V_PRPH_RFH_Q0_FRBDCB_WIDX_TRG 0x1C80u
#define V_PRPH_RFH_Q0_FRBDCB_RIDX 0xA080C0u

#define V_HBUS_TARG_PRPH_WADDR 0x444u
#define V_HBUS_TARG_PRPH_RADDR 0x448u
#define V_HBUS_TARG_PRPH_WDAT 0x44Cu
#define V_HBUS_TARG_PRPH_RDAT 0x450u

#define V_APMG_PS_CTRL_REG 0x300Cu
#define V_APMG_CLK_CTRL_REG 0x3000u
#define V_APMG_CLK_EN_REG 0x3004u
#define V_APMG_PCIDEV_STT_REG 0x3010u
#define V_APMG_RTC_INT_STT_REG 0x301Cu
#define V_APMG_STT_L1_ACT_DIS 0x00000800u
#define V_APMG_CLK_DMA_RQT 0x00000200u
#define V_APMG_PS_MSK_PWR_SRC 0x03000000u
#define V_APMG_PS_VAL_PWR_SRC_VMAIN 0x00000000u
#define V_APMG_PS_VAL_PWR_SRC_VAUX 0x02000000u

/* The port's CLOCK_READY_MS budget, in microseconds: 50 ms. */
#define V_CLOCK_BUDGET_US (50u * 1000u)

#define V_SRAM_SIZE (256u * 1024u)
#define V_CSR_WORDS 0x800u

struct virtual_8265 {
    k_u32_t csr[V_CSR_WORDS];
    k_u32_t prph_release;
    k_u32_t prph_wfpm_gp2;
    k_u32_t prph_ureg_load;
    k_u32_t prph_fh_load;
    k_u32_t prph_ridx;
    k_u32_t prph_widx;
    k_u32_t prph_waddr;
    k_u32_t prph_raddr;
    k_u32_t apmg_ps;
    k_u32_t apmg_clk_ctrl;
    k_u32_t apmg_clk_en;
    k_u32_t apmg_stt;
    k_u32_t apmg_rtc;
    k_u8_t sram[V_SRAM_SIZE];
    k_u32_t sram_loaded;
    k_u32_t dma_chunks;
    k_u32_t crc;
    bool alive_posted;
    bool suppress_alive;
    /* A card that never grants MAC access: MAC_CLOCK_READY stays low and
     * every NVM word keeps the 0x555555d5 pattern of an unread window. */
    bool mac_access_denied;
    /* The MAC answers its internal (PRPH) window only in D0A. A card whose
     * MAC was never woken with INIT_DONE swallows the address word and the
     * data word lands nowhere - that is what the laptop's 8265 did to the
     * 2.5 driver, and the model refuses the door the same way. */
    bool door_needs_init;
    /* INIT_DONE was accepted: the MAC is in D0A and the door answers. */
    bool init_done;
    /* Door writes refused because the MAC was still in D0U. A correct
     * bring-up leaves this at zero; the count is what the test reads. */
    k_u32_t prph_writes_before_init;
    /* A card that ignores INIT_DONE: the clock never rises. */
    bool ignore_init;
    /* Drop this many APMG PRPH writes: the door answers but the word never
     * lands, so the readback must fail before MAC_ACCESS_REQ. */
    k_u32_t apmg_writes_dropped;
    /* The APMG words in the order a caller wrote them. The 8265 bring-up
     * must leave this empty: cfg/8000.c sets apmg_not_supported. */
    k_u32_t apmg_order[8];
    k_u32_t apmg_order_count;
    k_u64_t now_ms;
    /* A microsecond clock for the waits of the bring-up: every poll of a
     * register costs five of them, so W3's number is not a constant. */
    k_u64_t us_clock;
    /* What the loader programmed before ALIVE: the context descriptor and
     * the RX ring of the 8265. The test reads these back. */
    k_u32_t ctxt_ba_lo;
    k_u32_t ctxt_ba_hi;
    k_u32_t rfh_dma_cfg;
    k_u32_t rfh_gen_cfg;
    k_u32_t rfh_rxq_active;
    /* RX ring pointers the loader programmed. */
    k_u64_t rbd_phys;
    k_u64_t rx_buf_phys;
    k_u8_t *rbd_ptr;
    k_u8_t *rx_ptr;
    k_u64_t last_dma_phys;
    /* Host-command / scan model (W5a virtual slice). */
    k_u32_t hcmd_count;
    k_u8_t last_hcmd[256];
    k_u32_t last_hcmd_len;
    k_u32_t scan_resp_pending;
    k_u32_t scan_resp_index;
    bool suppress_scan;
};

static void v_put_le16(k_u8_t *p, k_u16_t v)
{
    p[0] = (k_u8_t)v;
    p[1] = (k_u8_t)(v >> 8);
}

static void v_put_le32(k_u8_t *p, k_u32_t v)
{
    p[0] = (k_u8_t)v;
    p[1] = (k_u8_t)(v >> 8);
    p[2] = (k_u8_t)(v >> 16);
    p[3] = (k_u8_t)(v >> 24);
}

static k_u32_t v_get_le32(const k_u8_t *p)
{
    return (k_u32_t)p[0] | ((k_u32_t)p[1] << 8) | ((k_u32_t)p[2] << 16) | ((k_u32_t)p[3] << 24);
}

static k_u32_t crc32_step(k_u32_t crc, k_u8_t byte)
{
    k_u32_t c = crc ^ byte;
    k_u32_t i;

    for (i = 0u; i < 8u; i++) {
        c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return c;
}

static k_u32_t crc32_buf(const k_u8_t *data, k_size_t size)
{
    k_u32_t crc = 0xFFFFFFFFu;
    k_size_t i;

    for (i = 0u; i < size; i++) {
        crc = crc32_step(crc, data[i]);
    }
    return ~crc;
}

static void v_reset(struct virtual_8265 *v)
{
    memset(v, 0, sizeof(*v));
    v->csr[V_CSR_HW_REV / 4u] = 0x000024fdu; /* 8265, step A */
    v->csr[V_CSR_HW_IF_CONFIG / 4u] = IWL8265_HW_IF_NIC_READY;
    v->csr[V_CSR_EEPROM_REG / 4u] = 0x00000003u;
    v->csr[V_CSR_EEPROM_GP / 4u] = 0x00000007u;
    v->csr[V_CSR_OTP_GP_REG / 4u] = IWL8265_OTP_GP_DEVICE_SELECT;
    /* The reserved value the metal returned before the source was written:
     * 0x03000000 is not VMAIN, so a test that reads it back without a write
     * cannot pass by accident. The bring-up writes VMAIN over it. */
    v->apmg_ps = V_APMG_PS_MSK_PWR_SRC;
    /* A card out of a reset is in D0U: no clock, no door, no identity. */
    v->door_needs_init = true;
}

/* The signature of a window whose MAC was never woken. */
static void v_answer_garbage(struct virtual_8265 *v)
{
    v->csr[V_CSR_EEPROM_REG / 4u] = 0x555555d5u;
    v->csr[V_CSR_EEPROM_GP / 4u] = 0x555555d5u;
    v->csr[V_CSR_OTP_GP_REG / 4u] = 0x555555d5u;
}

static k_u32_t v_prph_read(struct virtual_8265 *v, k_u32_t off);
static void v_prph_write(struct virtual_8265 *v, k_u32_t off, k_u32_t value);

static k_u32_t v_csr_read(struct virtual_8265 *v, k_u32_t off)
{
    if (off >= V_CSR_WORDS * 4u || (off & 3u) != 0u) {
        return 0u;
    }
    if (off == V_HBUS_TARG_PRPH_RDAT) {
        /* D0U: the door answers nothing, not even the register behind it. */
        if (v->door_needs_init && !v->init_done) {
            return 0u;
        }
        return v_prph_read(v, v->prph_raddr & 0x000FFFFFu);
    }
    return v->csr[off / 4u];
}

static void v_post_alive(struct virtual_8265 *v)
{
    k_u8_t *pkt;
    k_u32_t len = 64u;
    k_u32_t rbd_lo;
    k_u32_t rbd_hi;

    if (v->alive_posted || v->suppress_alive || v->rbd_ptr == NULL) {
        return;
    }

    rbd_lo = v_get_le32(v->rbd_ptr);
    rbd_hi = v_get_le32(v->rbd_ptr + 4u);
    v->rx_buf_phys = ((k_u64_t)(rbd_hi & 0xFFFu) << 40) | ((k_u64_t)(rbd_lo & ~1u) << 8);
    v->rx_ptr = (k_u8_t *)(uintptr_t)v->rx_buf_phys;
    if (v->rx_ptr == NULL) {
        return;
    }

    pkt = v->rx_ptr;
    memset(pkt, 0, len);
    v_put_le32(pkt, len);
    v_put_le16(pkt + 4u, 1u);      /* ALIVE cmd */
    v_put_le16(pkt + 8u, 0xCAFEu); /* status */
    v_put_le16(pkt + 10u, 0u);
    v_put_le32(pkt + 12u, 1u); /* lmac major */
    v_put_le32(pkt + 16u, 0u); /* lmac minor */
    v_put_le32(pkt + 36u, 0x12340000u);
    v_put_le32(pkt + 44u, 1u); /* umac major */
    v_put_le32(pkt + 48u, 0u); /* umac minor */

    /* RBD: valid bit set, points to rx buffer. */
    v_put_le32(v->rbd_ptr, (k_u32_t)(v->rx_buf_phys >> 8) | 1u);
    v_put_le32(v->rbd_ptr + 4u, (k_u32_t)(v->rx_buf_phys >> 40));
    v->prph_ridx = 1u;
    v->csr[V_CSR_INT / 4u] |= V_CSR_INT_ALIVE | V_CSR_INT_FH_RX;
    v->alive_posted = true;
}

static void v_post_rx_packet(struct virtual_8265 *v, k_u16_t cmd, const void *payload,
                             k_u32_t payload_len)
{
    k_u32_t len = 12u + payload_len;
    k_u8_t *pkt;
    k_u32_t slot;
    k_u32_t rbd_lo;
    k_u32_t rbd_hi;
    k_u64_t rx_phys;

    if (v->rbd_ptr == NULL) {
        return;
    }
    if (len > 0x20000u) {
        return;
    }
    slot = v->prph_ridx & 255u;
    rbd_lo = v_get_le32(v->rbd_ptr + slot * 8u);
    rbd_hi = v_get_le32(v->rbd_ptr + slot * 8u + 4u);
    rx_phys = ((k_u64_t)(rbd_hi & 0xFFFu) << 40) | ((k_u64_t)(rbd_lo & ~1u) << 8);
    if (rx_phys == 0u) {
        rx_phys = v->rx_buf_phys;
    }
    if (rx_phys == 0u) {
        return;
    }
    v->rx_buf_phys = rx_phys;
    v->rx_ptr = (k_u8_t *)(uintptr_t)rx_phys;
    pkt = v->rx_ptr;
    memset(pkt, 0, len);
    v_put_le32(pkt, len);
    v_put_le16(pkt + 4u, cmd);
    v_put_le16(pkt + 6u, 0u);
    v_put_le32(pkt + 8u, payload_len);
    if (payload_len > 0u && payload != NULL) {
        memcpy(pkt + 12u, payload, payload_len);
    }
    v_put_le32(v->rbd_ptr + slot * 8u, (k_u32_t)(rx_phys >> 8) | 1u);
    v_put_le32(v->rbd_ptr + slot * 8u + 4u, (k_u32_t)(rx_phys >> 40));
    v->prph_ridx = (v->prph_ridx + 1u) & 0xFFu;
    v->csr[V_CSR_INT / 4u] |= V_CSR_INT_FH_RX;
}

static void v_post_scan_result(struct virtual_8265 *v, const char *ssid, const k_u8_t bssid[6],
                               k_i8_t rssi, k_u8_t channel)
{
    struct wifi_iwl8265_scan_result_wire wire;

    memset(&wire, 0, sizeof(wire));
    wire.ssid_len = (k_u8_t)strlen(ssid);
    if (wire.ssid_len > WIFI_IWL8265_SCAN_SSID_MAX) {
        wire.ssid_len = WIFI_IWL8265_SCAN_SSID_MAX;
    }
    memcpy(wire.ssid, ssid, wire.ssid_len);
    memcpy(wire.bssid, bssid, 6u);
    wire.rssi = rssi;
    wire.channel = channel;
    v_post_rx_packet(v, (k_u16_t)WIFI_IWL8265_CMD_SCAN_RESULT, &wire, (k_u32_t)sizeof(wire));
}

static void v_post_next_scan_resp(struct virtual_8265 *v)
{
    static const k_u8_t bssid_a[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
    static const k_u8_t bssid_b[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
    static const k_u8_t bssid_c[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x03};

    if (v->scan_resp_pending == 0u) {
        return;
    }

    /* Post in non-RSSI order so the driver sort is exercised. */
    switch (v->scan_resp_index) {
    case 0u:
        v_post_scan_result(v, "NetA", bssid_a, (k_i8_t)-40, 1u);
        break;
    case 1u:
        v_post_scan_result(v, "NetB", bssid_b, (k_i8_t)-70, 6u);
        break;
    case 2u:
        v_post_scan_result(v, "NetC", bssid_c, (k_i8_t)-55, 11u);
        break;
    case 3u: {
        struct wifi_iwl8265_scan_resp_hdr hdr;
        memset(&hdr, 0, sizeof(hdr));
        hdr.hdr.cmd = (k_u8_t)WIFI_IWL8265_CMD_SCAN_COMPLETE;
        hdr.hdr.group_id = (k_u8_t)WIFI_IWL8265_HCMD_GROUP_LONG;
        hdr.hdr.sequence = 1u;
        hdr.hdr.length = (k_u32_t)(sizeof(hdr) - sizeof(hdr.hdr));
        hdr.count = 3u;
        v_post_rx_packet(v, (k_u16_t)WIFI_IWL8265_CMD_SCAN_COMPLETE, &hdr, (k_u32_t)sizeof(hdr));
        v->scan_resp_pending = 0u;
        v->scan_resp_index = 0u;
        return;
    }
    default:
        v->scan_resp_pending = 0u;
        return;
    }
    v->scan_resp_index++;
    v->scan_resp_pending--;
}

static void v_handle_hcmd(struct virtual_8265 *v, const k_u8_t *cmd, k_u32_t len)
{
    const struct wifi_iwl8265_hcmd_hdr *hdr;

    if (cmd == NULL || len < sizeof(*hdr)) {
        return;
    }
    hdr = (const struct wifi_iwl8265_hcmd_hdr *)cmd;
    if (len > sizeof(v->last_hcmd)) {
        len = sizeof(v->last_hcmd);
    }
    memcpy(v->last_hcmd, cmd, len);
    v->last_hcmd_len = len;
    v->hcmd_count++;

    if (hdr->cmd == (k_u8_t)WIFI_IWL8265_CMD_SCAN_REQ) {
        if (v->suppress_scan) {
            v->scan_resp_pending = 0u;
            v->scan_resp_index = 0u;
            return;
        }
        /* 3 results + 1 complete, posted one per WIDX advance. */
        v->scan_resp_pending = 4u;
        v->scan_resp_index = 0u;
        v_post_next_scan_resp(v);
    }
}

static void v_csr_write(struct virtual_8265 *v, k_u32_t off, k_u32_t value)
{
    if (off >= V_CSR_WORDS * 4u || (off & 3u) != 0u) {
        return;
    }

    /* Write-1-to-clear for INT and FH_INT_STATUS. */
    if (off == V_CSR_INT) {
        v->csr[off / 4u] &= ~value;
        return;
    }
    if (off == V_CSR_FH_INT_STATUS) {
        v->csr[off / 4u] &= ~value;
        return;
    }

    /* The HBUS door is inside the MAC's clock domain: a card in D0U takes
     * the address word and loses the data word, so the register behind the
     * door keeps its old value and the readback says so. */
    if (v->door_needs_init && !v->init_done) {
        if (off == V_HBUS_TARG_PRPH_WADDR) {
            v->prph_writes_before_init++;
            return;
        }
        if (off == V_HBUS_TARG_PRPH_WDAT || off == V_HBUS_TARG_PRPH_RADDR) {
            return;
        }
    }

    v->csr[off / 4u] = value;

    if (off == V_HBUS_TARG_PRPH_WADDR || off == V_HBUS_TARG_PRPH_RADDR) {
        v->prph_waddr = value & 0x000FFFFFu;
        v->prph_raddr = value & 0x000FFFFFu;
    }
    if (off == V_HBUS_TARG_PRPH_WDAT) {
        v_prph_write(v, v->prph_waddr & 0x000FFFFFu, value);
    }

    if (off == 0x040u) {
        v->ctxt_ba_lo = value;
    }
    if (off == 0x044u) {
        /* CTXT_INFO_BA high half: image and context are in place. */
        v->ctxt_ba_hi = value;
        if (v->sram_loaded > 0u) {
            v_post_alive(v);
        }
    }

    /* CSR_RESET drops the clock while SW_RESET is held and clears the
     * access request. Clearing SW_RESET does not bring the clock back by
     * itself: the MAC access request (bit 31) must be written again. */
    if (off == V_CSR_RESET) {
        if ((value & V_RESET_SW_RESET) != 0u) {
            v->csr[V_CSR_GP_CNTRL / 4u] &= ~(V_CSR_GP_CLOCK_READY | V_CSR_GP_MAC_ACCESS_REQ);
        }
    }

    /* INIT_DONE is the move from D0U to D0A of iwl_finish_nic_init(). The
     * 8000 family raises CLOCK_READY when INIT_DONE is set and the MAC
     * access request (bit 31) is written, but the metal (8086:24fd, Lenovo)
     * does not reflect bit 31 on readback. The mock keeps the trigger but
     * clears REQ from the readable word, so a wait that wrongly requires
     * REQ fails here the same way it fails on the laptop. */
    if (off == V_CSR_GP_CNTRL) {
        if ((value & V_CSR_GP_INIT_DONE) != 0u) {
            v->init_done = !v->ignore_init && !v->mac_access_denied;
        } else {
            v->init_done = false;
        }
        if (v->init_done && (value & V_CSR_GP_MAC_ACCESS_REQ) != 0u) {
            v->csr[off / 4u] |= V_CSR_GP_CLOCK_READY;
        } else {
            v->csr[off / 4u] &= ~V_CSR_GP_CLOCK_READY;
        }
        v->csr[off / 4u] &= ~V_CSR_GP_MAC_ACCESS_REQ;
    }

    /* FH DMA on queue 9. */
    if (off == V_FH_TCSR_CONFIG(9u) && (value & V_TCSR_DMA_ENABLE) != 0u &&
        (value & V_TCSR_CIRQ_ENDTFD) != 0u) {
        k_u32_t ctrl0 = v_csr_read(v, V_FH_TFDIB_CTRL0(9u));
        k_u32_t ctrl1 = v_csr_read(v, V_FH_TFDIB_CTRL1(9u));
        k_u64_t src_phys = ((k_u64_t)(ctrl1 & 0xFu) << 28) | (k_u64_t)ctrl0;
        k_u32_t len = ctrl1 & 0xFFFFFu;
        k_u32_t dst = v_csr_read(v, V_FH_SRVC_SRAM_ADDR);
        const k_u8_t *src;

        if (v->last_dma_phys != 0u && (k_u32_t)v->last_dma_phys == ctrl0) {
            src_phys = v->last_dma_phys;
        }
        src = (const k_u8_t *)(uintptr_t)src_phys;

        if (v->alive_posted) {
            /* Host command after ALIVE: deliver to the W5a scan model. */
            v_handle_hcmd(v, src, len);
        } else {
            k_u32_t mapped = dst & (V_SRAM_SIZE - 1u);

            if (len > 0u && (k_size_t)mapped + len <= V_SRAM_SIZE) {
                memcpy(v->sram + mapped, src, len);
                v->sram_loaded += len;
                v->crc = crc32_buf(v->sram, v->sram_loaded);
                v->dma_chunks++;
            }
        }
        v->csr[V_CSR_INT / 4u] |= V_CSR_INT_FH_TX;
        v->csr[V_CSR_FH_INT_STATUS / 4u] |= V_CSR_FH_TX_MASK;
        v->csr[off / 4u] = 0u;
    }
}

static k_u32_t v_prph_read(struct virtual_8265 *v, k_u32_t off)
{
    switch (off) {
    case V_PRPH_RELEASE_CPU_RESET: /* same address as APMG_PS_CTRL_REG (0x300C) */
        return v->apmg_ps;
    case V_APMG_CLK_CTRL_REG:
        return v->apmg_clk_ctrl;
    case V_APMG_CLK_EN_REG:
        return v->apmg_clk_en;
    case V_APMG_PCIDEV_STT_REG:
        return v->apmg_stt;
    case V_APMG_RTC_INT_STT_REG:
        return v->apmg_rtc;
    case V_PRPH_FH_UCODE_LOAD_STATUS:
        return v->prph_fh_load;
    case V_PRPH_RFH_Q0_FRBDCB_RIDX:
        return v->prph_ridx;
    case V_PRPH_RFH_Q0_FRBDCB_WIDX_TRG:
        return v->prph_widx;
    default:
        return 0u;
    }
}

static bool v_apmg_drop_write(struct virtual_8265 *v)
{
    if (v->apmg_writes_dropped == 0u) {
        return false;
    }
    v->apmg_writes_dropped--;
    return true;
}

static void v_prph_write(struct virtual_8265 *v, k_u32_t off, k_u32_t value)
{
    if (off == V_APMG_CLK_EN_REG || off == V_APMG_CLK_CTRL_REG || off == V_APMG_PCIDEV_STT_REG ||
        off == V_APMG_RTC_INT_STT_REG || off == V_APMG_PS_CTRL_REG) {
        if (v->apmg_order_count < 8u) {
            v->apmg_order[v->apmg_order_count++] = off;
        }
    }
    switch (off) {
    case V_PRPH_RELEASE_CPU_RESET: /* same address as APMG_PS_CTRL_REG (0x300C) */
        if (v_apmg_drop_write(v)) {
            break;
        }
        /* A plain read/write register for the tests that still exercise the
         * door directly; the 8265 bring-up never reaches this case. */
        v->apmg_ps = value;
        v->prph_release = value;
        break;
    case V_APMG_CLK_CTRL_REG:
        if (v_apmg_drop_write(v)) {
            break;
        }
        v->apmg_clk_ctrl = value;
        break;
    case V_APMG_CLK_EN_REG:
        if (v_apmg_drop_write(v)) {
            break;
        }
        v->apmg_clk_en = value;
        break;
    case V_APMG_PCIDEV_STT_REG:
        if (v_apmg_drop_write(v)) {
            break;
        }
        v->apmg_stt = value;
        break;
    case V_APMG_RTC_INT_STT_REG:
        if (v_apmg_drop_write(v)) {
            break;
        }
        v->apmg_rtc = value;
        break;
    case V_PRPH_FH_UCODE_LOAD_STATUS:
        v->prph_fh_load = value;
        break;
    case V_PRPH_RFH_Q0_FRBDCB_WIDX_TRG:
        v->prph_widx = value;
        if (v->scan_resp_pending > 0u && v->prph_widx == v->prph_ridx) {
            v_post_next_scan_resp(v);
        }
        break;
    case V_PRPH_RFH_Q0_FRBDCB_RIDX:
        v->prph_ridx = value;
        break;
    case 0xA08000u:
        v->rbd_phys = (v->rbd_phys & 0xFFFFFFFF00000000ull) | value;
        v->rbd_ptr = (k_u8_t *)(uintptr_t)v->rbd_phys;
        break;
    case 0xA08004u:
        v->rbd_phys = (v->rbd_phys & 0xFFFFFFFFull) | ((k_u64_t)value << 32);
        v->rbd_ptr = (k_u8_t *)(uintptr_t)v->rbd_phys;
        break;
    case 0xA08200u:
        /* status phys low - ignore */
        break;
    case 0xA08204u:
        break;
    case 0xA09820u: /* RFH_RXF_DMA_CFG: the RX ring is armed */
        v->rfh_dma_cfg = value;
        break;
    case 0xA09800u: /* RFH_GEN_CFG */
        v->rfh_gen_cfg = value;
        break;
    case 0xA0980Cu: /* RFH_RXF_RXQ_ACTIVE: the queue is live */
        v->rfh_rxq_active = value;
        break;
    case 0xA08100u:
        break;
    case 0xA08104u:
        break;
    default:
        break;
    }
}

/* --- ops adapter ---------------------------------------------------------- */

static k_u32_t op_read(void *ctx, k_u32_t off)
{
    return v_csr_read((struct virtual_8265 *)ctx, off);
}

static void op_write(void *ctx, k_u32_t off, k_u32_t value)
{
    v_csr_write((struct virtual_8265 *)ctx, off, value);
}

static void op_write64(void *ctx, k_u32_t off, k_u64_t value)
{
    v_csr_write((struct virtual_8265 *)ctx, off, (k_u32_t)value);
    v_csr_write((struct virtual_8265 *)ctx, off + 4u, (k_u32_t)(value >> 32));
}

static k_u32_t op_read_prph(void *ctx, k_u32_t off)
{
    return v_prph_read((struct virtual_8265 *)ctx, off);
}

static void op_write_prph(void *ctx, k_u32_t off, k_u32_t value)
{
    v_prph_write((struct virtual_8265 *)ctx, off, value);
}

static k_u64_t op_dma_phys(void *ctx, const void *buffer)
{
    struct virtual_8265 *v = (struct virtual_8265 *)ctx;

    v->last_dma_phys = (k_u64_t)(uintptr_t)buffer;
    return v->last_dma_phys;
}

static k_u64_t op_now_ms(void *ctx)
{
    struct virtual_8265 *v = (struct virtual_8265 *)ctx;
    return v->now_ms++;
}

static void v_ops(struct virtual_8265 *v, struct wifi_iwl8265_load_ops *ops)
{
    memset(ops, 0, sizeof(*ops));
    ops->context = v;
    ops->read = op_read;
    ops->write = op_write;
    ops->write64 = op_write64;
    ops->read_prph = op_read_prph;
    ops->write_prph = op_write_prph;
    ops->dma_phys = op_dma_phys;
    ops->now_ms = op_now_ms;
}

/* --- firmware builders ---------------------------------------------------- */

#define FW_BUF_SIZE 4096
static k_u8_t g_fw_buf[FW_BUF_SIZE] __attribute__((aligned(4096)));

static void fw_put32(k_u8_t *p, k_u32_t v)
{
    v_put_le32(p, v);
}

static k_size_t fw_header(k_u8_t *b, k_u32_t api, k_u32_t build, const char *human)
{
    k_size_t i = 0;
    fw_put32(b, 0u);
    fw_put32(b + 4u, 0x0a4c5749u);
    while (human[i] != '\0' && i < 63u) {
        b[8u + i] = (k_u8_t)human[i];
        i++;
    }
    memset(b + 8u + i, 0, 64u - i);
    fw_put32(b + 72u, (9u << 24) | (7u << 16) | (api << 8) | 3u);
    fw_put32(b + 76u, build);
    memset(b + 80u, 0, 8u);
    return 88u;
}

static k_size_t fw_tlv(k_u8_t *b, k_size_t pos, k_u32_t type, const k_u8_t *payload, k_u32_t len)
{
    k_size_t padded = ((k_size_t)len + 3u) & ~(k_size_t)3u;
    fw_put32(b + pos, type);
    fw_put32(b + pos + 4u, len);
    if (len > 0u && payload != NULL) {
        memcpy(b + pos + 8u, payload, len);
    }
    if (padded > len) {
        memset(b + pos + 8u + len, 0, padded - len);
    }
    return pos + 8u + padded;
}

static k_size_t fw_record(k_u8_t *p, k_u32_t offset, const k_u8_t *data, k_size_t n)
{
    fw_put32(p, offset);
    fw_put32(p + 4u, (k_u32_t)n + 4u);
    if (n > 0u) {
        memcpy(p + 8u, data, n);
    }
    return 8u + n;
}

static k_size_t make_runtime_fw(k_u8_t *b, k_u32_t api)
{
    static const k_u8_t code[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    k_u8_t sec[32];
    k_size_t n = 0u;
    k_size_t pos;

    n += fw_record(sec + n, 0x800000u, code, sizeof(code));
    pos = fw_header(b, api, 0x1234u, "iwlwifi-8265-36.ucode");
    pos = fw_tlv(b, pos, WIFI_IWL8265_FW_TLV_SEC_RT, sec, (k_u32_t)n);
    return pos;
}

/* --- state machine -------------------------------------------------------- */

enum iwl8265_sm_state {
    IWL_SM_DOWN = 0,
    IWL_SM_POWER_UP,
    IWL_SM_FW_LOADING,
    IWL_SM_ALIVE,
    IWL_SM_READY,
    IWL_SM_FAILED,
    IWL_SM_SKIP,
};

static const char *sm_name(enum iwl8265_sm_state state)
{
    switch (state) {
    case IWL_SM_DOWN:
        return "DOWN";
    case IWL_SM_POWER_UP:
        return "POWER_UP";
    case IWL_SM_FW_LOADING:
        return "FW_LOADING";
    case IWL_SM_ALIVE:
        return "ALIVE";
    case IWL_SM_READY:
        return "READY";
    case IWL_SM_FAILED:
        return "FAILED";
    case IWL_SM_SKIP:
        return "SKIP";
    default:
        return "UNKNOWN";
    }
}

struct iwl8265_sm {
    enum iwl8265_sm_state state;
    char reason[128];
    k_u32_t transitions;
};

static void sm_set(struct iwl8265_sm *sm, enum iwl8265_sm_state state, const char *reason)
{
    k_size_t i = 0u;

    sm->state = state;
    sm->transitions++;
    sm->reason[0] = '\0';
    if (reason != NULL) {
        while (i + 1u < sizeof(sm->reason) && reason[i] != '\0') {
            sm->reason[i] = reason[i];
            i++;
        }
        sm->reason[i] = '\0';
    }
    klog(K_LOG_LEVEL_INFO, "wifi: state %s%s%s", sm_name(state), reason ? ": " : "",
         reason ? reason : "");
}

/* The bring-up runs on the same injectable MMIO the port uses, so the test
 * cannot pass by modelling a different sequence from the driver. */
static k_u32_t v_wait_read(k_u32_t off, void *opaque)
{
    struct virtual_8265 *v = (struct virtual_8265 *)opaque;

    v->us_clock += 5u;
    return v_csr_read(v, off);
}

static void v_wait_write(k_u32_t off, k_u32_t value, void *opaque)
{
    v_csr_write((struct virtual_8265 *)opaque, off, value);
}

static k_u64_t v_wait_ticks(void *opaque)
{
    return op_now_ms(opaque);
}

static k_u64_t v_wait_us(void *opaque)
{
    return ((struct virtual_8265 *)opaque)->us_clock;
}

static int sm_bringup(struct iwl8265_sm *sm, struct virtual_8265 *v, struct wifi_8265_bringup *out)
{
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, v, v_wait_us};
    int rc = wifi_8265_bringup(&io, out);

    if (rc != KERR_NONE) {
        sm_set(sm, IWL_SM_FAILED, out->reason);
    }
    return rc;
}

static int sm_start(struct iwl8265_sm *sm, struct virtual_8265 *v,
                    const struct wifi_iwl8265_load_ops *ops, const k_u8_t *fw, k_size_t fw_size)
{
    struct wifi_iwl8265_fw parsed;
    struct wifi_iwl8265_alive alive;
    struct wifi_8265_bringup brought;
    enum wifi_iwl8265_fw_result rc;
    int load_rc;

    /* No firmware is parsed until the card has answered bring-up. */
    if (sm_bringup(sm, v, &brought) != KERR_NONE) {
        return -1;
    }

    /* attach -> power up -> fw loading -> alive -> ready */
    sm_set(sm, IWL_SM_POWER_UP, "device attached and powered");
    sm_set(sm, IWL_SM_FW_LOADING, "loading ucode");

    rc = wifi_iwl8265_fw_parse(fw, fw_size, &parsed);
    if (rc != WIFI_IWL8265_FW_OK) {
        sm_set(sm, IWL_SM_FAILED, "firmware parse failed");
        return -1;
    }

    load_rc = wifi_iwl8265_load(&parsed, ops, &alive);
    if (load_rc != 0) {
        sm_set(sm, IWL_SM_FAILED, v->suppress_alive ? "ALIVE timeout" : "load failed");
        return -1;
    }

    sm_set(sm, IWL_SM_ALIVE, "alive notification received");
    sm_set(sm, IWL_SM_READY, "transport ready");
    return 0;
}

/* --- tests ---------------------------------------------------------------- */

static void test_virtual_whole_path(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    k_size_t fw_size;
    int rc;

    ktest_begin("wifi: virtual 8265 runs the whole start path to READY");

    v_reset(&v);
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));
    sm.state = IWL_SM_DOWN;

    fw_size = make_runtime_fw(g_fw_buf, 36u);
    rc = sm_start(&sm, &v, &ops, g_fw_buf, fw_size);

    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(sm.state, IWL_SM_READY);
    KT_CHECK_STR_EQ(sm_name(sm.state), "READY");
    KT_CHECK(v.dma_chunks > 0u);
    KT_CHECK(v.sram_loaded > 0u);
    KT_CHECK(v.alive_posted);
    KT_CHECK(v.crc != 0u);
    KT_CHECK(sm.transitions >= 4u);
}

static void test_virtual_bad_tlv(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    k_size_t fw_size;

    ktest_begin("wifi: virtual 8265 rejects a corrupted TLV");

    v_reset(&v);
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));

    fw_size = make_runtime_fw(g_fw_buf, 36u);
    /* Corrupt TLV length to overflow the file. */
    fw_put32(g_fw_buf + 88u + 4u, 0xFFFFFFF0u);

    KT_CHECK_INT_EQ(sm_start(&sm, &v, &ops, g_fw_buf, fw_size), -1);
    KT_CHECK_INT_EQ(sm.state, IWL_SM_FAILED);
}

static void test_virtual_short_firmware(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    k_size_t fw_size;

    ktest_begin("wifi: virtual 8265 rejects a truncated firmware");

    v_reset(&v);
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));

    fw_size = make_runtime_fw(g_fw_buf, 36u);
    /* Truncate: claim full size but give less. */
    KT_CHECK_INT_EQ(sm_start(&sm, &v, &ops, g_fw_buf, 40u), -1);
    KT_CHECK_INT_EQ(sm.state, IWL_SM_FAILED);
    (void)fw_size;
}

static void test_virtual_no_alive_timeout(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    k_size_t fw_size;
    int rc;

    ktest_begin("wifi: missing ALIVE ends by timeout and becomes degraded, not hung");

    v_reset(&v);
    v.suppress_alive = true;
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));

    fw_size = make_runtime_fw(g_fw_buf, 36u);
    rc = sm_start(&sm, &v, &ops, g_fw_buf, fw_size);

    KT_CHECK_INT_EQ(rc, -1);
    KT_CHECK_INT_EQ(sm.state, IWL_SM_FAILED);
    KT_CHECK(!v.alive_posted);
    /* The loader must have returned by its own timeout bound. */
    KT_CHECK(v.now_ms > 0u);
    KT_CHECK(v.sram_loaded > 0u);
}

static void test_virtual_mac_access_denied(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    struct wifi_8265_bringup brought;
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};
    k_size_t fw_size;

    ktest_begin("wifi: a card that never wakes fails at D0A, before its NVM is read");

    v_reset(&v);
    v.mac_access_denied = true;
    v_answer_garbage(&v);
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));

    KT_CHECK_INT_EQ(wifi_8265_bringup(&io, &brought), KERR_IO);
    KT_CHECK_STR_EQ(brought.reason,
                    "2/5 D0A clock: GP_CNTRL 0x024 read 0x00000004, expected CLOCK_READY "
                    "0x00000001 (MAC in D0U: BIOS/rfkill/ME)");
    KT_CHECK((brought.steps & WIFI_8265_STEP_APM) == 0u);
    KT_CHECK((brought.steps & WIFI_8265_STEP_EEPROM) == 0u);
    KT_CHECK_INT_EQ(brought.eeprom, 0u);
    /* The door was never asked: a card in D0U has no internal window. */
    KT_CHECK_INT_EQ(v.prph_writes_before_init, 0u);

    fw_size = make_runtime_fw(g_fw_buf, 36u);
    KT_CHECK_INT_EQ(sm_start(&sm, &v, &ops, g_fw_buf, fw_size), -1);
    KT_CHECK_INT_EQ(sm.state, IWL_SM_FAILED);
    KT_CHECK_STR_EQ(sm.reason,
                    "2/5 D0A clock: GP_CNTRL 0x024 read 0x00000004, expected CLOCK_READY "
                    "0x00000001 (MAC in D0U: BIOS/rfkill/ME)");
    /* No firmware was parsed or DMA'd into a card we do not own. */
    KT_CHECK_INT_EQ(v.dma_chunks, 0u);
    KT_CHECK_INT_EQ(v.sram_loaded, 0u);
    (void)fw_size;
}

static void test_virtual_eeprom_garbage_after_access(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    struct wifi_8265_bringup brought;
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};
    k_size_t fw_size;
    int rc;

    ktest_begin("wifi: floating EEPROM/OTP does not block firmware load (NVM after ALIVE)");

    v_reset(&v);
    v_answer_garbage(&v);
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));

    /* HW_REV/HW_IF_CONFIG are sane; EEPROM/OTP float (0x555555d5) on 8265
     * before firmware ALIVE. Bring-up must succeed and record the fact. */
    KT_CHECK_INT_EQ(wifi_8265_bringup(&io, &brought), KERR_NONE);
    KT_CHECK((brought.steps & WIFI_8265_STEP_APM) != 0u);
    KT_CHECK((brought.steps & WIFI_8265_STEP_RESET) != 0u);
    KT_CHECK((brought.steps & WIFI_8265_STEP_READY) != 0u);
    KT_CHECK((brought.steps & WIFI_8265_STEP_EEPROM) != 0u);
    KT_CHECK_INT_EQ(brought.hw_rev, 0x000024fdu);
    KT_CHECK(iwl8265_garbage_word(brought.eeprom));

    /* Firmware load must not be gated on EEPROM status words. */
    fw_size = make_runtime_fw(g_fw_buf, 36u);
    rc = sm_start(&sm, &v, &ops, g_fw_buf, fw_size);
    KT_CHECK_INT_EQ(rc, 0);
    KT_CHECK_INT_EQ(sm.state, IWL_SM_READY);
    KT_CHECK(v.alive_posted);
    KT_CHECK(v.dma_chunks > 0u);
}

/*
 * The model reproduces the metal: a card in D0U loses the HBUS door. The four
 * bytes of the model are fired directly here, without the driver, so the test
 * fails if the model ever stops refusing a door it should refuse.
 */
static void test_prph_write(const struct iwl8265_wait_io *io, k_u32_t offset, k_u32_t value)
{
    io->write(IWL8265_HBUS_TARG_PRPH_WADDR,
              (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG, io->opaque);
    io->write(IWL8265_HBUS_TARG_PRPH_WDAT, value, io->opaque);
}

static k_u32_t test_prph_read(const struct iwl8265_wait_io *io, k_u32_t offset)
{
    io->write(IWL8265_HBUS_TARG_PRPH_RADDR,
              (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG, io->opaque);
    return io->read(IWL8265_HBUS_TARG_PRPH_RDAT, io->opaque);
}

static void test_virtual_door_ignores_d0u(void)
{
    static struct virtual_8265 v;
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};
    k_u32_t back;

    ktest_begin("wifi: the virtual 8265 refuses the PRPH door while the MAC is in D0U");

    v_reset(&v);
    test_prph_write(&io, V_APMG_PS_CTRL_REG, V_APMG_PS_VAL_PWR_SRC_VMAIN);
    back = test_prph_read(&io, V_APMG_PS_CTRL_REG);
    KT_CHECK_INT_EQ(back, 0u);
    KT_CHECK_INT_EQ(v.prph_writes_before_init, 1u);
    KT_CHECK(!v.init_done);

    /* INIT_DONE opens the door; the same write now lands and reads back. */
    v.csr[V_CSR_GP_CNTRL / 4u] |= V_CSR_GP_INIT_DONE;
    v.init_done = true;
    test_prph_write(&io, V_APMG_PS_CTRL_REG, V_APMG_PS_VAL_PWR_SRC_VAUX);
    back = test_prph_read(&io, V_APMG_PS_CTRL_REG);
    KT_CHECK_INT_EQ(back & V_APMG_PS_MSK_PWR_SRC, V_APMG_PS_VAL_PWR_SRC_VAUX);
    KT_CHECK_INT_EQ(v.prph_writes_before_init, 1u);
}

static void test_virtual_bringup_ok(void)
{
    static struct virtual_8265 v;
    struct wifi_8265_bringup brought;
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};

    ktest_begin("wifi: bring-up moves the MAC to D0A before the first PRPH word");

    v_reset(&v);
    KT_CHECK_INT_EQ(wifi_8265_bringup(&io, &brought), KERR_NONE);
    KT_CHECK_INT_EQ(brought.steps, WIFI_8265_STEP_APM | WIFI_8265_STEP_RESET |
                                       WIFI_8265_STEP_READY | WIFI_8265_STEP_EEPROM);
    KT_CHECK_INT_EQ(brought.hw_rev, 0x000024fdu);
    /* The number that closes W2: no door write was ever fired at a card in
     * D0U, and the MAC is in D0A by the time the reset runs. */
    KT_CHECK_INT_EQ(v.prph_writes_before_init, 0u);
    KT_CHECK(v.init_done);
    /* The wake bit is cleared only after the card's words were read, and the
     * release keeps INIT_DONE - the card stays in D0A. */
    KT_CHECK((brought.gp_cntrl & V_CSR_GP_MAC_ACCESS_REQ) == 0u);
    KT_CHECK((brought.gp_cntrl & V_CSR_GP_INIT_DONE) != 0u);
    /* W3's numbers: both clock waits are timed in microseconds, and the
     * model spends five of them on every poll. */
    KT_CHECK(brought.clock_us > 0u);
    KT_CHECK(brought.clock_us <= V_CLOCK_BUDGET_US);
    KT_CHECK(brought.access_us > 0u);
    KT_CHECK(brought.access_us <= V_CLOCK_BUDGET_US);
}

static void test_virtual_mac_stays_in_d0u(void)
{
    static struct virtual_8265 v;
    struct wifi_8265_bringup brought;
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};

    ktest_begin("wifi: a card that ignores INIT_DONE stops at D0U with the reason");

    v_reset(&v);
    v.ignore_init = true;
    v_answer_garbage(&v);
    KT_CHECK_INT_EQ(wifi_8265_bringup(&io, &brought), KERR_IO);
    KT_CHECK((brought.steps & WIFI_8265_STEP_APM) == 0u);
    KT_CHECK_STR_EQ(brought.reason,
                    "2/5 D0A clock: GP_CNTRL 0x024 read 0x00000004, expected CLOCK_READY "
                    "0x00000001 (MAC in D0U: BIOS/rfkill/ME)");
    /* Nothing was written through a door that never opened. */
    KT_CHECK_INT_EQ(v.prph_writes_before_init, 0u);
    KT_CHECK_INT_EQ(v.apmg_ps, V_APMG_PS_MSK_PWR_SRC);
}

static void test_virtual_bringup_skips_apmg(void)
{
    static struct virtual_8265 v;
    struct wifi_8265_bringup brought;
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};

    ktest_begin("wifi: the 8265 bring-up never touches the unsupported APMG block");

    v_reset(&v);
    KT_CHECK_INT_EQ(wifi_8265_bringup(&io, &brought), KERR_NONE);
    KT_CHECK((brought.steps & WIFI_8265_STEP_APM) != 0u);
    KT_CHECK((brought.steps & WIFI_8265_STEP_RESET) != 0u);
    /* 8086:24fd is IWL_DEVICE_8265; cfg/8000.c sets apmg_not_supported, so
     * iwlwifi writes no APMG word at all. The model keeps every register at
     * its reset value if the driver really skips the block. */
    KT_CHECK_INT_EQ(v.apmg_order_count, 0u);
    KT_CHECK_INT_EQ(v.apmg_ps, V_APMG_PS_MSK_PWR_SRC);
    KT_CHECK_INT_EQ(v.apmg_clk_en, 0u);
    KT_CHECK_INT_EQ(v.apmg_stt, 0u);
}

/*
 * The metal failure: after SW_RESET the MAC does not answer CLOCK_READY
 * unless the access request (bit 31) is written to CSR_GP_CNTRL. The mock
 * enforces the same rule, so a bring-up that never requests access fails on
 * the host exactly as it failed on the laptop.
 */
static void strip_access_write(k_u32_t offset, k_u32_t value, void *opaque)
{
    if (offset == V_CSR_GP_CNTRL) {
        value &= ~V_CSR_GP_MAC_ACCESS_REQ;
    }
    v_wait_write(offset, value, opaque);
}

static void test_virtual_mac_access_required(void)
{
    static struct virtual_8265 v;
    struct wifi_8265_bringup brought;
    struct iwl8265_wait_io no_req = {v_wait_read, strip_access_write, v_wait_ticks, &v, v_wait_us};
    struct iwl8265_wait_io ok = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};

    ktest_begin(
        "wifi: without MAC access request the clock never comes; with it the bring-up passes");

    /* Without the access request the mock never raises CLOCK_READY. */
    v_reset(&v);
    KT_CHECK_INT_EQ(wifi_8265_bringup(&no_req, &brought), KERR_IO);
    KT_CHECK_STR_EQ(brought.reason,
                    "2/5 D0A clock: GP_CNTRL 0x024 read 0x00000004, expected CLOCK_READY "
                    "0x00000001 (MAC in D0U: BIOS/rfkill/ME)");
    KT_CHECK((brought.gp_cntrl & V_CSR_GP_CLOCK_READY) == 0u);

    /* A direct post-reset sequence shows the same rule at the MAC reset
     * step: no request after reset means no clock, request means ready. */
    v_reset(&v);
    /* Reach D0A first (INIT_DONE + access request, the real way). */
    v_wait_write(V_CSR_GP_CNTRL, V_CSR_GP_INIT_DONE | V_CSR_GP_MAC_ACCESS_REQ, &v);
    KT_CHECK((v.csr[V_CSR_GP_CNTRL / 4u] & V_CSR_GP_CLOCK_READY) != 0u);

    v_wait_write(V_CSR_RESET, V_RESET_SW_RESET, &v);
    v_wait_write(V_CSR_RESET, 0u, &v);
    /* No access request after reset -> CLOCK_READY never returns. */
    KT_CHECK((v.csr[V_CSR_GP_CNTRL / 4u] & V_CSR_GP_CLOCK_READY) == 0u);

    /* The same reset, but with the access request (and INIT_DONE kept).
     * CLOCK_READY rises, but MAC_ACCESS_REQ is not reflected on readback -
     * the metal (8086:24fd) reports 0x00000005, not 0x80000005. */
    v_wait_write(V_CSR_GP_CNTRL, V_CSR_GP_MAC_ACCESS_REQ | V_CSR_GP_INIT_DONE, &v);
    KT_CHECK((v.csr[V_CSR_GP_CNTRL / 4u] & V_CSR_GP_CLOCK_READY) != 0u);
    KT_CHECK((v.csr[V_CSR_GP_CNTRL / 4u] & V_CSR_GP_MAC_ACCESS_REQ) == 0u);
    KT_CHECK((v.csr[V_CSR_GP_CNTRL / 4u] & V_CSR_GP_INIT_DONE) != 0u);

    /* With the request the real bring-up passes end to end. */
    v_reset(&v);
    KT_CHECK_INT_EQ(wifi_8265_bringup(&ok, &brought), KERR_NONE);
    KT_CHECK((brought.steps & WIFI_8265_STEP_READY) != 0u);
}

static void test_virtual_req_not_reflected_but_clock_ready_passes(void)
{
    static struct virtual_8265 v;
    struct wifi_8265_bringup brought;
    struct iwl8265_wait_io io = {v_wait_read, v_wait_write, v_wait_ticks, &v, v_wait_us};

    ktest_begin("wifi: bring-up passes when MAC_ACCESS_REQ is not reflected but CLOCK_READY rises");

    /* This is the Lenovo 8086:24fd case: the driver writes MAC_ACCESS_REQ
     * (bit 31) + INIT_DONE, the card answers CLOCK_READY (bit 0) + INIT_DONE
     * but never reflects bit 31 on readback. Waiting for bit 31 would reject
     * a working card. */
    v_reset(&v);
    KT_CHECK_INT_EQ(wifi_8265_bringup(&io, &brought), KERR_NONE);
    KT_CHECK((brought.steps & WIFI_8265_STEP_APM) != 0u);
    KT_CHECK((brought.steps & WIFI_8265_STEP_RESET) != 0u);
    KT_CHECK((brought.steps & WIFI_8265_STEP_READY) != 0u);
    /* The bring-up releases MAC access at the end, so the final readback has
     * neither INIT_DONE nor CLOCK_READY; the key fact is that REQ was never
     * reflected and the bring-up still passed. */
    KT_CHECK((brought.gp_cntrl & V_CSR_GP_MAC_ACCESS_REQ) == 0u);
    KT_CHECK_STR_EQ(brought.reason, "");
}

/*
 * W4, the host half: the loader pages the image in, writes the context
 * descriptor, arms the RX ring and waits for ALIVE. The model answers with an
 * ALIVE packet of known versions, so the gate is the number of the packet and
 * not "the call returned zero".
 */
static void test_virtual_alive_numbers(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct wifi_iwl8265_fw parsed;
    struct wifi_iwl8265_alive alive;
    struct wifi_8265_bringup brought;
    struct iwl8265_sm sm_scratch;
    k_size_t fw_size;

    ktest_begin("wifi: the virtual 8265 loads the context, arms the RX ring and posts ALIVE");

    v_reset(&v);
    v_ops(&v, &ops);
    memset(&alive, 0, sizeof(alive));
    fw_size = make_runtime_fw(g_fw_buf, 36u);
    KT_CHECK_INT_EQ(wifi_iwl8265_fw_parse(g_fw_buf, fw_size, &parsed), WIFI_IWL8265_FW_OK);

    /* The loader runs after the bring-up, as it does at the boot: the door of
     * the card is open only in D0A. */
    KT_CHECK_INT_EQ(sm_bringup(&sm_scratch, &v, &brought), KERR_NONE);
    KT_CHECK_INT_EQ(wifi_iwl8265_load(&parsed, &ops, &alive), 0);

    /* The ALIVE notification: the interrupt bit, the status and the two
     * versions the firmware names about itself. */
    KT_CHECK(v.alive_posted);
    KT_CHECK((v.csr[V_CSR_INT / 4u] & V_CSR_INT_ALIVE) != 0u);
    KT_CHECK(alive.valid);
    KT_CHECK_INT_EQ(alive.status, 0xCAFEu);
    KT_CHECK_INT_EQ(alive.lmac_major, 1u);
    KT_CHECK_INT_EQ(alive.lmac_minor, 0u);
    KT_CHECK_INT_EQ(alive.umac_major, 1u);
    KT_CHECK_INT_EQ(alive.umac_minor, 0u);
    KT_CHECK_INT_EQ(alive.scd_base, 0x12340000u);

    /* The context descriptor and the RX ring, as the card received them. */
    KT_CHECK(v.ctxt_ba_lo != 0u);
    KT_CHECK(v.rfh_dma_cfg != 0u);
    KT_CHECK(v.rfh_gen_cfg != 0u);
    KT_CHECK(v.rfh_rxq_active != 0u);
    KT_CHECK(v.rbd_phys != 0u);
    KT_CHECK(v.sram_loaded > 0u);
    KT_CHECK(v.crc != 0u);
}

static void test_virtual_scan_parses_and_sorts(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    struct wifi_iwl8265_scan_out scan;
    k_size_t fw_size;
    const struct wifi_iwl8265_scan_req *req;

    ktest_begin("wifi: virtual 8265 scan request goes out, 3 networks parsed by RSSI");

    v_reset(&v);
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));
    sm.state = IWL_SM_DOWN;
    fw_size = make_runtime_fw(g_fw_buf, 36u);
    KT_CHECK_INT_EQ(sm_start(&sm, &v, &ops, g_fw_buf, fw_size), 0);
    KT_CHECK_INT_EQ(sm.state, IWL_SM_READY);

    memset(&scan, 0, sizeof(scan));
    KT_CHECK_INT_EQ(wifi_iwl8265_scan(&ops, &scan), 0);

    /* The request went out: one host command, SCAN_REQ, passive, with dwell. */
    KT_CHECK(v.hcmd_count >= 1u);
    KT_CHECK(v.last_hcmd_len >= sizeof(struct wifi_iwl8265_scan_req));
    req = (const struct wifi_iwl8265_scan_req *)v.last_hcmd;
    KT_CHECK_INT_EQ(req->hdr.cmd, WIFI_IWL8265_CMD_SCAN_REQ);
    KT_CHECK_INT_EQ(req->hdr.group_id, WIFI_IWL8265_HCMD_GROUP_LONG);
    KT_CHECK_INT_EQ(req->ssid_len, 0u);
    KT_CHECK(req->dwell_ms > 0u);

    /* Three networks parsed, sorted by RSSI descending. */
    KT_CHECK_INT_EQ(scan.count, 3u);
    KT_CHECK_STR_EQ(scan.results[0].ssid, "NetA");
    KT_CHECK_INT_EQ(scan.results[0].rssi, -40);
    KT_CHECK_INT_EQ(scan.results[0].channel, 1u);
    KT_CHECK_STR_EQ(scan.results[1].ssid, "NetC");
    KT_CHECK_INT_EQ(scan.results[1].rssi, -55);
    KT_CHECK_INT_EQ(scan.results[1].channel, 11u);
    KT_CHECK_STR_EQ(scan.results[2].ssid, "NetB");
    KT_CHECK_INT_EQ(scan.results[2].rssi, -70);
    KT_CHECK_INT_EQ(scan.results[2].channel, 6u);
}

static void test_virtual_scan_timeout(void)
{
    static struct virtual_8265 v;
    struct wifi_iwl8265_load_ops ops;
    struct iwl8265_sm sm;
    struct wifi_iwl8265_scan_out scan;
    k_size_t fw_size;

    ktest_begin("wifi: virtual 8265 scan times out honestly when no response arrives");

    v_reset(&v);
    v_ops(&v, &ops);
    memset(&sm, 0, sizeof(sm));
    sm.state = IWL_SM_DOWN;
    fw_size = make_runtime_fw(g_fw_buf, 36u);
    KT_CHECK_INT_EQ(sm_start(&sm, &v, &ops, g_fw_buf, fw_size), 0);

    /* The command goes out, but the device never posts SCAN_COMPLETE/RESULT.
     * The driver must return timeout, not hang and not claim networks. */
    v.suppress_scan = true;
    KT_CHECK_INT_EQ(wifi_iwl8265_scan(&ops, &scan), -KERR_TIMEOUT);
    KT_CHECK_INT_EQ(scan.count, 0u);
    KT_CHECK(v.hcmd_count >= 1u);
}

static void test_state_machine_names(void)
{
    ktest_begin("wifi: state machine names and transitions match stage 2 contract");

    KT_CHECK_STR_EQ(sm_name(IWL_SM_DOWN), "DOWN");
    KT_CHECK_STR_EQ(sm_name(IWL_SM_POWER_UP), "POWER_UP");
    KT_CHECK_STR_EQ(sm_name(IWL_SM_FW_LOADING), "FW_LOADING");
    KT_CHECK_STR_EQ(sm_name(IWL_SM_ALIVE), "ALIVE");
    KT_CHECK_STR_EQ(sm_name(IWL_SM_READY), "READY");
    KT_CHECK_STR_EQ(sm_name(IWL_SM_FAILED), "FAILED");
    KT_CHECK_STR_EQ(sm_name(IWL_SM_SKIP), "SKIP");
}

void test_wifi_8265_virtual(void)
{
    test_virtual_whole_path();
    test_virtual_bad_tlv();
    test_virtual_short_firmware();
    test_virtual_no_alive_timeout();
    test_virtual_mac_access_denied();
    test_virtual_eeprom_garbage_after_access();
    test_virtual_door_ignores_d0u();
    test_virtual_bringup_ok();
    test_virtual_mac_access_required();
    test_virtual_req_not_reflected_but_clock_ready_passes();
    test_virtual_bringup_skips_apmg();
    test_virtual_mac_stays_in_d0u();
    test_virtual_alive_numbers();
    test_virtual_scan_parses_and_sorts();
    test_virtual_scan_timeout();
    test_state_machine_names();
}
