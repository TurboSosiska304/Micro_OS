/*
 * Micro OS — the soft off and the reset of a PC (ACPI, ADR 0050).
 *
 * A machine of the PC family does not have a port that removes its power.
 * It has the fixed ACPI description table: the FADT names the control
 * block of PM1a (and of PM1b, on a machine with two), and the write of the
 * sleep type of S5 with the sleep enable bit is the request "switch
 * yourself off". The processor stops inside the write, the chipset drops
 * the rails and the machine is gone.
 *
 * The tables come from the root pointer the port already reads for the
 * processors (src/cpu.c, port_x86_64_acpi_table): the RSDP, the XSDT (or
 * the RSDT of an older firmware) and the FADT, which is the table "FACP".
 * Nothing of that is required for the machine to boot, so a firmware
 * without the tables costs a fallback and not a boot:
 *
 *   QEMU's PIIX4 answers the sleep request on the port 0x604 with the
 *   value 0x2000, which is the S5 of a machine whose PM1a control block
 *   is 0x604; Bochs answers 0xB004 the same way. Both writes are harmless
 *   on a machine that has neither, which is why they are tried before the
 *   port gives up and stops the processor with a sentence for the person
 *   at the keyboard.
 *
 * The reset is the reset register of the FADT when it has one (ACPI 6.x,
 * 4.8.3.6 - an I/O port or a byte of memory, a value), and the reset
 * control port of the chipset (0xCF9) of every PC made since the 1990s
 * otherwise. The two are tried in that order: a firmware that named a
 * register meant it, and a machine that ignored it is still a machine with
 * a chipset.
 *
 * The SLP_TYPa of S5 comes from the \_S5_ package of the DSDT (ACPI 6.x,
 * 7.4.2.2). The DSDT is AML, but the \_S5_ object is a small named package
 * of integers and a minimal scan reads it without an AML interpreter. A
 * machine whose DSDT has no \_S5_ or a package this parser cannot read keeps
 * the default 5 and the log names the source.
 */
#include "port_x86_64.h"

#include <stdio.h>
#include <string.h>

#include "kernel/log.h"
#include "port_x86_64_acpi.h"
#include "port_x86_64_acpi_fadt.h"

/* The FADT of the specification (ACPI 6.x, table 5.9); the control blocks
 * of PM1a/PM1b and the sleep bits are in port_x86_64_acpi_fadt.h. */
#define FADT_RESET_REG 0x74u   /* a GAS of 12 bytes */
#define FADT_RESET_VALUE 0x80u /* the byte the reset register takes */
#define FADT_LENGTH_RESET 0x81u
#define FADT_DSDT 0x28u   /* 32-bit physical address of the DSDT */
#define FADT_X_DSDT 0x8Cu /* 64-bit physical address of the DSDT */

/* The GAS of a reset register: an address space (0 memory, 1 I/O), a width,
 * an offset and an access size, then the address. */
#define GAS_SPACE_MEMORY 0u
#define GAS_SPACE_IO PORT_X86_64_ACPI_GAS_SPACE_IO

/* The reset control port of the chipset and its two writes. */
#define RESET_CONTROL_PORT 0xCF9u
#define RESET_CONTROL_SYSTEM 0x02u
#define RESET_CONTROL_FULL 0x06u

/* The two ports of the emulators, and the value of the S5 request. */
#define QEMU_PM1A_CNT_PORT 0x604u
#define BOCHS_PM1A_CNT_PORT 0xB004u
#define ACPI_S5_REQUEST 0x2000u

/* The byte of I/O port 0x80, the delay port of every PC: the write of the
 * sleep request needs the chipset to see it before the processor reads the
 * next instruction, and a few hundred of these are a safe wait. */
#define ACPI_DELAY_PORT 0x80u
#define ACPI_DELAY_LOOPS 100000u

/*
 * The table of the machine and its length, read once: the FADT does not
 * change and the walk of the root pointer is a scan of the firmware area.
 *
 * The copy is the point. The walk of the firmware tables may hand a table of
 * a machine of UEFI back through the window of the port (src/cpu.c), and the
 * window is one page at a time: a pointer into it is true until the next
 * table is looked at. The FADT is read at the boot and read again at the
 * shutdown ("the port of S5" one line before the power goes off), so it is
 * copied here and every reader below reads the copy.
 */
#define ACPI_FADT_MAX 512u
#define ACPI_DSDT_MAX 65536u

static k_u8_t g_fadt_copy[ACPI_FADT_MAX];
static const k_u8_t *g_fadt;
static k_u32_t g_fadt_length;
static bool g_fadt_read;

static k_u8_t g_dsdt_copy[ACPI_DSDT_MAX];
static const k_u8_t *g_dsdt;
static k_u32_t g_dsdt_length;
static bool g_dsdt_read;

static k_u64_t read64(const k_u8_t *table, k_u32_t offset)
{
    k_u64_t value;

    memcpy(&value, table + offset, sizeof(value));
    return value;
}

static const k_u8_t *fadt(void)
{
    if (!g_fadt_read) {
        k_u32_t length = 0;
        const void *table = port_x86_64_acpi_table("FACP", &length);

        g_fadt_read = true;
        g_fadt = NULL;

        if (table == NULL) {
            kinfo("acpi: the firmware has no FADT, the power of the machine is a fallback");
            return NULL;
        }

        g_fadt_length = length > ACPI_FADT_MAX ? ACPI_FADT_MAX : length;
        memcpy(g_fadt_copy, table, g_fadt_length);
        g_fadt = g_fadt_copy;

        kinfo("acpi: the FADT of the machine is %u bytes", (unsigned)length);
    }

    return g_fadt;
}

