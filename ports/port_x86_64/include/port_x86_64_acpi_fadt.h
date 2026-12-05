/*
 * Micro OS — the FADT of ACPI, parsed pure (ports/port_x86_64).
 *
 * The parsing of the fixed ACPI description table is separated from the
 * hardware so the host test and the machine run the same code. Nothing here
 * touches a port: the caller reads the table and writes the port.
 *
 * The layout is the specification (ACPI 6.x, table 5.9 / EDK2 Acpi60.h),
 * little-endian, after the 36-byte common header:
 *
 *   0x40  PM1a_CNT_BLK    UINT32   the control block of PM1a, an I/O port
 *   0x44  PM1b_CNT_BLK    UINT32   the same of PM1b, 0 when there is none
 *   0xAC  X_PM1a_CNT_BLK  GAS(12)  the 64-bit form, ACPI 2.0 and later
 *   0xB8  X_PM1b_CNT_BLK  GAS(12)  the same of PM1b
 *
 * A GAS is twelve bytes: address space id, register width, register bit
 * offset, access size, then a 64-bit address. The extended X_* field is
 * used when the revision is at least 2, the table is long enough and the
 * GAS is not all zero; otherwise the 32-bit field of the old body. Before
 * a write the block is checked to be truly an I/O port: address space id
 * 1 and an address that fits a 16-bit port. A block that is named but is
 * not an I/O port is a refusal with the number, not a fallback write.
 *
 * The sleep request of S5 on the PM1a control block: SLP_TYP, the sleep
 * type, in bits 10-12 (S5 is 5), SLP_EN, the sleep enable, in bit 13.
 */
#ifndef MICRO_OS_PORT_X86_64_ACPI_FADT_H
#define MICRO_OS_PORT_X86_64_ACPI_FADT_H

#include <stdbool.h>

#include "kernel/types.h"

/* The fields read, offsets in the table. */
#define PORT_X86_64_ACPI_FADT_REVISION 0x08u
#define PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK 0x40u
#define PORT_X86_64_ACPI_FADT_PM1B_CNT_BLK 0x44u
#define PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK 0xACu
#define PORT_X86_64_ACPI_FADT_X_PM1B_CNT_BLK 0xB8u

/* The FADT revision at which the extended X_* GAS fields exist. */
#define PORT_X86_64_ACPI_FADT_X_REVISION 2u

/* The address space id of a GAS: 0 memory, 1 I/O port. */
#define PORT_X86_64_ACPI_GAS_SPACE_IO 1u

/* The length of a GAS. */
#define PORT_X86_64_ACPI_GAS_LEN 12u

/* SMI command port and the values that switch the chipset mode (ACPI 6.x, 5.2.9). */
#define PORT_X86_64_ACPI_FADT_SMI_CMD 0x30u
#define PORT_X86_64_ACPI_FADT_ACPI_ENABLE 0x34u
#define PORT_X86_64_ACPI_FADT_ACPI_DISABLE 0x35u
#define PORT_X86_64_ACPI_FADT_PM1_CNT_LEN 0x59u

/* SCI_EN: bit 0 of PM1a_CNT / PM1b_CNT. When 0 the chipset is in legacy mode. */
#define PORT_X86_64_ACPI_PM1_SCI_EN 0x0001u

/* The result of reading a control block. */
enum port_x86_64_acpi_pm1 {
    PORT_X86_64_ACPI_PM1_OK = 0,  /* a 16-bit I/O port, in *port_out */
    PORT_X86_64_ACPI_PM1_ABSENT,  /* no block: table too short or zero */
    PORT_X86_64_ACPI_PM1_NOT_IO,  /* named, but address space id is not 1 */
    PORT_X86_64_ACPI_PM1_BAD_PORT /* an I/O block at an address that is not a port */
};

