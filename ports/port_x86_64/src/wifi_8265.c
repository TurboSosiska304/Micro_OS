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

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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
/* Subsystem vendor in the low half, subsystem id in the high half. The X1
 * Carbon's 8265 is 8086:0010 "Windstorm Peak" or 8086:1010, and the metal log
 * of the first run is what settles which one this laptop carries. */
#define WIFI_8265_PCI_SUBSYSTEM 0x2Cu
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
#define WIFI_8265_HW_READY_TRIES 3u
#define WIFI_8265_CLOCK_READY_MS 50u
#define WIFI_8265_RESET_SETTLE_MS 2u
#define WIFI_8265_PRPH_READBACK_TRIES 4u

static struct wifi_8265_state g_state;
static volatile k_u32_t *g_regs;
static k_u32_t g_window_size;

/* The ring of the last accesses; the functions that fill it are further down,
 * after the microsecond clock they timestamp with. */
static struct wifi_8265_trace_rec g_trace[WIFI_8265_TRACE_MAX];
static k_u32_t g_trace_next;   /* the slot the next record takes */
static k_u32_t g_trace_kept;   /* records in the ring */
static k_u32_t g_trace_done;   /* records since the reset */
static k_u32_t g_trace_stt;    /* PCIDEV_STT last read before a PRPH word */
static k_u32_t g_trace_mask;   /* next APMG record: the field mask to check */
static k_u32_t g_trace_expect; /* next APMG record: the value that field must hold */
static bool g_trace_quiet;     /* a bounded wait is polling: reads stay out */

static void wifi_8265_trace_record(enum wifi_8265_trace_kind kind, k_u32_t offset, k_u32_t wrote,
                                   k_u32_t read_back, k_u32_t hbus_addr);
static bool wifi_8265_trace_door(k_u32_t offset);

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
    k_u32_t value;

    if (!wifi_8265_window_has(offset)) {
        return 0xFFFFFFFFu;
    }

    value = g_regs[offset / 4u];
    /* A bounded wait polls this same read thousands of times; its log line
     * carries the final value, so the ring keeps the accesses around it. */
    if (!g_trace_quiet && !wifi_8265_trace_door(offset)) {
        wifi_8265_trace_record(WIFI_8265_TRACE_CSR_READ, offset, 0u, value, 0u);
    }
    return value;
}

void iwl8265_csr_write(k_u32_t offset, k_u32_t value)
{
    if (!wifi_8265_window_has(offset)) {
        return;
    }

    g_regs[offset / 4u] = value;
    if (!wifi_8265_trace_door(offset)) {
        wifi_8265_trace_record(WIFI_8265_TRACE_CSR_WRITE, offset, value, 0u, 0u);
    }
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
    k_u32_t value;
    k_u32_t raw = (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG;

    iwl8265_csr_write(IWL8265_HBUS_TARG_PRPH_RADDR, raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_RADDR, raw, 0u, raw);
    value = iwl8265_csr_read(IWL8265_HBUS_TARG_PRPH_RDAT);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_READ, IWL8265_HBUS_TARG_PRPH_RDAT, 0u, value, raw);
    /* The door words above are suppressed in the CSR hook; these records name
     * the actual words exchanged with it, not just the end result. */
    if (g_regs != NULL) {
        wifi_8265_trace_record(WIFI_8265_TRACE_PRPH_READ, offset, 0u, value, raw);
    }
    return value;
}

void iwl8265_prph_write(k_u32_t offset, k_u32_t value)
{
    k_u32_t raw = (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG;

    iwl8265_csr_write(IWL8265_HBUS_TARG_PRPH_WADDR, raw);
    iwl8265_csr_write(IWL8265_HBUS_TARG_PRPH_WDAT, value);
    if (g_regs != NULL) {
        wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_WADDR, raw, 0u,
                               raw);
        wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_WDAT, value, 0u,
                               raw);
        wifi_8265_trace_record(WIFI_8265_TRACE_PRPH_WRITE, offset, value, 0u, raw);
    }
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

/* The TSC of the port, calibrated against the PIT at the boot, is the only
 * clock of this machine finer than the millisecond tick. W3 of the WiFi
 * ladder asks for the microseconds of a register, and a card that answers in
 * twenty of them has no answer at all in ticks. A machine whose TSC could not
 * be calibrated returns zero, and the waits then log milliseconds only. */
static k_u64_t wifi_8265_now_us_cb(void *opaque)
{
    K_UNUSED(opaque);
#ifdef MICRO_OS_HOST_TEST
    return 0u;
#else
    const struct port_x86_64_info *info = port_x86_64_info();
    k_u64_t ticks_per_us;

    if (info == NULL || info->cpu_hz == 0u || !info->tsc_calibrated) {
        return 0u;
    }

    ticks_per_us = info->cpu_hz / 1000000u;
    if (ticks_per_us == 0u) {
        ticks_per_us = 1u;
    }

    return port_rdtsc() / ticks_per_us;
#endif
}

static const struct iwl8265_wait_io g_wait_io = {
    wifi_8265_mmio_cb, wifi_8265_mmio_write_cb, wifi_8265_ticks_cb, NULL, wifi_8265_now_us_cb,
};

/* --- the trace ------------------------------------------------------------- */

/*
 * The four HBUS words are the door itself, not the access behind it: the CSR
 * hook suppresses them so the PRPH helpers can record each one with the raw
 * address word and the PCIDEV_STT value that was read before it.
 */
