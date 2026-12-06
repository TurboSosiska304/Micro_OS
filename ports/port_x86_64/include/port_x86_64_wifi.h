/*
 * Micro OS — the x86-64 port: the Intel 8265 on the PCI bus of a laptop.
 *
 * Facts from drivers/net/wireless/intel/iwlwifi/iwl-csr.h and pcie/trans.c
 * (GPL-2.0, Linux v6.12); code written here (MIT).
 *
 * The attach reads the identity of the card and makes its register window
 * usable; the power probe takes the card out of its low-power state without
 * loading a firmware. A machine without the function is not an error: the
 * state stays present=false in phase NONE and both calls return at once.
 *
 * The register facts, the two decoders and the bounded-wait primitive are
 * inline in iwl8265_regs.h, so a host test can check them without a card.
 * Only the MMIO and the PCI walk of wifi_8265.c need the machine.
 */
/* clang-format off */
/*
Facts from drivers/net/wireless/intel/iwlwifi/... (GPL-2.0, Linux v6.12); code written here (MIT).
*/
/* clang-format on */
#ifndef MICRO_OS_PORT_X86_64_WIFI_H
#define MICRO_OS_PORT_X86_64_WIFI_H

#include "kernel/types.h"

#include "port_x86_64.h"

#include "iwl8265_regs.h"

/*
 * The window of BAR0 in the map of the kernel: above the screen (0x20000000),
 * the APIC (0x30000000), USB (0x32000000), SATA (0x34000000), NVMe
 * (0x36000000), ethernet (0x38000000), the GPU (0x3A000000) and its aperture
 * (0x3C000000), inside the 1 GiB the table of the port maps for every task.
 */
#define PORT_X86_64_WIFI_VIRT (PORT_X86_64_KERNEL_BASE + 0x3D000000ull)

/* The steps the driver goes through, in the order the card answers them. */
enum wifi_8265_phase {
    WIFI_8265_PHASE_DOWN = 0,
    WIFI_8265_PHASE_ATTACHED,   /* PCI function found and BAR0 mapped */
    WIFI_8265_PHASE_POWER_UP,   /* clocks and ownership taken */
    WIFI_8265_PHASE_FW_LOADING, /* firmware DMA in progress */
    WIFI_8265_PHASE_ALIVE,      /* ALIVE notification received */
    WIFI_8265_PHASE_READY,      /* transport is ready for the next stage */
    WIFI_8265_PHASE_FAILED,
    WIFI_8265_PHASE_SKIP, /* no card or no firmware, not an error */
};

/* Compatibility names kept for the stage 1 code and tests. */
#define WIFI_8265_PHASE_NONE WIFI_8265_PHASE_DOWN
#define WIFI_8265_PHASE_POWERED WIFI_8265_PHASE_POWER_UP
#define WIFI_8265_PHASE_FIRMWARE_READY WIFI_8265_PHASE_FW_LOADING

/*
 * Bring-up steps in the order the card has to answer them. A bit is set only
 * when the step has really succeeded, so `wifi info` can show how far the
 * card got instead of presenting unread registers as firmware facts.
 */
#define WIFI_8265_STEP_PCI 0x01u    /* D0, memory decode, BAR0 mapped */
#define WIFI_8265_STEP_APM 0x02u    /* INIT_DONE answered by CLOCK_READY (D0A) */
#define WIFI_8265_STEP_RESET 0x04u  /* CSR_RESET asserted and released */
#define WIFI_8265_STEP_READY 0x08u  /* the card answers after the reset */
#define WIFI_8265_STEP_EEPROM 0x10u /* identity and NVM status words are sane */

/* The result of one bounded bring-up; the reason is empty on success. */
struct wifi_8265_bringup {
    k_u32_t steps;
    k_u32_t hw_rev;
    k_u32_t hw_if_config;
    k_u32_t eeprom;
    k_u32_t eeprom_gp;
    k_u32_t otp_gp;
    k_u32_t gp_cntrl;
    k_u32_t clock_us;  /* microseconds from INIT_DONE to MAC_CLOCK_READY */
    k_u32_t access_us; /* microseconds from MAC_ACCESS_REQ to MAC_CLOCK_READY */
    char reason[128];
};

/* A short name for each step of the bring-up, for the shell. */
static inline const char *wifi_8265_step_name(k_u32_t step)
{
    switch (step) {
    case WIFI_8265_STEP_PCI:
        return "PCI";
    case WIFI_8265_STEP_APM:
        return "APM";
    case WIFI_8265_STEP_RESET:
        return "MAC reset";
    case WIFI_8265_STEP_READY:
        return "ready";
    case WIFI_8265_STEP_EEPROM:
        return "EEPROM";
    default:
        return "unknown";
    }
}

/*
 * What this port knows of the card. The EEPROM/OTP words are status and
 * control only - no read of the non-volatile memory is issued to fill them.
 */
