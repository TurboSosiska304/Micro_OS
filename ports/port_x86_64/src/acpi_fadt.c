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

k_u16_t port_x86_64_acpi_pm1_s5_value_typ(k_u16_t current, k_u8_t typ)
{
    k_u16_t value = (k_u16_t)(current & (k_u16_t) ~(PORT_X86_64_ACPI_PM1_SLP_TYP_MASK |
                                                    PORT_X86_64_ACPI_PM1_SLP_EN));

    value = (k_u16_t)(value | (k_u16_t)(((k_u16_t)typ & 0x7u) << 10) | PORT_X86_64_ACPI_PM1_SLP_EN);
    return value;
}

bool port_x86_64_acpi_pm1_s5_ok_typ(k_u16_t value, k_u8_t typ)
{
    k_u16_t want = (k_u16_t)(((k_u16_t)typ & 0x7u) << 10);

    return (value & PORT_X86_64_ACPI_PM1_SLP_TYP_MASK) == want &&
           (value & PORT_X86_64_ACPI_PM1_SLP_EN) != 0u;
}

/*
 * The length of an AML PkgLength field. The encoding is the one of ACPI:
 * bits 6-7 of the first byte name how many bytes follow, and the length is
 * the value those bytes and the low bits of the first byte form. The total
 * number of bytes consumed is returned in *consumed (1..4); 0 on a broken
 * encoding.
 */
static k_u32_t aml_pkg_length(const k_u8_t *p, k_u32_t remain, k_u32_t *consumed)
{
    k_u8_t lead;
    k_u32_t follow;
    k_u32_t length;
    k_u32_t i;

    if (consumed != NULL) {
        *consumed = 0u;
    }
    if (p == NULL || remain == 0u) {
        return 0u;
    }

    lead = p[0];
    follow = (k_u32_t)((lead >> 6) & 0x3u);
    if (follow + 1u > remain) {
        return 0u;
    }

    if (follow == 0u) {
        length = (k_u32_t)(lead & 0x3Fu);
    } else {
        length = (k_u32_t)(lead & 0x0Fu);
        for (i = 0u; i < follow; i++) {
            length |= (k_u32_t)p[1u + i] << (4u + i * 8u);
        }
    }

    if (consumed != NULL) {
        *consumed = follow + 1u;
    }
    return length;
}

/*
 * One integer element of an AML package: ZeroOp, OneOp, OnesOp, Byte/Word/
 * DWord/QWord const. Returns 0 and writes *value on success, -1 when the
 * element is not an integer this parser reads. *consumed is the bytes used.
 */
static int aml_pkg_integer(const k_u8_t *p, k_u32_t remain, k_u64_t *value, k_u32_t *consumed)
{
    if (consumed != NULL) {
        *consumed = 0u;
    }
    if (p == NULL || remain == 0u || value == NULL) {
        return -1;
    }

    switch (p[0]) {
    case 0x00u: /* ZeroOp */
        *value = 0u;
        if (consumed != NULL) {
            *consumed = 1u;
        }
        return 0;
    case 0x01u: /* OneOp */
        *value = 1u;
        if (consumed != NULL) {
            *consumed = 1u;
        }
        return 0;
    case 0xFFu: /* OnesOp */
        *value = 0xFFFFFFFFFFFFFFFFull;
        if (consumed != NULL) {
            *consumed = 1u;
        }
        return 0;
    case 0x0Au: /* ByteConst */
        if (remain < 2u) {
            return -1;
        }
        *value = p[1];
        if (consumed != NULL) {
            *consumed = 2u;
        }
        return 0;
    case 0x0Bu: /* WordConst */
        if (remain < 3u) {
            return -1;
        }
        *value = (k_u64_t)p[1] | ((k_u64_t)p[2] << 8);
        if (consumed != NULL) {
            *consumed = 3u;
        }
        return 0;
    case 0x0Cu: /* DWordConst */
        if (remain < 5u) {
            return -1;
        }
        *value =
            (k_u64_t)p[1] | ((k_u64_t)p[2] << 8) | ((k_u64_t)p[3] << 16) | ((k_u64_t)p[4] << 24);
        if (consumed != NULL) {
            *consumed = 5u;
        }
        return 0;
    case 0x0Eu: /* QWordConst */
        if (remain < 9u) {
            return -1;
        }
        {
            k_u32_t i;
            k_u64_t v = 0u;

            for (i = 0u; i < 8u; i++) {
                v |= (k_u64_t)p[1u + i] << (i * 8u);
            }
            *value = v;
        }
        if (consumed != NULL) {
            *consumed = 9u;
        }
        return 0;
    default:
        return -1;
    }
}

