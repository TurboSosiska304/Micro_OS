/*
 * Micro OS — the x86-64 port: attach and bounded power probe of the Intel 8265.
 *
 * Facts from drivers/net/wireless/intel/iwlwifi/iwl-csr.h, iwl-prph.h,
 * iwl-io.c and pcie/trans.c (GPL-2.0, Linux v6.12); code written here (MIT).
 *
 * The card is a PCI function (8086:24fd) with a register window of at least
 * 8 KiB in BAR0. This file owns the machine half of the probe: the walk of the
 * configuration space, the uncached map of BAR0, the MMIO and the power
 * sequence. The register numbers and the pure wait are in iwl8265_regs.h.
 *
 * The probe never writes the non-volatile memory: the EEPROM and OTP words
 * are read as status only, no EEPROM read command is issued and no OTP or NVM
 * write is made. The one reset on this path is the MAC reset of CSR_RESET,
 * which iwlwifi performs on the 8000 family through SW_RESET.
 *
 * Bring-up follows the iwlwifi APM order for this family: configure APMG
 * power source and clocks before requesting MAC access, then wait for
 * MAC_CLOCK_READY, reset the MAC, wait for the clock again and only then read
 * identity/NVM status words. A card that never answers CLOCK_READY is failed
 * at that step and its registers are never presented as firmware data.
 *
 * QEMU has no model of this card: the walk finds nothing and the two calls
 * return quietly. A machine with the card passed through is the only case
 * where the MMIO below is real; the writes are the documented ones of the
 * driver of Linux, and the waits are bounded by the tick counter of the port.
 */
/* clang-format off */
/*
Facts from drivers/net/wireless/intel/iwlwifi/... (GPL-2.0, Linux v6.12); code written here (MIT).
*/
/* clang-format on */
#include "port_x86_64.h"

#include "kernel/errno.h"
#include "kernel/log.h"
#include "port_x86_64_pci.h"
#include "port_x86_64_wifi.h"

#ifdef MICRO_OS_HOST_TEST
#include "test_x86_64_ticks.h"
#else
#define wifi_test_ticks port_x86_64_ticks
#endif

#define WIFI_8265_VENDOR_INTEL 0x8086u
#define WIFI_8265_DEVICE 0x24FDu

/* The configuration-space registers of the power capability and of the
 * command word; the port's PCI header only names the ones every driver uses. */
#define WIFI_8265_PCI_STATUS 0x06u
#define WIFI_8265_PCI_STATUS_CAP_LIST 0x0010u
#define WIFI_8265_PCI_CAP_POINTER 0x34u
#define WIFI_8265_PCI_CAP_ID_POWER 0x01u
#define WIFI_8265_PCI_PMCSR_POWER_MASK 0x0003u
#define WIFI_8265_PCI_COMMAND_INT_DISABLE 0x0400u
#define WIFI_8265_PCI_CAP_GUARD 48u

#define WIFI_8265_MIN_BAR_SIZE 0x2000u
#define WIFI_8265_LARGE_PAGE_MASK 0x1FFFFFull
#define WIFI_8265_D0_SETTLE_MS 10u
#define WIFI_8265_HW_READY_MS 50u
#define WIFI_8265_CLOCK_READY_MS 50u
#define WIFI_8265_RESET_SETTLE_MS 2u
#define WIFI_8265_PRPH_READBACK_TRIES 4u

static struct wifi_8265_state g_state;
static volatile k_u32_t *g_regs;
static k_u32_t g_window_size;

/* --- the state of the card ------------------------------------------------- */

const struct wifi_8265_state *wifi_8265_state(void)
{
    return &g_state;
}

/* A short reason for the shell, without a formatter in the kernel. */
static void wifi_8265_reason(const char *text)
{
    k_size_t i;

    if (text == NULL) {
        g_state.reason[0] = '\0';
        return;
    }
    for (i = 0u; i + 1u < sizeof(g_state.reason) && text[i] != '\0'; i++) {
        g_state.reason[i] = text[i];
    }

    g_state.reason[i] = '\0';
}

static void wifi_8265_set_phase(enum wifi_8265_phase phase, const char *reason)
{
    g_state.phase = phase;
    wifi_8265_reason(reason);
    if (reason != NULL && reason[0] != '\0') {
        klog(K_LOG_LEVEL_INFO, "wifi: state %s: %s", wifi_8265_phase_name(phase), reason);
    } else {
        klog(K_LOG_LEVEL_INFO, "wifi: state %s", wifi_8265_phase_name(phase));
    }
}