struct wifi_8265_state {
    bool present;
    k_u16_t vendor;
    k_u16_t device;
    k_u8_t revision;
    k_u8_t bus;
    k_u8_t slot;
    k_u8_t function;
    k_u32_t subsystem; /* vendor in the low half, id in the high half */
    k_u64_t bar0;
    k_u32_t bar0_size;
    k_u32_t hw_rev;
    k_u32_t hw_if_config;
    k_u32_t eeprom;
    k_u32_t eeprom_gp;
    k_u32_t otp_gp;
    k_u32_t gp_cntrl;
    k_u32_t hw_type;
    k_u32_t hw_step;
    k_u32_t bringup;
    enum wifi_8265_phase phase;
    int error;
    char reason[128];
};

/* The state of the card: never NULL, and DOWN on a machine without one. */
const struct wifi_8265_state *wifi_8265_state(void);

/* A name for the phase, for the shell and the log; never NULL. */
static inline const char *wifi_8265_phase_name(enum wifi_8265_phase phase)
{
    switch (phase) {
    case WIFI_8265_PHASE_DOWN:
        return "DOWN";
    case WIFI_8265_PHASE_ATTACHED:
        return "ATTACHED";
    case WIFI_8265_PHASE_POWER_UP:
        return "POWER_UP";
    case WIFI_8265_PHASE_FW_LOADING:
        return "FW_LOADING";
    case WIFI_8265_PHASE_ALIVE:
        return "ALIVE";
    case WIFI_8265_PHASE_READY:
        return "READY";
    case WIFI_8265_PHASE_FAILED:
        return "FAILED";
    case WIFI_8265_PHASE_SKIP:
        return "SKIP";
    default:
        return "UNKNOWN";
    }
}

/*
 * The step to the next phase when a step of the probe succeeds, or FAILED
 * when it does not. Terminal states stay where they are.
 */
static inline enum wifi_8265_phase wifi_8265_phase_after(enum wifi_8265_phase phase, bool ok)
{
    if (!ok) {
        return WIFI_8265_PHASE_FAILED;
    }

    switch (phase) {
    case WIFI_8265_PHASE_DOWN:
        return WIFI_8265_PHASE_ATTACHED;
    case WIFI_8265_PHASE_ATTACHED:
        return WIFI_8265_PHASE_POWER_UP;
    case WIFI_8265_PHASE_POWER_UP:
        return WIFI_8265_PHASE_FW_LOADING;
    case WIFI_8265_PHASE_FW_LOADING:
        return WIFI_8265_PHASE_ALIVE;
    case WIFI_8265_PHASE_ALIVE:
        return WIFI_8265_PHASE_READY;
    default:
        return phase;
    }
}

/* --- the register file, once BAR0 is mapped -------------------------------- */

/* A read of an unmapped card answers all ones, the same as a card that is
 * not decoding its window: both are a failed probe, not a bogus register. */
k_u32_t iwl8265_csr_read(k_u32_t offset);
void iwl8265_csr_write(k_u32_t offset, k_u32_t value);

/* The internal peripherals are behind the HBUS address/data pair; they need
 * MAC access, which the power probe takes before the first one. */
k_u32_t iwl8265_prph_read(k_u32_t offset);
void iwl8265_prph_write(k_u32_t offset, k_u32_t value);

/*
 * The same PRPH access over an injectable io: the two helpers the bring-up
 * itself uses. They are exported so a host test can watch the ring record a
 * write and its readback in order, without a card.
 */
void wifi_8265_prph_write_io(const struct iwl8265_wait_io *io, k_u32_t offset, k_u32_t value);
k_u32_t wifi_8265_prph_read_io(const struct iwl8265_wait_io *io, k_u32_t offset);

/* The two decoders are static inline in iwl8265_regs.h. */

/* --- the trace of the last register accesses ------------------------------- */

/*
 * A ring of the last 512 accesses the driver made: the register, the word
 * written, the word read back and the microsecond the access happened. The
 * trace keeps the raw HBUS door words as well as the PRPH offset behind them,
 * and the PCIDEV_STT value that was last read before each access: on metal a
 * stopped bring-up has to say from one log whether the card was awake, what
 * word was presented to the door and what it answered. A bounded wait polls a
 * register thousands of times - so a wait records nothing while it spins and
 * its own log line carries the final value instead.
 */
#define WIFI_8265_TRACE_MAX 512u

enum wifi_8265_trace_kind {
    WIFI_8265_TRACE_CSR_READ = 0,
    WIFI_8265_TRACE_CSR_WRITE,
    WIFI_8265_TRACE_HBUS_WRITE, /* the WADDR or WDAT word of the door */
    WIFI_8265_TRACE_HBUS_READ,  /* the RDAT word of the door */
    WIFI_8265_TRACE_PRPH_READ,
    WIFI_8265_TRACE_PRPH_WRITE,
    WIFI_8265_TRACE_PAUSE, /* wrote: wanted us, read_back: measured us */
    WIFI_8265_TRACE_TX_R,  /* host-command TX ring read */
    WIFI_8265_TRACE_TX_W,  /* host-command TX ring write */
};