static void acpi_delay(void)
{
    k_u32_t i;

    for (i = 0; i < ACPI_DELAY_LOOPS; i++) {
        (void)port_inb(ACPI_DELAY_PORT);
    }
}

static k_u32_t fadt_smi_cmd(void)
{
    k_u32_t v = 0u;

    if (g_fadt == NULL || g_fadt_length < PORT_X86_64_ACPI_FADT_SMI_CMD + 4u) {
        return 0u;
    }
    memcpy(&v, g_fadt + PORT_X86_64_ACPI_FADT_SMI_CMD, sizeof(v));
    return v;
}

static k_u8_t fadt_acpi_enable(void)
{
    if (g_fadt == NULL || g_fadt_length < PORT_X86_64_ACPI_FADT_ACPI_ENABLE + 1u) {
        return 0u;
    }
    return g_fadt[PORT_X86_64_ACPI_FADT_ACPI_ENABLE];
}

static k_u8_t fadt_acpi_disable(void)
{
    if (g_fadt == NULL || g_fadt_length < PORT_X86_64_ACPI_FADT_ACPI_DISABLE + 1u) {
        return 0u;
    }
    return g_fadt[PORT_X86_64_ACPI_FADT_ACPI_DISABLE];
}

static bool pm1a_sci_en(k_u16_t pm1a)
{
    return (port_inw(pm1a) & PORT_X86_64_ACPI_PM1_SCI_EN) != 0u;
}

static bool acpi_try_enable(k_u16_t pm1a)
{
    k_u32_t smi_cmd = fadt_smi_cmd();
    k_u8_t enable = fadt_acpi_enable();
    k_u32_t i;

    if (pm1a_sci_en(pm1a)) {
        kinfo("acpi: SCI_EN=1, ACPI mode is already on");
        return true;
    }

    kinfo("acpi: SCI_EN=0 (legacy mode), SMI_CMD=0x%x ACPI_ENABLE=0x%x ACPI_DISABLE=0x%x",
          (unsigned)smi_cmd, (unsigned)enable, (unsigned)fadt_acpi_disable());

    if (smi_cmd == 0u || smi_cmd > 0xFFFFu || enable == 0u) {
        kwarn("acpi: cannot enable ACPI mode (no SMI_CMD/ACPI_ENABLE), SLP_EN may be ignored");
        return false;
    }

    kinfo("acpi: enabling ACPI mode: outb(0x%x, 0x%x)", (unsigned)smi_cmd, (unsigned)enable);
    port_outb((k_u16_t)smi_cmd, enable);

    for (i = 0u; i < 2000000u; i++) {
        if (pm1a_sci_en(pm1a)) {
            kinfo("acpi: SCI_EN=1 after enable (iter=%u)", (unsigned)i);
            return true;
        }
        if ((i & 0x3FFFu) == 0u) {
            (void)port_inb(ACPI_DELAY_PORT);
        }
    }

    kwarn("acpi: SCI_EN stayed 0 after ACPI_ENABLE (SMI_CMD=0x%x), SLP_EN may be ignored",
          (unsigned)smi_cmd);
    return false;
}

/*
 * Copy `len` bytes from a physical address of the ACPI area into `dst`.
 * The window behind acpi_readable is one 2 MiB page at a time, so the copy
 * walks it in chunks that stay inside one window.
 */
static bool acpi_copy_phys(k_u64_t phys, k_u8_t *dst, k_u32_t len)
{
    k_u32_t done = 0u;

    if (dst == NULL || len == 0u) {
        return false;
    }

    while (done < len) {
        k_u64_t addr = phys + (k_u64_t)done;
        const k_u8_t *src = (const k_u8_t *)port_x86_64_acpi_readable(addr);
        k_u64_t page_end;
        k_u32_t chunk;

        if (src == NULL) {
            return false;
        }

        page_end = (addr | 0x1FFFFFull) + 1u;
        chunk = (k_u32_t)(page_end - addr);
        if (chunk > len - done) {
            chunk = len - done;
        }
        memcpy(dst + done, src, chunk);
        done += chunk;
    }

    return true;
}