static int wifi_8265_fail(int error, const char *reason)
{
    g_state.error = error;
    wifi_8265_set_phase(WIFI_8265_PHASE_FAILED, reason);
    return error;
}

/* --- the register file ----------------------------------------------------- */

static bool wifi_8265_window_has(k_u32_t offset)
{
    return g_regs != NULL && g_window_size >= 4u && offset <= g_window_size - 4u &&
           (offset & 3u) == 0u;
}

k_u32_t iwl8265_csr_read(k_u32_t offset)
{
    if (!wifi_8265_window_has(offset)) {
        return 0xFFFFFFFFu;
    }

    return g_regs[offset / 4u];
}

void iwl8265_csr_write(k_u32_t offset, k_u32_t value)
{
    if (!wifi_8265_window_has(offset)) {
        return;
    }

    g_regs[offset / 4u] = value;
}

/*
 * An internal register is reached by writing its address to the HBUS door
 * and then reading or writing the data word. The mask of an 8000-family
 * card is twenty bits, and the upper two bits of the address word ask for a
 * four-byte access (PRPH_32_FLAG); both are the numbers of
 * iwl_trans_pcie_read_prph()/write_prph() of Linux v6.12. The address goes
 * into the door register, never into HBUS_BASE + offset.
 */
k_u32_t iwl8265_prph_read(k_u32_t offset)
{
    iwl8265_csr_write(IWL8265_HBUS_TARG_PRPH_RADDR,
                      (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG);
    return iwl8265_csr_read(IWL8265_HBUS_TARG_PRPH_RDAT);
}

void iwl8265_prph_write(k_u32_t offset, k_u32_t value)
{
    iwl8265_csr_write(IWL8265_HBUS_TARG_PRPH_WADDR,
                      (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG);
    iwl8265_csr_write(IWL8265_HBUS_TARG_PRPH_WDAT, value);
}

/* --- the clock of the waits ------------------------------------------------ */

static k_u32_t wifi_8265_mmio_cb(k_u32_t offset, void *opaque)
{
    K_UNUSED(opaque);
    return iwl8265_csr_read(offset);
}

static void wifi_8265_mmio_write_cb(k_u32_t offset, k_u32_t value, void *opaque)
{
    K_UNUSED(opaque);
    iwl8265_csr_write(offset, value);
}

static k_u64_t wifi_8265_ticks_cb(void *opaque)
{
    K_UNUSED(opaque);
    return wifi_test_ticks();
}

static const struct iwl8265_wait_io g_wait_io = {
    wifi_8265_mmio_cb,
    wifi_8265_mmio_write_cb,
    wifi_8265_ticks_cb,
    NULL,
};

/*
 * One bounded wait of the probe. The log names the register, the last word
 * read and the milliseconds spent, so a card that does not answer says
 * exactly where it stopped. The value is kept for the state as well.
 */
static void wifi_8265_mmio_write(const struct iwl8265_wait_io *io, k_u32_t offset, k_u32_t value);

static bool wifi_8265_wait(const struct iwl8265_wait_io *io, k_u32_t reg, const char *name,
                           k_u32_t mask, k_u32_t expect, k_u32_t budget_ms, k_u32_t *value)
{
    k_u32_t last = 0u;
    k_u32_t spent = 0u;

    if (!iwl8265_wait_bits(io, reg, mask, expect, budget_ms, &last, &spent)) {
        kerror("wifi: timeout waiting for %s (CSR 0x%03x 0x%08x after %u ms)", name, (unsigned)reg,
               (unsigned)last, (unsigned)spent);

        if (value != NULL) {
            *value = last;
        }

        return false;
    }

    klog(K_LOG_LEVEL_INFO, "wifi: bring-up wait %s: 0x%08x after %u ms", name, (unsigned)last,
         (unsigned)spent);

    if (value != NULL) {
        *value = last;
    }

    return true;
}

/* A card coming out of D3hot needs a short settle before its window answers
 * (PCI PM 1.2 §5.6.1). The guard is for a machine whose PIT has not started
 * yet: a boot must not hang on a clock that never moves. */
static void wifi_8265_delay_ms(k_u32_t ms)
{
    k_u64_t start = wifi_test_ticks();
    k_u32_t guard;

    for (guard = 0u; guard < ms * 100000u && wifi_test_ticks() - start < ms; guard++) {
        __asm__ volatile("pause");
    }
}

/* --- bring-up --------------------------------------------------------------- */

static void wifi_8265_bringup_reason(struct wifi_8265_bringup *out, const char *text)
{
    k_size_t i = 0u;

    while (i + 1u < sizeof(out->reason) && text[i] != '\0') {
        out->reason[i] = text[i];
        i++;
    }
    out->reason[i] = '\0';
}

/*
 * PRPH access through the HBUS door: CSR writes, so they work through the
 * injectable io the same way the port and the virtual stand do. The PRPH
 * address is written into HBUS_TARG_PRPH_WADDR (HBUS_BASE + 0x044) with
 * PRPH_32_FLAG; it is not added to HBUS_BASE. Linux v6.12 has no busy bit to
 * wait on here - the door is two CSR writes - so the bounded readback below
 * is the check that the write actually reached the card.
 */
static void wifi_8265_prph_write_io(const struct iwl8265_wait_io *io, k_u32_t offset, k_u32_t value)
{
    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_WADDR,
                         (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG);
    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_WDAT, value);
}

static k_u32_t wifi_8265_prph_read_io(const struct iwl8265_wait_io *io, k_u32_t offset)
{
    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_RADDR,
                         (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG);
    return io->read(IWL8265_HBUS_TARG_PRPH_RDAT, io->opaque);
}

/*
 * One APMG write and its readback. Linux v6.12 iwl_trans_pcie_{read,write}_prph
 * (pcie/trans.c) write (addr & 0x000FFFFF) | (3 << 24) to HBUS_TARG_PRPH_WADDR
 * then WDAT, or to RADDR then read RDAT; there is no PRPH_WADDR busy wait in
 * that path. A door whose write never lands answers with zeroes or garbage, so
 * the readback is the proof that the write reached the peripheral.
 */
static bool wifi_8265_apmg_write_readback(const struct iwl8265_wait_io *io, k_u32_t reg,
                                          k_u32_t value, const char *name, k_u32_t *readback,
                                          struct wifi_8265_bringup *out)
{
    k_u32_t waddr = (reg & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG;
    k_u32_t before = wifi_8265_prph_read_io(io, reg);
    k_u32_t back = 0u;
    k_u32_t attempt;

    for (attempt = 0u; attempt < WIFI_8265_PRPH_READBACK_TRIES; attempt++) {
        wifi_8265_prph_write_io(io, reg, value);
        back = wifi_8265_prph_read_io(io, reg);
        klog(K_LOG_LEVEL_INFO,
             "wifi: bring-up %s PRPH WADDR 0x%08x (flag 0x%08x) WDAT 0x%08x readback 0x%08x%s",
             name, (unsigned)waddr, (unsigned)IWL8265_PRPH_32_FLAG, (unsigned)value, (unsigned)back,
             back == value ? "" : " MISMATCH");
        if (back == value) {
            break;
        }
        if (attempt + 1u < WIFI_8265_PRPH_READBACK_TRIES) {
            wifi_8265_delay_ms(1u);
        }
    }

    if (readback != NULL) {
        *readback = back;
    }

    if (back != value) {
        const char *detail = "readback mismatch";

        if (back == 0xFFFFFFFFu) {
            detail = "door busy/stuck (readback all-ones)";
        } else if (back == 0xFFFFFFFEu) {
            detail = "32-bit flag not set (door rejected)";
        } else if (back == before && before != value) {
            detail = "data not written (readback unchanged)";
        } else if (back == 0u && value != 0u) {
            detail = "readback zero (write not taken)";
        }
        kerror("wifi: PRPH door: %s WADDR 0x%08x WDAT 0x%08x readback 0x%08x - %s", name,
               (unsigned)waddr, (unsigned)value, (unsigned)back, detail);
        /* reason kept short and stable; the raw values are in the log above */
        if (out != NULL) {
            char msg[128];
            k_size_t i = 0u;
            const char *pfx = "the PRPH door did not take the write (";

            while (*pfx != '\0' && i + 1u < sizeof(msg)) {
                msg[i++] = *pfx++;
            }
            while (*name != '\0' && i + 1u < sizeof(msg)) {
                msg[i++] = *name++;
            }
            if (i + 1u < sizeof(msg)) {
                msg[i++] = ' ';
            }
            while (*detail != '\0' && i + 1u < sizeof(msg)) {
                msg[i++] = *detail++;
            }
            if (i + 1u < sizeof(msg)) {
                msg[i++] = ')';
            }
            msg[i] = '\0';
            wifi_8265_bringup_reason(out, msg);
        }
        return false;
    }

    return true;
}

/* iwl_trans_pcie_release_nic_access: clear the wake bit, on the failure paths
 * too, so a refused card is not left awake behind our back. */
static void wifi_8265_bringup_release(const struct iwl8265_wait_io *io)
{
    k_u32_t value = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);

    wifi_8265_mmio_write(io, IWL8265_CSR_GP_CNTRL, value & ~IWL8265_GP_MAC_ACCESS_REQ);
}

/*
 * APM, the MAC reset and the sanity read, before a single identity word is
 * trusted. Facts from iwl-csr.h, iwl-prph.h and pcie/trans.c of Linux v6.12:
 * iwl_pcie_apm_init/apm_config configure power and clocks before the MAC is
 * asked for clock; MAC_ACCESS_REQ wakes the MAC and CLOCK_READY|!GOING_TO_SLEEP
 * says it is running; CSR_RESET_REG_FLAG_SW_RESET resets an 8000-family MAC.
 * iwl-csr.h warns that CSR_EEPROM and CSR_OTP answer only while the device is
 * awake, so the words are read before MAC_ACCESS_REQ is released.
 */
int wifi_8265_bringup(const struct iwl8265_wait_io *io, struct wifi_8265_bringup *out)
{
    k_u32_t value;
    k_u32_t ps;
    k_u32_t clk_en;
    k_u32_t clk_ctrl;

    if (io == NULL || io->read == NULL || io->write == NULL || io->ticks == NULL || out == NULL) {
        return KERR_INVAL;
    }
    *out = (struct wifi_8265_bringup){0};

    /*
     * APMG power/clocks before MAC_ACCESS_REQ (iwl_pcie_set_pwr +
     * iwl_pcie_apm_init clock enable facts, iwl-prph.h/pcie/trans.c v6.12).
     * PRPH writes go through the HBUS door (CSR registers) so they are
     * issued even when the MAC clock is not ready yet. Every write is read
     * back: a door that did not take it is a different failure from a card
     * that answered the writes but never granted MAC access.
     */
    klog(K_LOG_LEVEL_INFO,
         "wifi: bring-up APMG via PRPH door: WADDR 0x%03x, RADDR 0x%03x, flag 0x%08x",
         (unsigned)IWL8265_HBUS_TARG_PRPH_WADDR, (unsigned)IWL8265_HBUS_TARG_PRPH_RADDR,
         (unsigned)IWL8265_PRPH_32_FLAG);

    ps = wifi_8265_prph_read_io(io, IWL8265_APMG_PS_CTRL_REG);
    ps = (ps & ~IWL8265_APMG_PS_CTRL_MSK_PWR_SRC) | IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN;
    if (!wifi_8265_apmg_write_readback(io, IWL8265_APMG_PS_CTRL_REG, ps, "APMG_PS", &ps, out)) {
        return KERR_IO;
    }

    clk_ctrl = wifi_8265_prph_read_io(io, IWL8265_APMG_CLK_CTRL_REG);
    clk_ctrl |= IWL8265_APMG_CLK_VAL_DMA_CLK_RQT;
    if (!wifi_8265_apmg_write_readback(io, IWL8265_APMG_CLK_CTRL_REG, clk_ctrl, "CLK_CTRL",
                                       &clk_ctrl, out)) {
        return KERR_IO;
    }

    clk_en = wifi_8265_prph_read_io(io, IWL8265_APMG_CLK_EN_REG);
    clk_en |= IWL8265_APMG_CLK_VAL_DMA_CLK_RQT;
    if (!wifi_8265_apmg_write_readback(io, IWL8265_APMG_CLK_EN_REG, clk_en, "CLK_EN", &clk_en,
                                       out)) {
        return KERR_IO;
    }

    out->steps |= WIFI_8265_STEP_APMG;
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up APMG: PS_CTRL 0x%08x, CLK_CTRL 0x%08x, CLK_EN 0x%08x",
         (unsigned)ps, (unsigned)clk_ctrl, (unsigned)clk_en);
    out->apmg_ps = ps;
    out->apmg_clk_ctrl = clk_ctrl;
    out->apmg_clk_en = clk_en;

    /* __iwl_trans_pcie_grab_nic_access: set the wake bit, then wait for the
     * clock with a bounded poll. A card that never answers owns no MAC. */
    value = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_GP_CNTRL, value | IWL8265_GP_MAC_ACCESS_REQ);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "MAC clock after APM",
                        IWL8265_GP_CLOCK_READY | IWL8265_GP_GOING_TO_SLEEP, IWL8265_GP_CLOCK_READY,
                        WIFI_8265_CLOCK_READY_MS, &value)) {
        kerror("wifi: APMG readback confirmed (PS 0x%08x, CLK_CTRL 0x%08x, CLK_EN 0x%08x) but "
               "CLOCK_READY absent; check BIOS Wi-Fi disable, rfkill and ME state",
               (unsigned)ps, (unsigned)clk_ctrl, (unsigned)clk_en);
        wifi_8265_bringup_reason(
            out, "APMG readback ok, CLOCK_READY timeout: card may be disabled by firmware/ME "
                 "or powered off; check BIOS Wi-Fi, rfkill, ME state");
        wifi_8265_bringup_release(io);
        return KERR_IO;
    }
    out->steps |= WIFI_8265_STEP_APM;
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up APM: MAC_ACCESS_REQ, CLOCK_READY 0x%08x",
         (unsigned)value);

    /* iwl_pcie_prepare_card_hw resets this family through CSR_RESET. The
     * clock drops while the bit is held and comes back when it is cleared. */
    wifi_8265_mmio_write(io, IWL8265_CSR_RESET, IWL8265_RESET_SW_RESET);
    wifi_8265_delay_ms(WIFI_8265_RESET_SETTLE_MS);
    wifi_8265_mmio_write(io, IWL8265_CSR_RESET, 0u);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "MAC clock after reset",
                        IWL8265_GP_CLOCK_READY | IWL8265_GP_GOING_TO_SLEEP, IWL8265_GP_CLOCK_READY,
                        WIFI_8265_CLOCK_READY_MS, &value)) {
        wifi_8265_bringup_reason(out,
                                 "MAC access was not granted (clock did not return after reset)");
        wifi_8265_bringup_release(io);
        return KERR_IO;
    }
    out->steps |= WIFI_8265_STEP_RESET;
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up MAC reset: CSR_RESET 0x80 -> 0, clock ready");

    out->steps |= WIFI_8265_STEP_READY;
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up ready: CSR_GP_CNTRL 0x%08x", (unsigned)value);

    /* The first trustworthy reads: identity and the NVM status words. No
     * EEPROM command bit and no OTP write - the words are status only. */
    out->hw_rev = io->read(IWL8265_CSR_HW_REV, io->opaque);
    out->hw_if_config = io->read(IWL8265_CSR_HW_IF_CONFIG, io->opaque);
    out->eeprom = io->read(IWL8265_CSR_EEPROM_REG, io->opaque);
    out->eeprom_gp = io->read(IWL8265_CSR_EEPROM_GP, io->opaque);
    out->otp_gp = io->read(IWL8265_CSR_OTP_GP_REG, io->opaque);
    out->gp_cntrl = value;

    if (iwl8265_garbage_word(out->hw_rev) || iwl8265_garbage_word(out->hw_if_config) ||
        iwl8265_garbage_word(out->eeprom) || iwl8265_garbage_word(out->eeprom_gp) ||
        iwl8265_garbage_word(out->otp_gp)) {
        kerror("wifi: CSR_HW_REV 0x%08x, HW_IF_CONFIG 0x%08x, EEPROM 0x%08x, EEPROM_GP 0x%08x, "
               "OTP_GP 0x%08x after MAC access",
               (unsigned)out->hw_rev, (unsigned)out->hw_if_config, (unsigned)out->eeprom,
               (unsigned)out->eeprom_gp, (unsigned)out->otp_gp);
        wifi_8265_bringup_reason(out, "the card answers garbage; MAC access was not granted");
        wifi_8265_bringup_release(io);
        return KERR_IO;
    }

    out->steps |= WIFI_8265_STEP_EEPROM;
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up EEPROM: HW_REV 0x%08x, EEPROM 0x%08x, OTP_GP 0x%08x",
         (unsigned)out->hw_rev, (unsigned)out->eeprom, (unsigned)out->otp_gp);

    /* Clear the wake bit only once every register the card had to answer has
     * been read; iwl-csr.h warns that the NVM words need the device awake. */
    wifi_8265_bringup_release(io);
    out->gp_cntrl = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);
    return KERR_NONE;
}