static bool wifi_8265_trace_door(k_u32_t offset)
{
    return offset == IWL8265_HBUS_TARG_PRPH_WADDR || offset == IWL8265_HBUS_TARG_PRPH_RADDR ||
           offset == IWL8265_HBUS_TARG_PRPH_WDAT || offset == IWL8265_HBUS_TARG_PRPH_RDAT;
}

static void wifi_8265_trace_record(enum wifi_8265_trace_kind kind, k_u32_t offset, k_u32_t wrote,
                                   k_u32_t read_back, k_u32_t hbus_addr)
{
    struct wifi_8265_trace_rec *rec = &g_trace[g_trace_next];
    bool apmg_note = kind == WIFI_8265_TRACE_PRPH_READ || kind == WIFI_8265_TRACE_PRPH_WRITE;

    rec->offset = offset;
    rec->wrote = wrote;
    rec->read_back = read_back;
    rec->hbus_addr = hbus_addr;
    rec->stt = g_trace_stt;
    rec->us = (k_u32_t)wifi_8265_now_us_cb(NULL);
    rec->mask = apmg_note ? g_trace_mask : 0u;
    rec->expect = apmg_note ? g_trace_expect : 0u;
    rec->kind = (k_u8_t)kind;
    if (apmg_note) {
        g_trace_mask = 0u;
        g_trace_expect = 0u;
    }

    g_trace_next = (g_trace_next + 1u) % WIFI_8265_TRACE_MAX;
    if (g_trace_kept < WIFI_8265_TRACE_MAX) {
        g_trace_kept++;
    }
    if (g_trace_done < 0xFFFFFFFFu) {
        g_trace_done++;
    }
}

void wifi_8265_trace_reset(void)
{
    g_trace_next = 0u;
    g_trace_kept = 0u;
    g_trace_done = 0u;
    g_trace_stt = 0u;
    g_trace_mask = 0u;
    g_trace_expect = 0u;
}

void wifi_8265_trace_stt(k_u32_t value)
{
    g_trace_stt = value;
}

void wifi_8265_trace_expect(k_u32_t mask, k_u32_t expect)
{
    g_trace_mask = mask;
    g_trace_expect = expect;
}

void wifi_8265_trace_pause(k_u32_t wanted_us, k_u32_t measured_us)
{
    wifi_8265_trace_record(WIFI_8265_TRACE_PAUSE, 0u, wanted_us, measured_us, 0u);
}

k_u32_t wifi_8265_trace_count(void)
{
    return g_trace_kept;
}

k_u32_t wifi_8265_trace_total(void)
{
    return g_trace_done;
}

bool wifi_8265_trace_at(k_u32_t index, struct wifi_8265_trace_rec *out)
{
    k_u32_t oldest;

    if (out == NULL || index >= g_trace_kept) {
        return false;
    }

    oldest = (g_trace_next + WIFI_8265_TRACE_MAX - g_trace_kept) % WIFI_8265_TRACE_MAX;
    *out = g_trace[(oldest + index) % WIFI_8265_TRACE_MAX];
    return true;
}

static const char *wifi_8265_trace_kind_name(k_u8_t kind)
{
    switch ((enum wifi_8265_trace_kind)kind) {
    case WIFI_8265_TRACE_CSR_READ:
        return "csr-r";
    case WIFI_8265_TRACE_CSR_WRITE:
        return "csr-w";
    case WIFI_8265_TRACE_HBUS_READ:
        return "hbus-r";
    case WIFI_8265_TRACE_HBUS_WRITE:
        return "hbus-w";
    case WIFI_8265_TRACE_PRPH_READ:
        return "prph-r";
    case WIFI_8265_TRACE_PRPH_WRITE:
        return "prph-w";
    case WIFI_8265_TRACE_PAUSE:
        return "pause";
    default:
        return "?";
    }
}

const char *wifi_8265_trace_line(k_u32_t index, char *buf, k_size_t size)
{
    struct wifi_8265_trace_rec rec;
    const char *arrow;
    k_u32_t value;
    k_u32_t seq;
    bool written;

    if (buf == NULL || size == 0u) {
        return "";
    }
    buf[0] = '\0';
    if (!wifi_8265_trace_at(index, &rec)) {
        return buf;
    }

    /* The sequence number is the one from the start of the ring, so the
     * reader can see how many accesses the wrapped window left behind. */
    written = rec.kind == (k_u8_t)WIFI_8265_TRACE_CSR_WRITE ||
              rec.kind == (k_u8_t)WIFI_8265_TRACE_HBUS_WRITE ||
              rec.kind == (k_u8_t)WIFI_8265_TRACE_PRPH_WRITE;
    value = written ? rec.wrote : rec.read_back;
    arrow = written ? "<-" : "->";
    seq = g_trace_done - g_trace_kept + index + 1u;

    if (rec.kind == (k_u8_t)WIFI_8265_TRACE_PAUSE) {
        (void)snprintf(buf, size, "#%04u pause wanted %u us, got %u us @%u us", (unsigned)seq,
                       (unsigned)rec.wrote, (unsigned)rec.read_back, (unsigned)rec.us);
    } else if (rec.hbus_addr != 0u) {
        /* The door word and PCIDEV_STT are the two facts the PRPH offset alone
         * could not give: which address the card actually saw and whether it
         * had left D0U before the write. The APMG readback also names the mask
         * and the expected field, so a metal log can be read without guessing. */
        if (rec.mask != 0u) {
            (void)snprintf(buf, size,
                           "#%04u %s 0x%06x %s 0x%08x waddr 0x%08x stt 0x%08x mask 0x%08x "
                           "expect 0x%08x @%u us",
                           (unsigned)seq, wifi_8265_trace_kind_name(rec.kind), (unsigned)rec.offset,
                           arrow, (unsigned)value, (unsigned)rec.hbus_addr, (unsigned)rec.stt,
                           (unsigned)rec.mask, (unsigned)rec.expect, (unsigned)rec.us);
        } else {
            (void)snprintf(buf, size, "#%04u %s 0x%06x %s 0x%08x waddr 0x%08x stt 0x%08x @%u us",
                           (unsigned)seq, wifi_8265_trace_kind_name(rec.kind), (unsigned)rec.offset,
                           arrow, (unsigned)value, (unsigned)rec.hbus_addr, (unsigned)rec.stt,
                           (unsigned)rec.us);
        }
    } else {
        if (rec.mask != 0u) {
            (void)snprintf(buf, size, "#%04u %s 0x%06x %s 0x%08x mask 0x%08x expect 0x%08x @%u us",
                           (unsigned)seq, wifi_8265_trace_kind_name(rec.kind), (unsigned)rec.offset,
                           arrow, (unsigned)value, (unsigned)rec.mask, (unsigned)rec.expect,
                           (unsigned)rec.us);
        } else {
            (void)snprintf(buf, size, "#%04u %s 0x%06x %s 0x%08x @%u us", (unsigned)seq,
                           wifi_8265_trace_kind_name(rec.kind), (unsigned)rec.offset, arrow,
                           (unsigned)value, (unsigned)rec.us);
        }
    }
    return buf;
}