struct wifi_8265_trace_rec {
    k_u32_t offset;    /* the CSR/PRPH offset, or the door register 0x444..0x450 */
    k_u32_t wrote;     /* the word written; for a pause the wanted delay in us */
    k_u32_t read_back; /* the word read; for a pause the measured delay in us */
    k_u32_t hbus_addr; /* raw word put in WADDR/RADDR: (addr & 0xfffff) | (3 << 24) */
    k_u32_t stt;       /* PCIDEV_STT last read before this access */
    k_u32_t us;        /* the microsecond clock at the access; 0 without one */
    k_u32_t mask;      /* APMG step: the field mask the readback is checked with */
    k_u32_t expect;    /* APMG step: the value that field is expected to hold */
    k_u8_t kind;       /* one of enum wifi_8265_trace_kind */
};

/* Empty the ring; the bring-up does this at its start. */
void wifi_8265_trace_reset(void);

/* The value of PCIDEV_STT read before the APMG words. Every later PRPH record
 * carries it, so the log says whether the card had left D0U at that moment. */
void wifi_8265_trace_stt(k_u32_t value);

/* The mask and the expected value of the next APMG readback record. The
 * trace line prints them so a metal run can be read without guessing what
 * the driver meant to see. Cleared after the next record. */
void wifi_8265_trace_expect(k_u32_t mask, k_u32_t expect);

/* A settle between a PRPH write and its readback; both numbers go in the ring. */
void wifi_8265_trace_pause(k_u32_t wanted_us, k_u32_t measured_us);

/* Records held now (at most WIFI_8265_TRACE_MAX), and every record since the
 * reset - the second number is larger once the ring has wrapped. */
k_u32_t wifi_8265_trace_count(void);
k_u32_t wifi_8265_trace_total(void);

/* The record `index` counted from the oldest one kept; false when out of
 * range or the ring is empty. */
bool wifi_8265_trace_at(k_u32_t index, struct wifi_8265_trace_rec *out);

/* One record as a line, for example
 * "#0007 prph-w 0x00300c <- 0x0c000010 waddr 0x0300300c stt 0x00000000 @12 us".
 * Always NUL-terminated when size is not zero; empty string for a bad index. */
const char *wifi_8265_trace_line(k_u32_t index, char *buf, k_size_t size);

/* The newest records that fit into buf, oldest first, for /proc/wifi_trace.
 * Always NUL-terminated when size is not zero. */
const char *port_x86_64_wifi_trace_format(char *buf, k_size_t size);

/* --- the two steps of the probe -------------------------------------------- */

/* Find the function, set D0, enable its memory, map BAR0, grant MAC access,
 * reset the MAC and only then read a sane identity. No card: phase NONE and a
 * quiet return. A card that answers garbage ends in FAILED with the reason. */
int wifi_8265_attach(void);

/* Take ownership and clock the MAC with bounded waits; no firmware. A timeout
 * sets phase FAILED and returns a negative error. */
int wifi_8265_power_up(void);

/* Register the "wifi" kmod and shell command. */
void port_x86_64_wifi_init(void);

/* Run the bounded power sequence against injectable MMIO. This is the same
 * function the port uses; host tests provide a register file and a clock. */
int wifi_8265_power_sequence(const struct iwl8265_wait_io *io, k_u32_t *hw_config, k_u32_t *gp);

/*
 * Run APM, the MAC reset and the sanity read against injectable MMIO. The port
 * calls it with its BAR0 window; a virtual card in the tests calls the same
 * code, so "MAC access was not granted" is proved on a device that refuses to
 * wake. No NVM read command and no OTP write are issued here.
 */
int wifi_8265_bringup(const struct iwl8265_wait_io *io, struct wifi_8265_bringup *out);

/*
 * Stop the card after ALIVE (Linux iwl_pcie_apm_stop, dmesg-watch.txt
 * 1759.472294: "Stop card, put in low power state"). The restart that follows
 * is apm_init + apm_config, as Linux does before loading the runtime image.
 */
void wifi_8265_apm_stop(void);
int wifi_8265_apm_restart(void);

/*
 * Format the same diagnostic text as `wifi info` into buf. The buffer is
 * always NUL-terminated when size is not zero. Returns buf so callers can
 * print it directly.
 */
const char *port_x86_64_wifi_format(char *buf, k_size_t size);

/* Execute a wifi control command ("start --yes", "scan", "trace", "info")
 * and return a human-readable result in buf. Used by /proc/wifi_ctl. */
const char *port_x86_64_wifi_ctl(const char *cmd, char *buf, k_size_t size);

#endif /* MICRO_OS_PORT_X86_64_WIFI_H */