/* --- attach ---------------------------------------------------------------- */

/* D0 is a precondition of PRPH access: a function still in D3 answers the
 * HBUS door with zeroes and the APMG writes land nowhere. Read PMCSR back,
 * so "we wrote D0" is not confused with "the card is in D0". */
static bool wifi_8265_power_d0(const struct port_x86_64_pci_device *card, k_u16_t *pmcsr_out)
{
    k_u16_t status = port_x86_64_pci_read16(card, WIFI_8265_PCI_STATUS);
    k_u8_t pointer;
    k_u8_t guard;

    *pmcsr_out = 0u;
    if ((status & WIFI_8265_PCI_STATUS_CAP_LIST) == 0u) {
        /* No power capability: the function cannot report a non-D0 state. */
        return true;
    }

    pointer = (k_u8_t)(port_x86_64_pci_read32(card, WIFI_8265_PCI_CAP_POINTER) & 0xFCu);

    for (guard = 0u; guard < WIFI_8265_PCI_CAP_GUARD && pointer >= 0x40u; guard++) {
        k_u32_t head = port_x86_64_pci_read32(card, pointer);

        if ((k_u8_t)(head & 0xFFu) == WIFI_8265_PCI_CAP_ID_POWER) {
            k_u8_t csr_offset = (k_u8_t)(pointer + 4u);
            k_u16_t csr = port_x86_64_pci_read16(card, csr_offset);

            /* Only the two power-state bits change; the other bits of the
             * PMCSR belong to the firmware and to the wake configuration. */
            if ((csr & WIFI_8265_PCI_PMCSR_POWER_MASK) != 0u) {
                port_x86_64_pci_write16(card, csr_offset,
                                        (k_u16_t)(csr & (k_u16_t)~WIFI_8265_PCI_PMCSR_POWER_MASK));
                wifi_8265_delay_ms(WIFI_8265_D0_SETTLE_MS);
            }

            *pmcsr_out = port_x86_64_pci_read16(card, csr_offset);
            return (*pmcsr_out & WIFI_8265_PCI_PMCSR_POWER_MASK) == 0u;
        }

        pointer = (k_u8_t)((head >> 8) & 0xFCu);
    }

    /* No PM capability in the list: nothing to wait for. */
    return true;
}