const char *port_x86_64_wifi_trace_format(char *buf, k_size_t size)
{
    char line[192];
    k_u32_t fit = 0u;
    k_u32_t kept = g_trace_kept;
    k_u32_t i;
    k_size_t used;
    k_size_t probe;
    int n;

    if (buf == NULL || size == 0u) {
        return "";
    }

    n = snprintf(buf, size, "wifi trace: %u kept of %u since reset (ring %u)\n", (unsigned)kept,
                 (unsigned)g_trace_done, (unsigned)WIFI_8265_TRACE_MAX);
    if (n <= 0) {
        buf[0] = '\0';
        return buf;
    }
    used = (k_size_t)n < size ? (k_size_t)n : size - 1u;

    /* Walk back from the newest record to find the window that fits, then
     * print that window in the order the card answered it. `probe` measures
     * the window without moving the position where the text is written. */
    probe = used;
    for (i = kept; i > 0u; i--) {
        k_size_t length;

        (void)wifi_8265_trace_line(i - 1u, line, sizeof(line));
        length = strlen(line);
        if (probe + length + 1u >= size) {
            break;
        }
        probe += length + 1u;
        fit++;
    }
    for (i = kept - fit; i < kept; i++) {
        (void)wifi_8265_trace_line(i, line, sizeof(line));
        n = snprintf(buf + used, size - used, "%s\n", line);
        if (n <= 0 || (k_size_t)n >= size - used) {
            used = size - 1u;
            break;
        }
        used += (k_size_t)n;
    }
    buf[used < size ? used : size - 1u] = '\0';
    return buf;
}

/*
 * One bounded wait of the probe. The log names the register, the last word
 * read and the time spent - milliseconds always, microseconds where the port
 * has a finer clock than the PIT - so a card that does not answer says exactly
 * where it stopped, and a card that answers says in what time. The value and
 * the microseconds are kept for the state and for W3 of the WiFi ladder.
 */
static void wifi_8265_mmio_write(const struct iwl8265_wait_io *io, k_u32_t offset, k_u32_t value);

static bool wifi_8265_wait(const struct iwl8265_wait_io *io, k_u32_t reg, const char *name,
                           k_u32_t mask, k_u32_t expect, k_u32_t budget_ms, k_u32_t *value,
                           k_u32_t *spent_us)
{
    k_u32_t last = 0u;
    k_u32_t spent = 0u;
    k_u64_t start_us = io->now_us != NULL ? io->now_us(io->opaque) : 0u;
    k_u32_t us = 0u;
    bool was_quiet = g_trace_quiet;
    bool ok;

    /* The poll below reads the same word until it answers; the ring is for
     * the accesses around the wait, not for the thousands of polls inside. */
    g_trace_quiet = true;
    ok = iwl8265_wait_bits(io, reg, mask, expect, budget_ms, &last, &spent);
    g_trace_quiet = was_quiet;

    if (!ok) {
        if (io->now_us != NULL) {
            us = (k_u32_t)(io->now_us(io->opaque) - start_us);
        }
        kerror("wifi: timeout waiting for %s (CSR 0x%03x 0x%08x after %u ms, %u us)", name,
               (unsigned)reg, (unsigned)last, (unsigned)spent, (unsigned)us);

        if (value != NULL) {
            *value = last;
        }
        if (spent_us != NULL) {
            *spent_us = us;
        }

        return false;
    }

    if (io->now_us != NULL) {
        us = (k_u32_t)(io->now_us(io->opaque) - start_us);
    }
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up wait %s: 0x%08x after %u ms, %u us", name,
         (unsigned)last, (unsigned)spent, (unsigned)us);

    if (value != NULL) {
        *value = last;
    }
    if (spent_us != NULL) {
        *spent_us = us;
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

/*
 * A failure is a number, not a mood: the step of the six, the register, the
 * word written or read and the word expected. The console log is the only
 * thing the person with the laptop sends back, so this is where the answer
 * to "why did it stop there" is formed.
 */
static void wifi_8265_bringup_reasonf(struct wifi_8265_bringup *out, const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    (void)vsnprintf(out->reason, sizeof(out->reason), fmt, args);
    va_end(args);
}

/*
 * PRPH access through the HBUS door: CSR writes, so they work through the
 * injectable io the same way the port and the virtual stand do. The PRPH
 * address is written into HBUS_TARG_PRPH_WADDR (HBUS_BASE + 0x044) with
 * PRPH_32_FLAG; it is not added to HBUS_BASE. Linux v6.12 has no busy bit to
 * wait on here - the door is two CSR writes - and the door answers only while
 * the MAC is in D0A, which is why the steps below have an order.
 */
void wifi_8265_prph_write_io(const struct iwl8265_wait_io *io, k_u32_t offset, k_u32_t value)
{
    k_u32_t raw = (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG;

    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_WADDR, raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_WADDR, raw, 0u, raw);
    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_WDAT, value);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_WDAT, value, 0u, raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_PRPH_WRITE, offset, value, 0u, raw);
}