static const k_u8_t *dsdt(void)
{
    if (!g_dsdt_read) {
        k_u64_t addr = 0u;
        k_u8_t hdr[8];
        k_u32_t length;

        g_dsdt_read = true;
        g_dsdt = NULL;
        g_dsdt_length = 0u;

        if (fadt() == NULL) {
            return NULL;
        }

        if (g_fadt[PORT_X86_64_ACPI_FADT_REVISION] >= PORT_X86_64_ACPI_FADT_X_REVISION &&
            g_fadt_length >= FADT_X_DSDT + 8u) {
            addr = read64(g_fadt, FADT_X_DSDT);
        }
        if (addr == 0u && g_fadt_length >= FADT_DSDT + 4u) {
            k_u32_t addr32;

            memcpy(&addr32, g_fadt + FADT_DSDT, sizeof(addr32));
            addr = addr32;
        }
        if (addr == 0u) {
            kinfo("acpi: the FADT has no DSDT, the \\_S5 type falls back to 5");
            return NULL;
        }

        if (!acpi_copy_phys(addr, hdr, sizeof(hdr))) {
            kwarn("acpi: the DSDT at 0x%x is not readable, the \\_S5 type falls back to 5",
                  (unsigned)addr);
            return NULL;
        }
        if (memcmp(hdr, "DSDT", 4) != 0) {
            kwarn("acpi: the table at 0x%x is not a DSDT, the \\_S5 type falls back to 5",
                  (unsigned)addr);
            return NULL;
        }

        memcpy(&length, hdr + 4u, sizeof(length));
        if (length < 36u) {
            kwarn("acpi: the DSDT at 0x%x is too short, the \\_S5 type falls back to 5",
                  (unsigned)addr);
            return NULL;
        }
        if (length > ACPI_DSDT_MAX) {
            length = ACPI_DSDT_MAX;
        }
        if (!acpi_copy_phys(addr, g_dsdt_copy, length)) {
            kwarn("acpi: the DSDT at 0x%x could not be read, the \\_S5 type falls back to 5",
                  (unsigned)addr);
            return NULL;
        }

        g_dsdt = g_dsdt_copy;
        g_dsdt_length = length;
        kinfo("acpi: the DSDT is %u bytes", (unsigned)length);
    }

    return g_dsdt;
}

int port_x86_64_acpi_off(void)
{
    k_u16_t pm1a = 0u;
    k_u16_t pm1b;

    if (fadt() == NULL) {
        return -1;
    }

    {
        k_u64_t pm1a_address = 0u;
        int pm1a_status =
            port_x86_64_acpi_fadt_pm1_cnt_port(g_fadt, g_fadt_length, false, &pm1a, &pm1a_address);

        if (pm1a_status == PORT_X86_64_ACPI_PM1_NOT_IO) {
            kwarn("acpi: the control block at 0x%x is not an I/O port of this machine",
                  (unsigned)pm1a_address);
            return -1;
        }

        if (pm1a_status == PORT_X86_64_ACPI_PM1_BAD_PORT) {
            kwarn("acpi: the control block at 0x%x is not a port of this machine",
                  (unsigned)pm1a_address);
            return -1;
        }

        /*
         * The block of PM1a of a PC is a port of the ACPI I/O space (0x400
         * and up, an even address of a word). A table that names something
         * else - a firmware of a machine this port does not know, or a walk
         * of a table that was never read - is not a reason to write 16 bits
         * into the port of an interrupt controller: the machine stays on
         * and the person is told.
         */
        if (pm1a_status != PORT_X86_64_ACPI_PM1_OK || pm1a < 0x400u || pm1a > 0xFFFCu ||
            (pm1a & 1u) != 0u) {
            kwarn("acpi: the control block of PM1a is not a port of this machine (0x%x)",
                  (unsigned)pm1a);
            return -1;
        }
    }

    pm1b = 0u;

    {
        k_u16_t pm1b_port = 0u;
        k_u64_t pm1b_address = 0u;
        int pm1b_status = port_x86_64_acpi_fadt_pm1_cnt_port(g_fadt, g_fadt_length, true,
                                                             &pm1b_port, &pm1b_address);

        if (pm1b_status == PORT_X86_64_ACPI_PM1_OK) {
            pm1b = pm1b_port;
        }

        if (pm1b_status == PORT_X86_64_ACPI_PM1_NOT_IO ||
            pm1b_status == PORT_X86_64_ACPI_PM1_BAD_PORT) {
            kwarn("acpi: the control block at 0x%x is not an I/O port of this machine",
                  (unsigned)pm1b_address);
        }

        if (pm1b != 0u && (pm1b < 0x400u || pm1b > 0xFFFCu || (pm1b & 1u) != 0u)) {
            kwarn("acpi: the control block of PM1b is not a port of this machine (0x%x)",
                  (unsigned)pm1b);
            pm1b = 0u;
        }
    }

    {
        struct port_x86_64_acpi_s5 s5pkg;
        const char *source = "default 5";
        k_u8_t typ_a = 5u;
        k_u8_t typ_b = 5u;
        k_u16_t s5a;
        k_u16_t s5b;
        k_u16_t pm1a_before;
        k_u16_t pm1b_before = 0u;
        int attempt;
        const k_u8_t *dt = dsdt();

        if (dt != NULL && port_x86_64_acpi_dsdt_s5(dt, g_dsdt_length, &s5pkg) == 0) {
            typ_a = s5pkg.typ_a;
            typ_b = s5pkg.has_b ? s5pkg.typ_b : s5pkg.typ_a;
            source = "DSDT \\_S5";
        } else {
            typ_b = typ_a;
        }

        pm1a_before = port_inw(pm1a);
        if (pm1b != 0u) {
            pm1b_before = port_inw(pm1b);
        }

        kinfo("acpi: PM1a_CNT port=0x%x value=0x%x (SCI_EN=%u) PM1b_CNT port=0x%x", (unsigned)pm1a,
              (unsigned)pm1a_before, (unsigned)(pm1a_before & PORT_X86_64_ACPI_PM1_SCI_EN),
              (unsigned)pm1b);
        if (pm1b != 0u) {
            kinfo("acpi: PM1b_CNT before=0x%x (SCI_EN=%u)", (unsigned)pm1b_before,
                  (unsigned)(pm1b_before & PORT_X86_64_ACPI_PM1_SCI_EN));
        }
        kinfo("acpi: SMI_CMD=0x%x ACPI_ENABLE=0x%x ACPI_DISABLE=0x%x", (unsigned)fadt_smi_cmd(),
              (unsigned)fadt_acpi_enable(), (unsigned)fadt_acpi_disable());
        kinfo("acpi: SLP_TYP source=%s typ_a=%u typ_b=%u", source, (unsigned)typ_a,
              (unsigned)typ_b);

        (void)acpi_try_enable(pm1a);

        s5a = port_x86_64_acpi_pm1_s5_value_typ(pm1a_before, typ_a);
        s5b = port_x86_64_acpi_pm1_s5_value_typ(pm1b_before, typ_b);

        if (!port_x86_64_acpi_pm1_s5_ok_typ(s5a, typ_a)) {
            kwarn("acpi: the S5 word 0x%x does not name SLP_TYP=%u with SLP_EN", (unsigned)s5a,
                  (unsigned)typ_a);
            return -1;
        }
        if (pm1b != 0u && !port_x86_64_acpi_pm1_s5_ok_typ(s5b, typ_b)) {
            kwarn("acpi: the S5 word 0x%x does not name SLP_TYP=%u with SLP_EN", (unsigned)s5b,
                  (unsigned)typ_b);
            return -1;
        }

        for (attempt = 0; attempt < 3; attempt++) {
            k_u16_t ra;
            k_u16_t rb = 0u;

            kinfo("acpi: S5 write[%d]: PM1a port=0x%x value=0x%x (typ=%u,en=1)", attempt + 1,
                  (unsigned)pm1a, (unsigned)s5a, (unsigned)typ_a);
            port_outw(pm1a, s5a);
            ra = port_inw(pm1a);
            kinfo("acpi: S5 readback[%d]: PM1a=0x%x (SCI_EN=%u)", attempt + 1, (unsigned)ra,
                  (unsigned)(ra & PORT_X86_64_ACPI_PM1_SCI_EN));

            if (pm1b != 0u) {
                kinfo("acpi: S5 write[%d]: PM1b port=0x%x value=0x%x (typ=%u,en=1)", attempt + 1,
                      (unsigned)pm1b, (unsigned)s5b, (unsigned)typ_b);
                port_outw(pm1b, s5b);
                rb = port_inw(pm1b);
                kinfo("acpi: S5 readback[%d]: PM1b=0x%x (SCI_EN=%u)", attempt + 1, (unsigned)rb,
                      (unsigned)(rb & PORT_X86_64_ACPI_PM1_SCI_EN));
            }

            (void)rb;
            acpi_delay();
        }
    }

    /* The machine of a firmware that lied about S5 is still here. */
    return 0;
}