int port_x86_64_acpi_dsdt_s5(const k_u8_t *dsdt, k_u32_t length, struct port_x86_64_acpi_s5 *out)
{
    static const k_u8_t name[4] = {0x5Fu, 0x53u, 0x35u, 0x5Fu}; /* "_S5_" */
    k_u32_t i;

    if (out == NULL) {
        return -1;
    }
    out->typ_a = 0u;
    out->typ_b = 0u;
    out->has_b = false;

    if (dsdt == NULL || length < 8u) {
        return -1;
    }

    for (i = 0u; i + 4u <= length; i++) {
        k_u32_t name_at;
        k_u32_t pkg_at;
        k_u32_t pkg_len_bytes;
        k_u32_t pkg_len;
        k_u32_t pkg_end;
        k_u32_t elem_at;
        k_u32_t consumed;
        k_u64_t val_a;
        k_u64_t val_b;

        if (memcmp(dsdt + i, name, 4u) != 0) {
            continue;
        }

        /* The name must be the object of a NameOp: 08 "_S5_" or 08 \ "_S5_". */
        name_at = i;
        if (i >= 1u && dsdt[i - 1u] == 0x08u) {
            /* NameOp NameSeg */
        } else if (i >= 2u && dsdt[i - 1u] == 0x5Cu && dsdt[i - 2u] == 0x08u) {
            /* NameOp RootChar NameSeg */
        } else {
            continue;
        }

        pkg_at = name_at + 4u;
        if (pkg_at >= length || dsdt[pkg_at] != 0x12u) {
            continue;
        }

        /* PackageOp PkgLength NumElements ... */
        if (pkg_at + 2u > length) {
            continue;
        }
        pkg_len = aml_pkg_length(dsdt + pkg_at + 1u, length - (pkg_at + 1u), &pkg_len_bytes);
        if (pkg_len_bytes == 0u || pkg_len < pkg_len_bytes + 2u) {
            continue;
        }
        pkg_end = pkg_at + 1u + pkg_len;
        if (pkg_end > length) {
            pkg_end = length;
        }

        /* Skip PkgLength and NumElements (one byte). */
        elem_at = pkg_at + 1u + pkg_len_bytes + 1u;
        if (elem_at >= pkg_end) {
            continue;
        }

        if (aml_pkg_integer(dsdt + elem_at, pkg_end - elem_at, &val_a, &consumed) != 0) {
            continue;
        }
        if (val_a > 7u) {
            return -1;
        }
        out->typ_a = (k_u8_t)val_a;

        elem_at += consumed;
        if (elem_at < pkg_end &&
            aml_pkg_integer(dsdt + elem_at, pkg_end - elem_at, &val_b, &consumed) == 0 &&
            val_b <= 7u) {
            out->typ_b = (k_u8_t)val_b;
            out->has_b = true;
        }

        return 0;
    }

    return -1;
}

int port_x86_64_acpi_dsdt_s3(const k_u8_t *dsdt, k_u32_t length, struct port_x86_64_acpi_s5 *out)
{
    static const k_u8_t name[4] = {0x5Fu, 0x53u, 0x33u, 0x5Fu}; /* "_S3_" */
    k_u32_t i;

    if (out == NULL) {
        return -1;
    }
    out->typ_a = 0u;
    out->typ_b = 0u;
    out->has_b = false;

    if (dsdt == NULL || length < 8u) {
        return -1;
    }

    for (i = 0u; i + 4u <= length; i++) {
        k_u32_t name_at;
        k_u32_t pkg_at;
        k_u32_t pkg_len_bytes;
        k_u32_t pkg_len;
        k_u32_t pkg_end;
        k_u32_t elem_at;
        k_u32_t consumed;
        k_u64_t val_a;
        k_u64_t val_b;

        if (memcmp(dsdt + i, name, 4u) != 0) {
            continue;
        }

        /* The name must be the object of a NameOp: 08 "_S5_" or 08 \ "_S5_". */
        name_at = i;
        if (i >= 1u && dsdt[i - 1u] == 0x08u) {
            /* NameOp NameSeg */
        } else if (i >= 2u && dsdt[i - 1u] == 0x5Cu && dsdt[i - 2u] == 0x08u) {
            /* NameOp RootChar NameSeg */
        } else {
            continue;
        }

        pkg_at = name_at + 4u;
        if (pkg_at >= length || dsdt[pkg_at] != 0x12u) {
            continue;
        }

        /* PackageOp PkgLength NumElements ... */
        if (pkg_at + 2u > length) {
            continue;
        }
        pkg_len = aml_pkg_length(dsdt + pkg_at + 1u, length - (pkg_at + 1u), &pkg_len_bytes);
        if (pkg_len_bytes == 0u || pkg_len < pkg_len_bytes + 2u) {
            continue;
        }
        pkg_end = pkg_at + 1u + pkg_len;
        if (pkg_end > length) {
            pkg_end = length;
        }

        /* Skip PkgLength and NumElements (one byte). */
        elem_at = pkg_at + 1u + pkg_len_bytes + 1u;
        if (elem_at >= pkg_end) {
            continue;
        }

        if (aml_pkg_integer(dsdt + elem_at, pkg_end - elem_at, &val_a, &consumed) != 0) {
            continue;
        }
        if (val_a > 7u) {
            return -1;
        }
        out->typ_a = (k_u8_t)val_a;

        elem_at += consumed;
        if (elem_at < pkg_end &&
            aml_pkg_integer(dsdt + elem_at, pkg_end - elem_at, &val_b, &consumed) == 0 &&
            val_b <= 7u) {
            out->typ_b = (k_u8_t)val_b;
            out->has_b = true;
        }

        return 0;
    }

    return -1;
}