/*
 * The control block of PM1a (or PM1b when `pm1b`), as a 16-bit I/O port.
 * On anything but PORT_X86_64_ACPI_PM1_OK *port_out is 0; on
 * NOT_IO/BAD_PORT *address_out (when not NULL) is the number that was
 * named, for the refusal. `fadt` is the whole table, `length` its length
 * from the header; NULL is PORT_X86_64_ACPI_PM1_ABSENT.
 */
int port_x86_64_acpi_fadt_pm1_cnt_port(const k_u8_t *fadt, k_u32_t length, bool pm1b,
                                       k_u16_t *port_out, k_u64_t *address_out);

/* The sleep type, in bits 10-12 of the PM1 control register. */
#define PORT_X86_64_ACPI_PM1_SLP_TYP_MASK (0x7u << 10)
#define PORT_X86_64_ACPI_PM1_SLP_TYP_S3 (3u << 10)
#define PORT_X86_64_ACPI_PM1_SLP_TYP_S5 (5u << 10)
/* The sleep enable, bit 13. */
#define PORT_X86_64_ACPI_PM1_SLP_EN (1u << 13)

/* PM1 event block: status at base, enable at base + PM1_EVT_LEN/2. */
#define PORT_X86_64_ACPI_FADT_PM1A_EVT_BLK 0x38u
#define PORT_X86_64_ACPI_FADT_PM1B_EVT_BLK 0x3Cu
#define PORT_X86_64_ACPI_FADT_PM1_EVT_LEN 0x58u
#define PORT_X86_64_ACPI_PM1_RTC_EN (1u << 10)
#define PORT_X86_64_ACPI_PM1_RTC_STS (1u << 10)

/*
 * The word to write to a PM1 control block for S5: keep what `current`
 * has, clear SLP_TYP and SLP_EN, set SLP_TYP=S5 (5, bits 10-12) and
 * SLP_EN (bit 13). Everything else is left as it was.
 */
k_u16_t port_x86_64_acpi_pm1_s5_value(k_u16_t current);

/*
 * True when `value` names S5 in SLP_TYP (5, bits 10-12) and sets SLP_EN
 * (bit 13): the check made before the word is written.
 */
bool port_x86_64_acpi_pm1_s5_ok(k_u16_t value);

/* S3 sleep request: SLP_TYP=3, SLP_EN. */
k_u16_t port_x86_64_acpi_pm1_s3_value(k_u16_t current);
bool port_x86_64_acpi_pm1_s3_ok(k_u16_t value);

/* The SLP_TYP values read from the \_S5_ package of the DSDT. */
struct port_x86_64_acpi_s5 {
    k_u8_t typ_a; /* SLP_TYPa, bits 10-12 of PM1a_CNT */
    k_u8_t typ_b; /* SLP_TYPb, bits 10-12 of PM1b_CNT */
    bool has_b;   /* a second element was present */
};

/*
 * Find the \_S5_ package in the AML of a DSDT and read the SLP_TYP values.
 * Returns 0 and fills *out on success, -1 when \_S5_ is absent or the
 * package cannot be read. Only the first two integer elements are read;
 * SLP_TYP is 3 bits (0-7) and a larger value is refused.
 */
int port_x86_64_acpi_dsdt_s5(const k_u8_t *dsdt, k_u32_t length, struct port_x86_64_acpi_s5 *out);

/* Find the \_S3_ package in the AML of a DSDT and read the SLP_TYP values. */
int port_x86_64_acpi_dsdt_s3(const k_u8_t *dsdt, k_u32_t length, struct port_x86_64_acpi_s5 *out);

/*
 * The word to write to a PM1 control block for S5 with a given SLP_TYP
 * (0-7, bits 10-12) and SLP_EN (bit 13). Other bits of `current` are kept.
 */
k_u16_t port_x86_64_acpi_pm1_s5_value_typ(k_u16_t current, k_u8_t typ);

/* True when `value` names `typ` in SLP_TYP and sets SLP_EN. */
bool port_x86_64_acpi_pm1_s5_ok_typ(k_u16_t value, k_u8_t typ);

#endif /* MICRO_OS_PORT_X86_64_ACPI_FADT_H */