int port_x86_64_acpi_reset(void)
{
    bool wrote = false;

    if (fadt() != NULL && g_fadt_length >= FADT_LENGTH_RESET) {
        k_u8_t space = g_fadt[FADT_RESET_REG];
        k_u64_t address = read64(g_fadt, FADT_RESET_REG + 4u);
        k_u8_t value = g_fadt[FADT_RESET_VALUE];

        if (address != 0u && space == GAS_SPACE_IO && address <= 0xFFFFu) {
            kinfo("acpi: reset by the register of the FADT, the port 0x%x", (unsigned)address);
            port_outb((k_u16_t)address, value);
            wrote = true;
        } else if (address != 0u && space == GAS_SPACE_MEMORY) {
            /*
             * A memory-mapped reset register is a physical address. Writing it
             * through the identity map is only safe when the address is not in
             * RAM the kernel uses: the low gigabyte is identity mapped and
             * writable, so a bad or strange FADT value would corrupt kernel
             * memory. The I/O port case above and the 0xCF9 fallback below
             * cover the machines this port has met; a memory-space register is
             * logged and skipped instead of written blindly.
             */
            kwarn("acpi: the memory reset register at 0x%x is not written through the identity map",
                  (unsigned)address);
        } else if (address != 0u) {
            kwarn("acpi: the reset register at 0x%x is not one this port writes",
                  (unsigned)address);
        }

        acpi_delay();
    }

    /*
     * The reset control port of the chipset: bit 1 is the system reset and
     * bit 2 makes it a full reset of the processor as well. The sequence is
     * the one of the datasheets of the chipsets this port has met.
     */
    kinfo("acpi: reset by the control port 0x%x", (unsigned)RESET_CONTROL_PORT);
    port_outb(RESET_CONTROL_PORT, RESET_CONTROL_SYSTEM);
    port_outb(RESET_CONTROL_PORT, RESET_CONTROL_FULL);
    wrote = true;

    acpi_delay();

    return wrote ? 0 : -1;
}

const char *port_x86_64_acpi_name(void)
{
    return fadt() != NULL ? "acpi" : "none";
}

#define FADT_FIRMWARE_CTRL 36u
#define FADT_X_FIRMWARE_CTRL 132u
#define FACS_SIGNATURE 0x53434146u /* "FACS" */
#define FACS_WAKE_VECTOR 12u
#define FACS_X_WAKE_VECTOR 24u
#define FACS_LENGTH_MIN 64u