k_u32_t wifi_8265_prph_read_io(const struct iwl8265_wait_io *io, k_u32_t offset)
{
    k_u32_t value;
    k_u32_t raw = (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG;

    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_RADDR, raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_RADDR, raw, 0u, raw);
    value = io->read(IWL8265_HBUS_TARG_PRPH_RDAT, io->opaque);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_READ, IWL8265_HBUS_TARG_PRPH_RDAT, 0u, value, raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_PRPH_READ, offset, 0u, value, raw);
    return value;
}

/*
 * The diagnostic form of the door, used by the power-source step only: after
 * a door word is written, the same CSR is read back. That separates "the
 * card never took the address or the data" from "the card took them and the
 * register behind the door did not change" - the two different faults behind
 * one failed readback. A write-only door register may read back zero; the
 * log labels the value as the CSR's, not as an acknowledgement.
 */
static void wifi_8265_prph_write_watch(const struct iwl8265_wait_io *io, k_u32_t offset,
                                       k_u32_t value, k_u32_t *waddr_back, k_u32_t *wdat_back)
{
    k_u32_t raw = (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG;

    /* Keep the door sequence back-to-back, as Linux writes it; the read-back
     * of the two words follows the data word, so a read of the address
     * register cannot stand between the card's address and its data. */
    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_WADDR, raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_WADDR, raw, 0u, raw);
    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_WDAT, value);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_WDAT, value, 0u, raw);
    *waddr_back = io->read(IWL8265_HBUS_TARG_PRPH_WADDR, io->opaque);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_READ, IWL8265_HBUS_TARG_PRPH_WADDR, 0u, *waddr_back,
                           raw);
    *wdat_back = io->read(IWL8265_HBUS_TARG_PRPH_WDAT, io->opaque);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_READ, IWL8265_HBUS_TARG_PRPH_WDAT, 0u, *wdat_back,
                           raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_PRPH_WRITE, offset, value, 0u, raw);
}

static k_u32_t wifi_8265_prph_read_watch(const struct iwl8265_wait_io *io, k_u32_t offset,
                                         k_u32_t *raddr_back)
{
    k_u32_t value;
    k_u32_t raw = (offset & IWL8265_PRPH_ADDR_MASK) | IWL8265_PRPH_32_FLAG;

    wifi_8265_mmio_write(io, IWL8265_HBUS_TARG_PRPH_RADDR, raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_WRITE, IWL8265_HBUS_TARG_PRPH_RADDR, raw, 0u, raw);
    value = io->read(IWL8265_HBUS_TARG_PRPH_RDAT, io->opaque);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_READ, IWL8265_HBUS_TARG_PRPH_RDAT, 0u, value, raw);
    *raddr_back = io->read(IWL8265_HBUS_TARG_PRPH_RADDR, io->opaque);
    wifi_8265_trace_record(WIFI_8265_TRACE_HBUS_READ, IWL8265_HBUS_TARG_PRPH_RADDR, 0u, *raddr_back,
                           raw);
    wifi_8265_trace_record(WIFI_8265_TRACE_PRPH_READ, offset, 0u, value, raw);
    return value;
}

/* __iwl_trans_pcie_set_bit() of Linux: a read of the always-on CSR window,
 * then the bit. The CSR block answers while the MAC still sleeps, which is
 * what lets iwl_pcie_apm_init be written before the first PRPH access. */
static void wifi_8265_csr_set_bits(const struct iwl8265_wait_io *io, k_u32_t reg, k_u32_t bits)
{
    wifi_8265_mmio_write(io, reg, io->read(reg, io->opaque) | bits);
}

/* iwl_trans_pcie_release_nic_access: clear the wake bit, on the failure paths
 * too, so a refused card is not left awake behind our back. INIT_DONE stays
 * set: the card remains in D0A, it is the access request that is dropped. */
static void wifi_8265_bringup_release(const struct iwl8265_wait_io *io)
{
    k_u32_t value = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);

    wifi_8265_mmio_write(io, IWL8265_CSR_GP_CNTRL, value & ~IWL8265_GP_MAC_ACCESS_REQ);
}

/* --- step 1: the ownership handshake (iwl_pcie_prepare_card_hw) ----------- */

/*
 * NIC_READY is the answer of a card the PCI function may program: a machine
 * whose management engine (AMT/ME) kept the radio never sets it, and its
 * window is not ours to write. Linux asks for the bit, polls it, and on a
 * refusal sets PREPARE and asks again before it touches anything else. The
 * pre-2.6 port skipped this handshake and programmed the APMG door of a card
 * it did not own. Facts from iwl_pcie_prepare_card_hw()/iwl_pcie_set_hw_ready()
 * of pcie/trans.c, Linux v6.12.
 */