int wifi_8265_attach(void)
{
    struct port_x86_64_pci_device card;
    k_u32_t bar0;
    k_u32_t bar1 = 0u;
    k_u32_t offset;
    k_u32_t span;
    k_u64_t phys;
    k_u16_t command;
    k_u16_t pmcsr;

    g_regs = NULL;
    g_window_size = 0u;
    g_state = (struct wifi_8265_state){0};

    if (!port_x86_64_pci_find(WIFI_8265_VENDOR_INTEL, WIFI_8265_DEVICE, &card)) {
        /* No card is a machine without this driver, not a boot error. */
        return 0;
    }

    g_state.present = true;
    g_state.vendor = port_x86_64_pci_read16(&card, PCI_VENDOR);
    g_state.device = port_x86_64_pci_read16(&card, PCI_DEVICE);
    g_state.revision = (k_u8_t)(port_x86_64_pci_read16(&card, PCI_REVISION) & 0xFFu);
    g_state.bus = card.bus;
    g_state.slot = card.slot;
    g_state.function = card.function;

    if (!wifi_8265_power_d0(&card, &pmcsr)) {
        return wifi_8265_fail(KERR_IO, "the card did not enter D0 (PMCSR power bits still set)");
    }
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up PCI: PMCSR 0x%04x (D0)", (unsigned)pmcsr);

    /* Enable the memory window and bus mastering without throwing away the
     * bits the firmware set, and clear the command's interrupt disable: the
     * device is still masked at CSR_INT_MASK and no MSI is enabled. */
    command = port_x86_64_pci_read16(&card, PCI_COMMAND);
    command = (k_u16_t)((command | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER) &
                        (k_u16_t)~WIFI_8265_PCI_COMMAND_INT_DISABLE);
    port_x86_64_pci_write16(&card, PCI_COMMAND, command);

    /* Without memory decode the PRPH door writes go to a window the card
     * does not decode, so the APMG readback would be a silent zero. */
    command = port_x86_64_pci_read16(&card, PCI_COMMAND);
    if ((command & (k_u16_t)(PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER)) !=
        (k_u16_t)(PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER)) {
        return wifi_8265_fail(KERR_IO, "memory decode or bus master is not enabled");
    }
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up PCI: command 0x%04x (memory decode + bus master)",
         (unsigned)command);

    bar0 = port_x86_64_pci_read32(&card, PCI_BAR0);

    if ((bar0 & PCI_BAR_IO) != 0u) {
        return wifi_8265_fail(KERR_INVAL, "BAR0 is an I/O window");
    }

    if (((bar0 >> 1) & 3u) == 2u) {
        bar1 = port_x86_64_pci_read32(&card, PCI_BAR1);
    }

    phys = ((k_u64_t)bar1 << 32) | (k_u64_t)(bar0 & ~0x0Fu);
    g_state.bar0 = phys;
    g_state.bar0_size = port_x86_64_pci_bar_size(&card, PCI_BAR0);

    if (g_state.bar0_size < WIFI_8265_MIN_BAR_SIZE) {
        return wifi_8265_fail(KERR_INVAL, "BAR0 is smaller than 0x2000");
    }

    if (phys == 0u) {
        return wifi_8265_fail(KERR_INVAL, "BAR0 names no window");
    }

    /* The map is in whole 2 MiB pages, so the card sits at the offset of its
     * window inside the first one. The same virtual base is used by every
     * address space of the port. */
    offset = (k_u32_t)phys & WIFI_8265_LARGE_PAGE_MASK;
    span = offset + g_state.bar0_size;

    if (port_x86_64_paging_map_mmio(PORT_X86_64_WIFI_VIRT, phys - offset, (k_size_t)span) == 0u) {
        return wifi_8265_fail(KERR_IO, "BAR0 is not in the map of the port");
    }

    g_regs = (volatile k_u32_t *)(uintptr_t)(PORT_X86_64_WIFI_VIRT + offset);
    g_window_size = g_state.bar0_size;

    if (!port_x86_64_paging_kernel_present((k_u64_t)(uintptr_t)g_regs &
                                           ~WIFI_8265_LARGE_PAGE_MASK)) {
        g_regs = NULL;
        return wifi_8265_fail(KERR_IO, "BAR0 translation is not present");
    }

    g_state.bringup |= WIFI_8265_STEP_PCI;
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up PCI: BAR0 0x%08x%08x+0x%x", (unsigned)(phys >> 32),
         (unsigned)phys, (unsigned)g_state.bar0_size);

    /* Wake the MAC and reset it before reading the identity. A card whose
     * EEPROM still answers 0x555555d5 here is not a card with bad firmware:
     * it is a card we never got hold of, and it must not reach the loader. */
    {
        struct wifi_8265_bringup brought;
        int error = wifi_8265_bringup(&g_wait_io, &brought);

        g_state.bringup |= brought.steps;
        if (error != KERR_NONE) {
            g_regs = NULL;
            g_window_size = 0u;
            return wifi_8265_fail(error, brought.reason);
        }

        g_state.hw_rev = brought.hw_rev;
        g_state.hw_if_config = brought.hw_if_config;
        g_state.eeprom = brought.eeprom;
        g_state.eeprom_gp = brought.eeprom_gp;
        g_state.otp_gp = brought.otp_gp;
        g_state.gp_cntrl = brought.gp_cntrl;
    }
    g_state.hw_type = iwl8265_decode_hw_type(g_state.hw_rev);
    g_state.hw_step = iwl8265_decode_hw_step(g_state.hw_rev);

    /* The port has no handler for a card it cannot answer yet. Acknowledge
     * whatever the firmware left pending and keep every source masked. */
    iwl8265_csr_write(IWL8265_CSR_INT_MASK, 0u);
    iwl8265_csr_write(IWL8265_CSR_INT, 0xFFFFFFFFu);
    iwl8265_csr_write(IWL8265_CSR_FH_INT_STATUS, 0xFFFFFFFFu);

    g_state.error = KERR_NONE;
    wifi_8265_set_phase(WIFI_8265_PHASE_ATTACHED, "bring-up complete, card answers");
    kinfo("wifi: Intel 8265 (%04x:%04x rev %02x) at %02x:%02x.%x, CSR_HW_REV 0x%08x",
          (unsigned)g_state.vendor, (unsigned)g_state.device, (unsigned)g_state.revision,
          (unsigned)g_state.bus, (unsigned)g_state.slot, (unsigned)g_state.function,
          (unsigned)g_state.hw_rev);

    return 0;
}