k_u32_t port_x86_64_acpi_facs_addr(void)
{
    k_u32_t addr32 = 0u;
    k_u64_t addr64 = 0u;
    const k_u8_t *p;
    k_u32_t sig;

    if (fadt() == NULL) {
        return 0u;
    }

    if (g_fadt_length >= FADT_X_FIRMWARE_CTRL + 8u) {
        addr64 = read64(g_fadt, FADT_X_FIRMWARE_CTRL);
    }
    if (g_fadt_length >= FADT_FIRMWARE_CTRL + 4u) {
        memcpy(&addr32, g_fadt + FADT_FIRMWARE_CTRL, sizeof(addr32));
    }

    if (addr64 != 0u && addr64 < 0x100000000ull) {
        addr32 = (k_u32_t)addr64;
    }
    if (addr32 == 0u) {
        return 0u;
    }

    p = (const k_u8_t *)(uintptr_t)addr32;
    memcpy(&sig, p, sizeof(sig));
    if (sig != FACS_SIGNATURE) {
        return 0u;
    }
    return addr32;
}

int port_x86_64_acpi_set_waking_vector(k_u32_t vector32, k_u64_t vector64)
{
    k_u32_t facs = port_x86_64_acpi_facs_addr();
    volatile k_u8_t *p;
    k_u32_t len = 0;

    if (facs == 0u) {
        return -1;
    }

    p = (volatile k_u8_t *)(uintptr_t)facs;
    memcpy(&len, (const void *)(p + 4u), sizeof(len));
    if (len < FACS_LENGTH_MIN) {
        return -1;
    }

    memcpy((void *)(p + FACS_WAKE_VECTOR), &vector32, sizeof(vector32));
    if (len >= FACS_X_WAKE_VECTOR + 8u) {
        memcpy((void *)(p + FACS_X_WAKE_VECTOR), &vector64, sizeof(vector64));
    }

    return 0;
}

static k_u16_t pm1_evt_en_port(bool pm1b)
{
    k_u32_t evt_off =
        pm1b ? PORT_X86_64_ACPI_FADT_PM1B_EVT_BLK : PORT_X86_64_ACPI_FADT_PM1A_EVT_BLK;
    k_u32_t evt;
    k_u8_t len;

    if (fadt() == NULL) {
        return 0u;
    }
    if (g_fadt_length < evt_off + 4u || g_fadt_length < PORT_X86_64_ACPI_FADT_PM1_EVT_LEN + 1u) {
        return 0u;
    }

    evt = (k_u32_t)read64(g_fadt, evt_off) & 0xFFFFFFFFu;
    len = g_fadt[PORT_X86_64_ACPI_FADT_PM1_EVT_LEN];
    if (evt == 0u || len < 4u) {
        return 0u;
    }

    /* PM1_EN is the second half of the event block. */
    {
        k_u32_t en = evt + (k_u32_t)(len / 2u);
        if (en < 0x400u || en > 0xFFFEu || (en & 1u) != 0u) {
            return 0u;
        }
        return (k_u16_t)en;
    }
}

static k_u16_t pm1_cnt_port(bool pm1b)
{
    k_u16_t port = 0u;
    k_u64_t addr = 0u;
    int st = port_x86_64_acpi_fadt_pm1_cnt_port(g_fadt, g_fadt_length, pm1b, &port, &addr);

    if (st != PORT_X86_64_ACPI_PM1_OK) {
        return 0u;
    }
    if (port < 0x400u || port > 0xFFFCu || (port & 1u) != 0u) {
        return 0u;
    }
    return port;
}

k_u16_t port_x86_64_acpi_pm1a_cnt(void)
{
    if (fadt() == NULL) {
        return 0u;
    }
    return pm1_cnt_port(false);
}

k_u16_t port_x86_64_acpi_pm1b_cnt(void)
{
    if (fadt() == NULL) {
        return 0u;
    }
    return pm1_cnt_port(true);
}

k_u16_t port_x86_64_acpi_pm1a_en(void)
{
    return pm1_evt_en_port(false);
}

k_u16_t port_x86_64_acpi_pm1b_en(void)
{
    return pm1_evt_en_port(true);
}

static void dump_gas(const char *name, k_u32_t offset)
{
    k_u8_t space;
    k_u8_t bit_width;
    k_u8_t bit_offset;
    k_u8_t access;
    k_u64_t address;

    if (g_fadt == NULL || g_fadt_length < offset + PORT_X86_64_ACPI_GAS_LEN) {
        kinfo("acpi: %s: absent", name);
        return;
    }

    space = g_fadt[offset];
    bit_width = g_fadt[offset + 1u];
    bit_offset = g_fadt[offset + 2u];
    access = g_fadt[offset + 3u];
    address = read64(g_fadt, offset + 4u);
    kinfo("acpi: %s: space=%u width=%u bit=%u access=%u addr=0x%x", name, (unsigned)space,
          (unsigned)bit_width, (unsigned)bit_offset, (unsigned)access, (unsigned)address);
}