static bool wifi_8265_hw_ready(const struct iwl8265_wait_io *io, k_u32_t *value)
{
    wifi_8265_csr_set_bits(io, IWL8265_CSR_HW_IF_CONFIG, IWL8265_HW_IF_NIC_READY);
    if (!wifi_8265_wait(io, IWL8265_CSR_HW_IF_CONFIG, "NIC_READY", IWL8265_HW_IF_NIC_READY,
                        IWL8265_HW_IF_NIC_READY, WIFI_8265_HW_READY_MS, value, NULL)) {
        return false;
    }

    /* CSR_MBOX_SET_REG is a set-to-one mailbox: the OS_ALIVE bit is posted,
     * never read back. */
    wifi_8265_mmio_write(io, IWL8265_CSR_MBOX_SET_REG, IWL8265_MBOX_SET_OS_ALIVE);
    return true;
}

static bool wifi_8265_prepare_card_hw(const struct iwl8265_wait_io *io,
                                      struct wifi_8265_bringup *out)
{
    k_u32_t value = 0u;
    k_u32_t attempt;

    if (wifi_8265_hw_ready(io, &value)) {
        out->hw_if_config = value;
        return true;
    }

    /* A link in L1 keeps the wake from landing; Linux disables the link
     * power management of the host before it retries the handshake. */
    wifi_8265_csr_set_bits(io, IWL8265_CSR_DBG_LINK_PWR_MGMT_REG, IWL8265_LINK_PWR_MGMT_DISABLED);
    wifi_8265_delay_ms(1u);

    for (attempt = 0u; attempt < WIFI_8265_HW_READY_TRIES; attempt++) {
        wifi_8265_csr_set_bits(io, IWL8265_CSR_HW_IF_CONFIG, IWL8265_HW_IF_PREPARE);
        if (wifi_8265_hw_ready(io, &value)) {
            out->hw_if_config = value;
            return true;
        }
        wifi_8265_delay_ms(1u);
    }

    out->hw_if_config = value;
    wifi_8265_bringup_reasonf(
        out,
        "1/6 NIC_READY: HW_IF_CONFIG 0x000 read 0x%08x, expected 0x%08x (ME/AMT owns it or Wi-Fi "
        "is off in BIOS)",
        (unsigned)value, (unsigned)IWL8265_HW_IF_NIC_READY);
    return false;
}

/* --- step 2: D0U -> D0A (iwl_pcie_apm_init + iwl_finish_nic_init) --------- */

/*
 * The MAC leaves D0U (uninitialized) for D0A (powered-up active) only when
 * INIT_DONE is set, and only then does MAC_CLOCK_READY rise and the internal
 * window answer at all. Linux says it at the poll of iwl_finish_nic_init():
 * "once stabilized, access to device-internal resources is supported, e.g.
 * iwl_write_prph() and accesses to uCode SRAM". The 2.5 card was asked for
 * its APMG door before this bit, and the door had nothing to answer with.
 * MAC_ACCESS_REQ is the *other* bit: it grabs the register window of a card
 * already in D0A and is not the one that wakes it.
 */
static bool wifi_8265_apm_init(const struct iwl8265_wait_io *io, struct wifi_8265_bringup *out)
{
    k_u32_t value = 0u;

    wifi_8265_csr_set_bits(io, IWL8265_CSR_GIO_CHICKEN_BITS, IWL8265_GIO_CHICKEN_L1A_NO_L0S_RX);
    wifi_8265_csr_set_bits(io, IWL8265_CSR_DBG_HPET_MEM_REG, IWL8265_DBG_HPET_MEM_VALUE);
    wifi_8265_csr_set_bits(io, IWL8265_CSR_HW_IF_CONFIG, IWL8265_HW_IF_HAP_WAKE_L1A);
    wifi_8265_csr_set_bits(io, IWL8265_CSR_GIO_REG, IWL8265_GIO_VAL_L0S_DISABLED);

    wifi_8265_csr_set_bits(io, IWL8265_CSR_GP_CNTRL, IWL8265_GP_INIT_DONE);
    /* The 8000 family wants the short settle of iwl_finish_nic_init(). */
    wifi_8265_delay_ms(1u);

    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "MAC clock after INIT_DONE",
                        IWL8265_GP_CLOCK_READY, IWL8265_GP_CLOCK_READY, WIFI_8265_CLOCK_READY_MS,
                        &value, &out->clock_us)) {
        out->gp_cntrl = value;
        wifi_8265_bringup_reasonf(out,
                                  "2/6 D0A clock: GP_CNTRL 0x024 read 0x%08x, expected "
                                  "CLOCK_READY 0x%08x (MAC in D0U: BIOS/rfkill/ME)",
                                  (unsigned)value, (unsigned)IWL8265_GP_CLOCK_READY);
        return false;
    }

    out->gp_cntrl = value;
    out->steps |= WIFI_8265_STEP_APM;
    klog(K_LOG_LEVEL_INFO, "wifi: bring-up APM: INIT_DONE, MAC_CLOCK_READY 0x%08x in %u us",
         (unsigned)value, (unsigned)out->clock_us);
    return true;
}

/* --- step 4: APMG power and clocks, the first PRPH access ----------------- */

