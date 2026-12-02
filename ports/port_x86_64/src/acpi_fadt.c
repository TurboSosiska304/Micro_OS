/*
 * Micro OS — the FADT of ACPI, parsed pure (ports/port_x86_64).
 *
 * No hardware is touched: the table is handed in as bytes and a control
 * block comes back as a 16-bit I/O port. See port_x86_64_acpi_fadt.h for
 * the layout and the checks. The offsets are the specification; the bug
 * this file was written against read the extended X_* GAS one byte early,
 * which slid the 64-bit address one byte and read it as a memory address.
 */
#include "port_x86_64_acpi_fadt.h"

#include <string.h>

static k_u32_t read32(const k_u8_t *table, k_u32_t offset)
{
    k_u32_t value;

    memcpy(&value, table + offset, sizeof(value));
    return value;
}

static k_u64_t read64(const k_u8_t *table, k_u32_t offset)
{
    k_u64_t value;

    memcpy(&value, table + offset, sizeof(value));
    return value;
}

static bool gas_is_zero(const k_u8_t *gas)
{
    k_u32_t i;

    for (i = 0; i < PORT_X86_64_ACPI_GAS_LEN; i++) {
        if (gas[i] != 0u) {
            return false;
        }
    }

    return true;
}

static int as_port(k_u64_t address, k_u16_t *port_out, k_u64_t *address_out)
{
    if (address_out != NULL) {
        *address_out = address;
    }

    if (address == 0u) {
        return PORT_X86_64_ACPI_PM1_BAD_PORT;
    }

    if (address > 0xFFFFu) {
        return PORT_X86_64_ACPI_PM1_BAD_PORT;
    }

    if (port_out != NULL) {
        *port_out = (k_u16_t)address;
    }

    return PORT_X86_64_ACPI_PM1_OK;
}

int port_x86_64_acpi_fadt_pm1_cnt_port(const k_u8_t *fadt, k_u32_t length, bool pm1b,
                                       k_u16_t *port_out, k_u64_t *address_out)
{
    k_u32_t old_offset =
        pm1b ? PORT_X86_64_ACPI_FADT_PM1B_CNT_BLK : PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK;
    k_u32_t gas_offset =
        pm1b ? PORT_X86_64_ACPI_FADT_X_PM1B_CNT_BLK : PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK;
    k_u64_t address;
    k_u32_t port;

    if (port_out != NULL) {
        *port_out = 0u;
    }
    if (address_out != NULL) {
        *address_out = 0u;
    }

    if (fadt == NULL) {
        return PORT_X86_64_ACPI_PM1_ABSENT;
    }

    /*
     * The extended GAS of ACPI 2.0 and later, when the table has revision
     * at least 2, is long enough and the GAS names a real I/O port: address
     * space id 1 and a non-zero 16-bit address. Otherwise the 32-bit field
     * of the old body is taken - a zeroed GAS, a memory address space or an
     * address that is not a port of this machine is not a reason to refuse
     * the field the firmware has always had.
     */
    if (fadt[PORT_X86_64_ACPI_FADT_REVISION] >= PORT_X86_64_ACPI_FADT_X_REVISION &&
        length >= gas_offset + PORT_X86_64_ACPI_GAS_LEN && !gas_is_zero(fadt + gas_offset)) {

        k_u8_t space = fadt[gas_offset];

        address = read64(fadt, gas_offset + 4u);

        if (space == PORT_X86_64_ACPI_GAS_SPACE_IO && address != 0u && address <= 0xFFFFu) {
            return as_port(address, port_out, address_out);
        }

        /* A GAS that is not a usable I/O port falls back to the 32-bit field. */
    }

    /* The 32-bit field of the old body, an I/O port, 0 when there is none. */
    if (length < old_offset + 4u) {
        return PORT_X86_64_ACPI_PM1_ABSENT;
    }

    port = read32(fadt, old_offset);

    if (port == 0u) {
        return PORT_X86_64_ACPI_PM1_ABSENT;
    }

    return as_port((k_u64_t)port, port_out, address_out);
}

k_u16_t port_x86_64_acpi_pm1_s5_value(k_u16_t current)
{
    k_u16_t value = (k_u16_t)(current & (k_u16_t) ~(PORT_X86_64_ACPI_PM1_SLP_TYP_MASK |
                                                    PORT_X86_64_ACPI_PM1_SLP_EN));

    value = (k_u16_t)(value | PORT_X86_64_ACPI_PM1_SLP_TYP_S5 | PORT_X86_64_ACPI_PM1_SLP_EN);

    return value;
}

bool port_x86_64_acpi_pm1_s5_ok(k_u16_t value)
{
    return (value & PORT_X86_64_ACPI_PM1_SLP_TYP_MASK) == PORT_X86_64_ACPI_PM1_SLP_TYP_S5 &&
           (value & PORT_X86_64_ACPI_PM1_SLP_EN) != 0u;
}

k_u16_t port_x86_64_acpi_pm1_s3_value(k_u16_t current)
{
    k_u16_t value = (k_u16_t)(current & (k_u16_t) ~(PORT_X86_64_ACPI_PM1_SLP_TYP_MASK |
                                                    PORT_X86_64_ACPI_PM1_SLP_EN));

    value = (k_u16_t)(value | PORT_X86_64_ACPI_PM1_SLP_TYP_S3 | PORT_X86_64_ACPI_PM1_SLP_EN);

    return value;
}

bool port_x86_64_acpi_pm1_s3_ok(k_u16_t value)
{
    return (value & PORT_X86_64_ACPI_PM1_SLP_TYP_MASK) == PORT_X86_64_ACPI_PM1_SLP_TYP_S3 &&
           (value & PORT_X86_64_ACPI_PM1_SLP_EN) != 0u;
}