int port_x86_64_acpi_dump(void)
{
    k_u32_t sci_int = 0u;
    k_u32_t pm1a_evt = 0u;
    k_u32_t pm1b_evt = 0u;
    k_u32_t pm1a_cnt = 0u;
    k_u32_t pm1b_cnt = 0u;
    k_u16_t port = 0u;
    k_u64_t address = 0u;
    int st;

    if (fadt() == NULL) {
        kinfo("acpi: no FADT");
        return -1;
    }

    kinfo("acpi: FADT revision=%u length=%u", (unsigned)g_fadt[PORT_X86_64_ACPI_FADT_REVISION],
          (unsigned)g_fadt_length);

    {
        k_u32_t smi_cmd = fadt_smi_cmd();
        k_u8_t acpi_enable = fadt_acpi_enable();
        k_u8_t acpi_disable = fadt_acpi_disable();
        k_u16_t pm1a_cnt_port = pm1_cnt_port(false);
        k_u16_t pm1b_cnt_port_v = pm1_cnt_port(true);
        k_u16_t pm1a_val = pm1a_cnt_port != 0u ? port_inw(pm1a_cnt_port) : 0u;
        k_u16_t pm1b_val = pm1b_cnt_port_v != 0u ? port_inw(pm1b_cnt_port_v) : 0u;

        kinfo("acpi: SMI_CMD=0x%x ACPI_ENABLE=0x%x ACPI_DISABLE=0x%x", (unsigned)smi_cmd,
              (unsigned)acpi_enable, (unsigned)acpi_disable);
        if (pm1a_cnt_port != 0u) {
            kinfo("acpi: SCI_EN=%u (PM1a_CNT port=0x%x value=0x%x)",
                  (unsigned)(pm1a_val & PORT_X86_64_ACPI_PM1_SCI_EN), (unsigned)pm1a_cnt_port,
                  (unsigned)pm1a_val);
        } else {
            kinfo("acpi: SCI_EN=unknown (PM1a_CNT port unavailable)");
        }
        if (pm1b_cnt_port_v != 0u) {
            kinfo("acpi: PM1b_CNT port=0x%x value=0x%x SCI_EN=%u", (unsigned)pm1b_cnt_port_v,
                  (unsigned)pm1b_val, (unsigned)(pm1b_val & PORT_X86_64_ACPI_PM1_SCI_EN));
        }
    }

    if (g_fadt_length >= 0x30u) {
        k_u16_t sci = 0u;
        memcpy(&sci, g_fadt + 0x2Eu, sizeof(sci));
        sci_int = sci;
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1A_EVT_BLK + 4u) {
        memcpy(&pm1a_evt, g_fadt + PORT_X86_64_ACPI_FADT_PM1A_EVT_BLK, sizeof(pm1a_evt));
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1B_EVT_BLK + 4u) {
        memcpy(&pm1b_evt, g_fadt + PORT_X86_64_ACPI_FADT_PM1B_EVT_BLK, sizeof(pm1b_evt));
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK + 4u) {
        memcpy(&pm1a_cnt, g_fadt + PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK, sizeof(pm1a_cnt));
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1B_CNT_BLK + 4u) {
        memcpy(&pm1b_cnt, g_fadt + PORT_X86_64_ACPI_FADT_PM1B_CNT_BLK, sizeof(pm1b_cnt));
    }

    kinfo("acpi: PM1a_EVT_BLK=0x%x PM1b_EVT_BLK=0x%x", (unsigned)pm1a_evt, (unsigned)pm1b_evt);
    kinfo("acpi: PM1a_CNT_BLK=0x%x (FADT 0x40) PM1b_CNT_BLK=0x%x (FADT 0x44)", (unsigned)pm1a_cnt,
          (unsigned)pm1b_cnt);
    kinfo("acpi: SCI_INT=%u", (unsigned)(sci_int & 0xFFFFu));

    dump_gas("X_PM1a_CNT_BLK", PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK);
    dump_gas("X_PM1b_CNT_BLK", PORT_X86_64_ACPI_FADT_X_PM1B_CNT_BLK);

    {
        k_u8_t gas_space = 0u;
        k_u64_t gas_addr = 0u;
        bool has_gas =
            g_fadt[PORT_X86_64_ACPI_FADT_REVISION] >= PORT_X86_64_ACPI_FADT_X_REVISION &&
            g_fadt_length >= PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK + PORT_X86_64_ACPI_GAS_LEN;
        if (has_gas) {
            gas_space = g_fadt[PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK];
            gas_addr = read64(g_fadt, PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK + 4u);
        }
        st = port_x86_64_acpi_fadt_pm1_cnt_port(g_fadt, g_fadt_length, false, &port, &address);
        if (st == PORT_X86_64_ACPI_PM1_OK) {
            const char *why = "PM1a_CNT_BLK (0x40)";
            struct port_x86_64_acpi_s5 pkg;
            const char *src = "default 5";
            k_u8_t typ = 5u;
            k_u16_t word;
            const k_u8_t *dt = dsdt();

            if (has_gas && gas_space == PORT_X86_64_ACPI_GAS_SPACE_IO && gas_addr != 0u &&
                gas_addr <= 0xFFFFu && (k_u16_t)gas_addr == port) {
                why = "X_PM1a_CNT_BLK GAS";
            }
            kinfo("acpi: S5 port=0x%x (selected, %s)", (unsigned)port, why);

            if (dt != NULL && port_x86_64_acpi_dsdt_s5(dt, g_dsdt_length, &pkg) == 0) {
                typ = pkg.typ_a;
                src = "DSDT \\_S5";
            }
            word = port_x86_64_acpi_pm1_s5_value_typ(0u, typ);
            kinfo("acpi: S5 write: value=0x%x (typ=%u, en=1), %s", (unsigned)word, (unsigned)typ,
                  src);
            kinfo("acpi: SLP_TYP source=%s typ_a=%u", src, (unsigned)typ);
        } else {
            kinfo("acpi: S5 port refused: st=%d addr=0x%x", st, (unsigned)address);
        }
    }

    st = port_x86_64_acpi_fadt_pm1_cnt_port(g_fadt, g_fadt_length, true, &port, &address);
    if (st == PORT_X86_64_ACPI_PM1_OK) {
        kinfo("acpi: PM1b port=0x%x", (unsigned)port);
    } else if (st != PORT_X86_64_ACPI_PM1_ABSENT) {
        kinfo("acpi: PM1b refused: st=%d addr=0x%x", st, (unsigned)address);
    }

    return 0;
}