/* --- the bounded power probe ----------------------------------------------- */

static void wifi_8265_mmio_write(const struct iwl8265_wait_io *io, k_u32_t offset, k_u32_t value)
{
    if (io != NULL && io->write != NULL) {
        io->write(offset, value, io->opaque);
    }
}

int wifi_8265_power_sequence(const struct iwl8265_wait_io *io, k_u32_t *hw_config, k_u32_t *gp)
{
    k_u32_t value;

    /* The 8265 has no APMG: these CSR steps are the basic init before the
     * ownership handshake. Every write is a read-modify-write. */
    value = io->read(IWL8265_CSR_DBG_LINK_PWR_MGMT_REG, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_DBG_LINK_PWR_MGMT_REG,
                         value | IWL8265_LINK_PWR_MGMT_DISABLED);

    value = io->read(IWL8265_CSR_GIO_CHICKEN_BITS, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_GIO_CHICKEN_BITS,
                         value | IWL8265_GIO_CHICKEN_L1A_NO_L0S_RX);

    value = io->read(IWL8265_CSR_DBG_HPET_MEM_REG, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_DBG_HPET_MEM_REG, value | IWL8265_DBG_HPET_MEM_VALUE);

    value = io->read(IWL8265_CSR_HW_IF_CONFIG, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_HW_IF_CONFIG, value | IWL8265_HW_IF_HAP_WAKE_L1A);
    wifi_8265_mmio_write(io, IWL8265_CSR_HW_IF_CONFIG,
                         value | IWL8265_HW_IF_HAP_WAKE_L1A | IWL8265_HW_IF_NIC_READY);

    if (!wifi_8265_wait(io, IWL8265_CSR_HW_IF_CONFIG, "NIC_READY", IWL8265_HW_IF_NIC_READY,
                        IWL8265_HW_IF_NIC_READY, WIFI_8265_HW_READY_MS, &value)) {
        return KERR_IO;
    }
    wifi_8265_mmio_write(io, IWL8265_CSR_MBOX_SET_REG, IWL8265_MBOX_SET_OS_ALIVE);

    value = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_GP_CNTRL, value | IWL8265_GP_MAC_ACCESS_REQ);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "MAC_CLOCK_READY",
                        IWL8265_GP_CLOCK_READY | IWL8265_GP_GOING_TO_SLEEP, IWL8265_GP_CLOCK_READY,
                        WIFI_8265_CLOCK_READY_MS, &value)) {
        return KERR_IO;
    }

    value = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_GP_CNTRL, value | IWL8265_GP_INIT_DONE);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "INIT_DONE clock", IWL8265_GP_CLOCK_READY,
                        IWL8265_GP_CLOCK_READY, WIFI_8265_CLOCK_READY_MS, &value)) {
        return KERR_IO;
    }

    value = io->read(IWL8265_CSR_HW_IF_CONFIG, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_HW_IF_CONFIG, value | IWL8265_HW_IF_PERSIST_MODE);
    *hw_config = io->read(IWL8265_CSR_HW_IF_CONFIG, io->opaque);
    *gp = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);
    return KERR_NONE;
}

int wifi_8265_power_up(void)
{
    k_u32_t hw_config;
    k_u32_t gp;
    int error;

    if (!g_state.present) {
        return 0;
    }
    if (g_state.phase != WIFI_8265_PHASE_ATTACHED) {
        return g_state.phase == WIFI_8265_PHASE_FAILED ? g_state.error : KERR_INVAL;
    }

    error = wifi_8265_power_sequence(&g_wait_io, &hw_config, &gp);
    if (error != KERR_NONE) {
        return wifi_8265_fail(error,
                              g_state.reason[0] != '\0' ? g_state.reason : "power probe failed");
    }

    g_state.hw_if_config = hw_config;
    g_state.gp_cntrl = gp;
    g_state.error = KERR_NONE;
    wifi_8265_set_phase(WIFI_8265_PHASE_POWER_UP, "MAC clock ready");
    return 0;
}