/*
 * These words are the ones Linux writes right after iwl_finish_nic_init() in
 * iwl_pcie_apm_init() (DMA clock request, L1-active off, the RF-kill latch)
 * and in iwl_pcie_set_pwr() (power source of APMG_PS_CTRL).
 *
 * The order is Linux's, and it matters: v6.12 writes APMG_CLK_EN, then
 * udelay(20), then sets L1_ACT_DIS in APMG_PCIDEV_STT, then clears the
 * RF-kill latch, and only after apm_init() returns does iwl_pcie_set_pwr()
 * touch APMG_PS_CTRL. The 2.5 card was asked for the power source before the
 * DMA clock was requested, and the readback was a word outside the source
 * field - a register still in its unclocked state answers, but not the value
 * the driver wrote.
 *
 * The gate of the door is the L1-active bit of APMG_PCIDEV_STT: Linux reads
 * that register before it sets the bit, so it is readable, and a word that
 * does not come back is a dead window rather than a slow one. The power
 * source itself is written once, without a readback gate: Linux neither
 * checks it nor repeats it, and the metal is the only judge of the rail.
 */
static bool wifi_8265_apmg_config(const struct iwl8265_wait_io *io, struct wifi_8265_bringup *out)
{
    k_u32_t back = 0u;
    k_u32_t wrote = 0u;
    k_u32_t ps_before;
    k_u32_t stt;
    k_u32_t attempt;
    k_u32_t waddr_back = 0u;
    k_u32_t wdat_back = 0u;
    k_u32_t raddr_back = 0u;

    /* iwl_pcie_apm_init(): the DMA clock is the first PRPH word, before any
     * other APMG register is touched. */
    wifi_8265_prph_write_io(io, IWL8265_APMG_CLK_EN_REG, IWL8265_APMG_CLK_VAL_DMA_CLK_RQT);
    wifi_8265_delay_ms(1u); /* the udelay(20) of iwl_pcie_apm_init */

    out->apmg_clk_en = wifi_8265_prph_read_io(io, IWL8265_APMG_CLK_EN_REG);
    out->apmg_clk_ctrl = wifi_8265_prph_read_io(io, IWL8265_APMG_CLK_CTRL_REG);
    klog(K_LOG_LEVEL_INFO,
         "wifi: bring-up APMG clocks: CLK_EN 0x%08x (wrote 0x%08x), CLK_CTRL 0x%08x",
         (unsigned)out->apmg_clk_en, (unsigned)IWL8265_APMG_CLK_VAL_DMA_CLK_RQT,
         (unsigned)out->apmg_clk_ctrl);

    for (attempt = 0u; attempt < WIFI_8265_PRPH_READBACK_TRIES; attempt++) {
        stt = wifi_8265_prph_read_io(io, IWL8265_APMG_PCIDEV_STT_REG);
        /* Every PRPH record now carries the STT seen just before the word,
         * so the log says whether the card was still in D0U at that point. */
        wifi_8265_trace_stt(stt);
        wrote = stt | IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS;
        wifi_8265_prph_write_io(io, IWL8265_APMG_PCIDEV_STT_REG, wrote);
        back = wifi_8265_prph_read_io(io, IWL8265_APMG_PCIDEV_STT_REG);
        if ((back & IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS) != 0u) {
            break;
        }
        if (attempt + 1u < WIFI_8265_PRPH_READBACK_TRIES) {
            wifi_8265_delay_ms(1u);
        }
    }

    klog(K_LOG_LEVEL_INFO, "wifi: bring-up PRPH door probe: PCIDEV_STT 0x%08x (wrote 0x%08x)",
         (unsigned)back, (unsigned)wrote);
    klog(K_LOG_LEVEL_INFO,
         "wifi: bring-up APMG gate: PCIDEV_STT 0x%08x (L1_ACT_DIS %s), GP_CNTRL 0x%08x "
         "(MAC_ACCESS_REQ %s, CLOCK_READY %s) before the power word",
         (unsigned)back, (back & IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS) != 0u ? "set" : "clear",
         (unsigned)out->gp_cntrl,
         (out->gp_cntrl & IWL8265_GP_MAC_ACCESS_REQ) != 0u ? "set" : "clear",
         (out->gp_cntrl & IWL8265_GP_CLOCK_READY) != 0u ? "set" : "clear");
    wifi_8265_trace_stt(back);
    if ((back & IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS) == 0u) {
        wifi_8265_bringup_reasonf(
            out, "4/6 APMG door: PRPH 0x%06x wrote 0x%08x, read 0x%08x, expected bit 0x%08x",
            (unsigned)IWL8265_APMG_PCIDEV_STT_REG, (unsigned)wrote, (unsigned)back,
            (unsigned)IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
        return false;
    }

    /* iwl_pcie_apm_init(): clear the RF-kill latch before the power word. */
    wifi_8265_prph_write_io(io, IWL8265_APMG_RTC_INT_STT_REG, IWL8265_APMG_RTC_INT_STT_RFKILL);

    /*
     * iwl_pcie_set_pwr(trans, false), after apm_init() has returned: the
     * source is VMAIN and nothing else. v6.12 has no FORCE bit and does not
     * repeat the write; iwl_set_bits_mask_prph() is the read-modify-write
     * below. The readback is logged, not gated: if the card insists on VAUX
     * the rail is still correct for the board, and a word outside the field
     * is a fact for the metal log, not a reason to stop before the reset.
     */
    ps_before = wifi_8265_prph_read_watch(io, IWL8265_APMG_PS_CTRL_REG, &raddr_back);
    wrote =
        (ps_before & ~IWL8265_APMG_PS_CTRL_MSK_PWR_SRC) | IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN;
    wifi_8265_prph_write_watch(io, IWL8265_APMG_PS_CTRL_REG, wrote, &waddr_back, &wdat_back);
    {
        k_u64_t start_us = wifi_8265_now_us_cb(NULL);
        k_u32_t measured;

        wifi_8265_delay_ms(1u);
        measured = (k_u32_t)(wifi_8265_now_us_cb(NULL) - start_us);
        wifi_8265_trace_pause(1000u, measured);
        klog(K_LOG_LEVEL_INFO, "wifi: bring-up APMG PS settle: wanted 1000 us, measured %u us",
             (unsigned)measured);
    }
    wifi_8265_trace_expect(IWL8265_APMG_PS_CTRL_MSK_PWR_SRC,
                           IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN);
    back = wifi_8265_prph_read_watch(io, IWL8265_APMG_PS_CTRL_REG, &raddr_back);
    out->apmg_ps = back;
    {
        k_u32_t src = back & IWL8265_APMG_PS_CTRL_MSK_PWR_SRC;
        klog(K_LOG_LEVEL_INFO,
             "wifi: bring-up APMG_PS: before 0x%08x, wrote 0x%08x (source field 0x%08x, VMAIN "
             "0x%08x), after 0x%08x (source 0x%08x, RESET_REQ %s)",
             (unsigned)ps_before, (unsigned)wrote,
             (unsigned)(wrote & IWL8265_APMG_PS_CTRL_MSK_PWR_SRC),
             (unsigned)IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN, (unsigned)back, (unsigned)src,
             (back & IWL8265_APMG_PS_CTRL_VAL_RESET_REQ) != 0u ? "set" : "clear");
        klog(K_LOG_LEVEL_INFO,
             "wifi: bring-up APMG_PS door CSR read-back: WADDR 0x%08x, WDAT 0x%08x, "
             "RADDR 0x%08x (a write-only door register may read 0)",
             (unsigned)waddr_back, (unsigned)wdat_back, (unsigned)raddr_back);
        if (src != IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN &&
            src != IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VAUX) {
            klog(K_LOG_LEVEL_WARN,
                 "wifi: bring-up APMG_PS source 0x%08x is outside VMAIN/VAUX (mask 0x%08x); "
                 "iwlwifi writes VMAIN and does not read it back, continuing to the reset",
                 (unsigned)src, (unsigned)IWL8265_APMG_PS_CTRL_MSK_PWR_SRC);
        } else if (src == IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VAUX) {
            klog(K_LOG_LEVEL_INFO, "wifi: bring-up APMG_PS source is VAUX (0x%08x); continuing",
                 (unsigned)src);
        }
    }

    out->steps |= WIFI_8265_STEP_APMG;
    return true;
}

/* --- the bring-up itself --------------------------------------------------- */

/*
 * The order is the one of Linux v6.12 for an 8000-family card: the ownership
 * handshake, the move to D0A, the grant of MAC access (Linux grabs it around
 * every PRPH access), then the first PRPH word, the MAC reset and the identity. Facts from
 * iwl-csr.h, iwl-prph.h and pcie/trans.c; iwl-csr.h warns that CSR_EEPROM and CSR_OTP answer only
 * while the device is awake, so the words are read before MAC_ACCESS_REQ is released.
 */
static int wifi_8265_bringup_run(const struct iwl8265_wait_io *io, struct wifi_8265_bringup *out)
{
    k_u32_t value;

    klog(K_LOG_LEVEL_INFO, "wifi: bring-up PRPH door: WADDR 0x%03x, RADDR 0x%03x, flag 0x%08x",
         (unsigned)IWL8265_HBUS_TARG_PRPH_WADDR, (unsigned)IWL8265_HBUS_TARG_PRPH_RADDR,
         (unsigned)IWL8265_PRPH_32_FLAG);

    if (!wifi_8265_prepare_card_hw(io, out)) {
        return KERR_IO;
    }

    if (!wifi_8265_apm_init(io, out)) {
        return KERR_IO;
    }

    /* __iwl_trans_pcie_grab_nic_access: Linux takes MAC_ACCESS_REQ around
     * every PRPH access - iwl_read_prph()/iwl_write_prph() grab it and return
     * 0x5a5a5a5a when the card refuses. Grant it before the first door word,
     * not after the APMG writes, and log the word that proved it. */
    wifi_8265_csr_set_bits(io, IWL8265_CSR_GP_CNTRL, IWL8265_GP_MAC_ACCESS_REQ);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "MAC access request", IWL8265_GP_CLOCK_READY,
                        IWL8265_GP_CLOCK_READY, WIFI_8265_CLOCK_READY_MS, &value,
                        &out->access_us)) {
        out->gp_cntrl = value;
        wifi_8265_bringup_reasonf(out,
                                  "3/6 MAC access: GP_CNTRL 0x024 read 0x%08x, expected "
                                  "CLOCK_READY 0x%08x after MAC_ACCESS_REQ",
                                  (unsigned)value, (unsigned)IWL8265_GP_CLOCK_READY);
        wifi_8265_bringup_release(io);
        return KERR_IO;
    }
    out->gp_cntrl = value;
    klog(K_LOG_LEVEL_INFO,
         "wifi: bring-up MAC access: CSR_GP_CNTRL 0x%08x (REQ %s, CLOCK_READY "
         "%s) before any PRPH word",
         (unsigned)value, (value & IWL8265_GP_MAC_ACCESS_REQ) != 0u ? "set" : "clear",
         (value & IWL8265_GP_CLOCK_READY) != 0u ? "set" : "clear");

    if (!wifi_8265_apmg_config(io, out)) {
        wifi_8265_bringup_release(io);
        return KERR_IO;
    }

    /* iwl_pcie_prepare_card_hw resets this family through CSR_RESET. The
     * clock drops while the bit is held and comes back when it is cleared. */
    wifi_8265_mmio_write(io, IWL8265_CSR_RESET, IWL8265_RESET_SW_RESET);
    wifi_8265_delay_ms(WIFI_8265_RESET_SETTLE_MS);
    wifi_8265_mmio_write(io, IWL8265_CSR_RESET, 0u);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "MAC clock after reset", IWL8265_GP_CLOCK_READY,
                        IWL8265_GP_CLOCK_READY, WIFI_8265_CLOCK_READY_MS, &value, NULL)) {
        wifi_8265_bringup_reasonf(out,
                                  "5/6 MAC reset: GP_CNTRL 0x024 read 0x%08x, expected "
                                  "CLOCK_READY 0x%08x after CSR_RESET",
                                  (unsigned)value, (unsigned)IWL8265_GP_CLOCK_READY);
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
        wifi_8265_bringup_reasonf(out,
                                  "6/6 identity: HW_REV 0x%08x HW_IF 0x%08x EEPROM 0x%08x, "
                                  "expected live words (not 0/ff/55)",
                                  (unsigned)out->hw_rev, (unsigned)out->hw_if_config,
                                  (unsigned)out->eeprom);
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

/* The one line every bring-up ends with, and on a failure the tail of the
 * ring. The metal log alone then says which words the card answered and in
 * what order the prerequisites ran - no second boot for a second question. */
static void wifi_8265_bringup_trace(int error)
{
    k_u32_t kinds[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
    k_u32_t kept = wifi_8265_trace_count();
    k_u32_t first;
    k_u32_t i;
    char line[128];

    for (i = 0u; i < kept; i++) {
        struct wifi_8265_trace_rec rec;

        if (wifi_8265_trace_at(i, &rec) && rec.kind < 7u) {
            kinds[rec.kind]++;
        }
    }

    klog(K_LOG_LEVEL_INFO,
         "wifi: bring-up trace: %u accesses (%u csr-r, %u csr-w, %u hbus-w, %u hbus-r, "
         "%u prph-r, %u prph-w, %u pauses), ring %u/%u",
         (unsigned)wifi_8265_trace_total(), (unsigned)kinds[0], (unsigned)kinds[1],
         (unsigned)kinds[2], (unsigned)kinds[3], (unsigned)kinds[4], (unsigned)kinds[5],
         (unsigned)kinds[6], (unsigned)kept, (unsigned)WIFI_8265_TRACE_MAX);

    if (error == KERR_NONE || kept == 0u) {
        return;
    }
    /* A PRPH access takes three records, and the power step also records the
     * CSR read-back of each door word: a failure needs a tail long enough to
     * hold the last access plus the whole power sequence. */
    first = kept > 40u ? kept - 40u : 0u;
    for (i = first; i < kept; i++) {
        klog(K_LOG_LEVEL_INFO, "wifi: trace %s", wifi_8265_trace_line(i, line, sizeof(line)));
    }
}

int wifi_8265_bringup(const struct iwl8265_wait_io *io, struct wifi_8265_bringup *out)
{
    int error;

    if (io == NULL || io->read == NULL || io->write == NULL || io->ticks == NULL || out == NULL) {
        return KERR_INVAL;
    }
    *out = (struct wifi_8265_bringup){0};
    /* The attach maps BAR0 before this call and makes no MMIO access before
     * it, so the ring starts here with the first word of the bring-up. */
    wifi_8265_trace_reset();

    error = wifi_8265_bringup_run(io, out);
    wifi_8265_bringup_trace(error);
    if (error != KERR_NONE) {
        kerror("wifi: bring-up failed: %s", out->reason);
    }
    return error;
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
    g_state.subsystem = port_x86_64_pci_read32(&card, WIFI_8265_PCI_SUBSYSTEM);
    g_state.bus = card.bus;
    g_state.slot = card.slot;
    g_state.function = card.function;

    if (!wifi_8265_power_d0(&card, &pmcsr)) {
        return wifi_8265_fail(KERR_IO, "the card did not enter D0 (PMCSR power bits still set)");
    }
    klog(K_LOG_LEVEL_INFO,
         "wifi: bring-up PCI: %04x:%04x rev %02x subsys %04x:%04x, PMCSR 0x%04x (D0)",
         (unsigned)g_state.vendor, (unsigned)g_state.device, (unsigned)g_state.revision,
         (unsigned)(g_state.subsystem & 0xFFFFu), (unsigned)(g_state.subsystem >> 16),
         (unsigned)pmcsr);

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
                        IWL8265_HW_IF_NIC_READY, WIFI_8265_HW_READY_MS, &value, NULL)) {
        return KERR_IO;
    }
    wifi_8265_mmio_write(io, IWL8265_CSR_MBOX_SET_REG, IWL8265_MBOX_SET_OS_ALIVE);

    value = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_GP_CNTRL, value | IWL8265_GP_MAC_ACCESS_REQ);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "MAC_CLOCK_READY",
                        IWL8265_GP_CLOCK_READY | IWL8265_GP_GOING_TO_SLEEP, IWL8265_GP_CLOCK_READY,
                        WIFI_8265_CLOCK_READY_MS, &value, NULL)) {
        return KERR_IO;
    }

    value = io->read(IWL8265_CSR_GP_CNTRL, io->opaque);
    wifi_8265_mmio_write(io, IWL8265_CSR_GP_CNTRL, value | IWL8265_GP_INIT_DONE);
    if (!wifi_8265_wait(io, IWL8265_CSR_GP_CNTRL, "INIT_DONE clock", IWL8265_GP_CLOCK_READY,
                        IWL8265_GP_CLOCK_READY, WIFI_8265_CLOCK_READY_MS, &value, NULL)) {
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