static int format_gas(char *buf, k_size_t size, int n, const char *name, k_u32_t offset)
{
    k_u8_t space;
    k_u8_t bit_width;
    k_u8_t bit_offset;
    k_u8_t access;
    k_u64_t address;

    if (buf == NULL || size == 0u || (k_size_t)n >= size) {
        return n;
    }

    if (g_fadt == NULL || g_fadt_length < offset + PORT_X86_64_ACPI_GAS_LEN) {
        return n + snprintf(buf + n, size - (k_size_t)n, "%s: absent\n", name);
    }

    space = g_fadt[offset];
    bit_width = g_fadt[offset + 1u];
    bit_offset = g_fadt[offset + 2u];
    access = g_fadt[offset + 3u];
    address = read64(g_fadt, offset + 4u);
    return n + snprintf(buf + n, size - (k_size_t)n,
                        "%s: space=%u width=%u bit=%u access=%u addr=0x%llx\n", name,
                        (unsigned)space, (unsigned)bit_width, (unsigned)bit_offset,
                        (unsigned)access, (unsigned long long)address);
}

const char *port_x86_64_acpi_format(char *buf, k_size_t size)
{
    k_u32_t sci_int = 0u;
    k_u32_t pm1a_evt = 0u;
    k_u32_t pm1b_evt = 0u;
    k_u32_t pm1a_cnt = 0u;
    k_u32_t pm1b_cnt = 0u;
    k_u16_t port = 0u;
    k_u64_t address = 0u;
    int st;
    int n = 0;

    if (buf == NULL || size == 0u) {
        return "";
    }
    buf[0] = '\0';

    if (fadt() == NULL) {
        snprintf(buf, size, "acpi: no FADT\n");
        return buf;
    }

    n += snprintf(buf + n, size - (k_size_t)n, "acpi: FADT revision=%u length=%u\n",
                  (unsigned)g_fadt[PORT_X86_64_ACPI_FADT_REVISION], (unsigned)g_fadt_length);

    {
        k_u32_t smi_cmd = fadt_smi_cmd();
        k_u8_t acpi_enable = fadt_acpi_enable();
        k_u8_t acpi_disable = fadt_acpi_disable();
        k_u16_t pm1a_cnt_port_v = pm1_cnt_port(false);
        k_u16_t pm1b_cnt_port_v = pm1_cnt_port(true);
        k_u16_t pm1a_val = pm1a_cnt_port_v != 0u ? port_inw(pm1a_cnt_port_v) : 0u;
        k_u16_t pm1b_val = pm1b_cnt_port_v != 0u ? port_inw(pm1b_cnt_port_v) : 0u;

        n += snprintf(buf + n, size - (k_size_t)n,
                      "acpi: SMI_CMD=0x%x ACPI_ENABLE=0x%x ACPI_DISABLE=0x%x\n", (unsigned)smi_cmd,
                      (unsigned)acpi_enable, (unsigned)acpi_disable);
        if (pm1a_cnt_port_v != 0u) {
            n += snprintf(buf + n, size - (k_size_t)n,
                          "acpi: SCI_EN=%u (PM1a_CNT port=0x%x value=0x%x)\n",
                          (unsigned)(pm1a_val & PORT_X86_64_ACPI_PM1_SCI_EN),
                          (unsigned)pm1a_cnt_port_v, (unsigned)pm1a_val);
        } else {
            n += snprintf(buf + n, size - (k_size_t)n,
                          "acpi: SCI_EN=unknown (PM1a_CNT port unavailable)\n");
        }
        if (pm1b_cnt_port_v != 0u) {
            n += snprintf(buf + n, size - (k_size_t)n,
                          "acpi: PM1b_CNT port=0x%x value=0x%x SCI_EN=%u\n",
                          (unsigned)pm1b_cnt_port_v, (unsigned)pm1b_val,
                          (unsigned)(pm1b_val & PORT_X86_64_ACPI_PM1_SCI_EN));
        }
    }

    if (g_fadt_length >= 0x30u) {
        k_u16_t sci = 0u;
        memcpy(&sci, g_fadt + 0x2Eu, sizeof(sci));
        sci_int = sci;
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1A_EVT_BLK + 4u) {
        memcpy(&pm1a_evt, g_fadt + PORT_X86_64_ACPI_FADT_PM1A_EVT_BLK, sizeof(pm1a_evt));
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1B_EVT_BLK + 4u) {
        memcpy(&pm1b_evt, g_fadt + PORT_X86_64_ACPI_FADT_PM1B_EVT_BLK, sizeof(pm1b_evt));
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK + 4u) {
        memcpy(&pm1a_cnt, g_fadt + PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK, sizeof(pm1a_cnt));
    }
    if (g_fadt_length >= PORT_X86_64_ACPI_FADT_PM1B_CNT_BLK + 4u) {
        memcpy(&pm1b_cnt, g_fadt + PORT_X86_64_ACPI_FADT_PM1B_CNT_BLK, sizeof(pm1b_cnt));
    }

    n += snprintf(buf + n, size - (k_size_t)n, "acpi: PM1a_EVT_BLK=0x%x PM1b_EVT_BLK=0x%x\n",
                  (unsigned)pm1a_evt, (unsigned)pm1b_evt);
    n += snprintf(buf + n, size - (k_size_t)n,
                  "acpi: PM1a_CNT_BLK=0x%x (FADT 0x40) PM1b_CNT_BLK=0x%x (FADT 0x44)\n",
                  (unsigned)pm1a_cnt, (unsigned)pm1b_cnt);
    n += snprintf(buf + n, size - (k_size_t)n, "acpi: SCI_INT=%u\n", (unsigned)(sci_int & 0xFFFFu));

    n = format_gas(buf, size, n, "acpi: X_PM1a_CNT_BLK", PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK);
    n = format_gas(buf, size, n, "acpi: X_PM1b_CNT_BLK", PORT_X86_64_ACPI_FADT_X_PM1B_CNT_BLK);

    {
        k_u8_t gas_space = 0u;
        k_u64_t gas_addr = 0u;
        bool has_gas =
            g_fadt[PORT_X86_64_ACPI_FADT_REVISION] >= PORT_X86_64_ACPI_FADT_X_REVISION &&
            g_fadt_length >= PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK + PORT_X86_64_ACPI_GAS_LEN;
        if (has_gas) {
            gas_space = g_fadt[PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK];
            gas_addr = read64(g_fadt, PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK + 4u);
        }
        st = port_x86_64_acpi_fadt_pm1_cnt_port(g_fadt, g_fadt_length, false, &port, &address);
        if (st == PORT_X86_64_ACPI_PM1_OK) {
            const char *why = "PM1a_CNT_BLK (0x40)";
            if (has_gas && gas_space == PORT_X86_64_ACPI_GAS_SPACE_IO && gas_addr != 0u &&
                gas_addr <= 0xFFFFu && (k_u16_t)gas_addr == port) {
                why = "X_PM1a_CNT_BLK GAS";
            }
            n += snprintf(buf + n, size - (k_size_t)n, "acpi: S5 port=0x%x (selected, %s)\n",
                          (unsigned)port, why);

            /*
             * What the machine would be switched off with, printed here and
             * not only on the way out: a person can read it before the machine
             * leaves, and a wrong type is a number on the screen instead of a
             * line lost in the last second of a serial log.
             */
            {
                struct port_x86_64_acpi_s5 pkg;
                const char *src = "default 5";
                k_u8_t typ = 5u;
                k_u16_t word;
                const k_u8_t *dt = dsdt();

                if (dt != NULL && port_x86_64_acpi_dsdt_s5(dt, g_dsdt_length, &pkg) == 0) {
                    typ = pkg.typ_a;
                    src = "DSDT \\_S5";
                }
                word = port_x86_64_acpi_pm1_s5_value_typ(0u, typ);
                n += snprintf(buf + n, size - (k_size_t)n,
                              "acpi: S5 write: value=0x%x (typ=%u, en=1), %s\n", (unsigned)word,
                              (unsigned)typ, src);
            }
        } else {
            n += snprintf(buf + n, size - (k_size_t)n, "acpi: S5 port refused: st=%d addr=0x%llx\n",
                          st, (unsigned long long)address);
        }
    }

    st = port_x86_64_acpi_fadt_pm1_cnt_port(g_fadt, g_fadt_length, true, &port, &address);
    if (st == PORT_X86_64_ACPI_PM1_OK) {
        n += snprintf(buf + n, size - (k_size_t)n, "acpi: PM1b port=0x%x\n", (unsigned)port);
    } else if (st != PORT_X86_64_ACPI_PM1_ABSENT) {
        n += snprintf(buf + n, size - (k_size_t)n, "acpi: PM1b refused: st=%d addr=0x%llx\n", st,
                      (unsigned long long)address);
    }

    (void)n;
    return buf;
}

int port_x86_64_acpi_s3_sleep_types(k_u8_t *typ_a, k_u8_t *typ_b, bool *has_b)
{
    struct port_x86_64_acpi_s5 pkg;
    const k_u8_t *dt = dsdt();

    if (typ_a != NULL) {
        *typ_a = 0u;
    }
    if (typ_b != NULL) {
        *typ_b = 0u;
    }
    if (has_b != NULL) {
        *has_b = false;
    }

    if (dt == NULL || port_x86_64_acpi_dsdt_s3(dt, g_dsdt_length, &pkg) != 0) {
        return -1;
    }

    if (typ_a != NULL) {
        *typ_a = pkg.typ_a;
    }
    if (typ_b != NULL) {
        *typ_b = pkg.typ_b;
    }
    if (has_b != NULL) {
        *has_b = pkg.has_b;
    }

    return 0;
}
