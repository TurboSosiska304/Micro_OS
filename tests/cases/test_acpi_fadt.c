/*
 * Micro OS — the FADT of ACPI, parsed pure (port_x86_64_acpi_fadt).
 *
 * A revision-1 FADT has no extended fields: the control block of PM1a is
 * the 32-bit PM1a_CNT_BLK at 0x40. A revision-3 FADT of ACPI 2.0+ has
 * X_PM1a_CNT_BLK, a GAS at 0xAC; a non-zero GAS wins over the 32-bit
 * field, and it must name an I/O port (address space id 1) or the block
 * is refused with the number. S5 on the PM1a control block is SLP_TYP=5
 * in bits 10-12 with SLP_EN in bit 13.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <stdio.h>
#include <string.h>

#include "port_x86_64_acpi_fadt.h"

#define FADT_REV1_LEN 116u /* ACPI 1.0, ends at FLAGS */
#define FADT_REV3_LEN 244u /* ACPI 3.0 with the extended fields */

#define PM1_PORT 0x1804u

static void put32(k_u8_t *table, k_u32_t offset, k_u32_t value)
{
    table[offset] = (k_u8_t)(value & 0xFFu);
    table[offset + 1u] = (k_u8_t)((value >> 8) & 0xFFu);
    table[offset + 2u] = (k_u8_t)((value >> 16) & 0xFFu);
    table[offset + 3u] = (k_u8_t)((value >> 24) & 0xFFu);
}

static void put64(k_u8_t *table, k_u32_t offset, k_u64_t value)
{
    k_u32_t i;

    for (i = 0; i < 8u; i++) {
        table[offset + i] = (k_u8_t)((value >> (8u * i)) & 0xFFu);
    }
}

/* A revision-1 FADT (no extended fields) with a PM1a control port. */
static void make_rev1(k_u8_t *table, k_u32_t length, k_u16_t pm1a_port, k_u16_t pm1b_port)
{
    k_u32_t i;

    for (i = 0; i < length; i++) {
        table[i] = 0u;
    }

    table[PORT_X86_64_ACPI_FADT_REVISION] = 1u;
    put32(table, PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK, pm1a_port);
    put32(table, PORT_X86_64_ACPI_FADT_PM1B_CNT_BLK, pm1b_port);
    put32(table, 0x04u, length); /* Length in the header */
}

/* A revision-3 FADT with a 12-byte GAS at `gas_offset`. */
static void make_gas(k_u8_t *table, k_u32_t gas_offset, k_u8_t space, k_u64_t address)
{
    table[gas_offset] = space;    /* address space id */
    table[gas_offset + 1u] = 16u; /* register bit width */
    table[gas_offset + 2u] = 0u;  /* register bit offset */
    table[gas_offset + 3u] = 2u;  /* access size: word */
    put64(table, gas_offset + 4u, address);
}

/* A revision-3 FADT with the 32-bit field set and an extended GAS. */
static void make_rev3(k_u8_t *table, k_u32_t length, k_u16_t pm1a_port32, k_u8_t space,
                      k_u64_t gas_address)
{
    k_u32_t i;

    for (i = 0; i < length; i++) {
        table[i] = 0u;
    }

    table[PORT_X86_64_ACPI_FADT_REVISION] = 3u;
    put32(table, 0x04u, length);
    put32(table, PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK, pm1a_port32);
    make_gas(table, PORT_X86_64_ACPI_FADT_X_PM1A_CNT_BLK, space, gas_address);
}

void test_acpi_fadt(void)
{
    k_u8_t table[FADT_REV3_LEN];
    k_u16_t port = 0xFFFFu;
    k_u64_t address = 0u;
    int status;
    k_u16_t s5;

    /* --- revision 1: no GAS, the 32-bit PM1a_CNT_BLK at 0x40 ----------- */
    make_rev1(table, FADT_REV1_LEN, PM1_PORT, 0u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV1_LEN, false, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_OK);
    KT_CHECK_INT_EQ(port, PM1_PORT);

    /* PM1b at 0x44 when it exists, absent when zero. */
    make_rev1(table, FADT_REV1_LEN, PM1_PORT, 0x1808u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV1_LEN, true, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_OK);
    KT_CHECK_INT_EQ(port, 0x1808u);

    make_rev1(table, FADT_REV1_LEN, PM1_PORT, 0u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV1_LEN, true, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_ABSENT);

    /* --- revision 3: a non-zero X_PM1a_CNT_BLK GAS wins (0xAC) --------- */
    make_rev3(table, FADT_REV3_LEN, 0x604u /* a different 32-bit field */,
              PORT_X86_64_ACPI_GAS_SPACE_IO, PM1_PORT);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV3_LEN, false, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_OK);
    KT_CHECK_INT_EQ(port, PM1_PORT); /* the GAS, not the 32-bit 0x604 */
    KT_CHECK_INT_EQ(address, PM1_PORT);

    /* A revision-3 FADT with an all-zero GAS falls back to 0x40. */
    {
        k_u32_t i;
        k_u8_t t[FADT_REV3_LEN];

        for (i = 0; i < FADT_REV3_LEN; i++) {
            t[i] = 0u;
        }
        t[PORT_X86_64_ACPI_FADT_REVISION] = 3u;
        put32(t, PORT_X86_64_ACPI_FADT_PM1A_CNT_BLK, PM1_PORT);
        status = port_x86_64_acpi_fadt_pm1_cnt_port(t, FADT_REV3_LEN, false, &port, &address);
        KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_OK);
        KT_CHECK_INT_EQ(port, PM1_PORT);
    }

    /* --- invalid GAS: memory space falls back to 32-bit; 0x0 => refusal --- */
    make_rev3(table, FADT_REV3_LEN, 0u /* no 32-bit fallback */, 0u /* GAS_SPACE_MEMORY */,
              0xFED00000u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV3_LEN, false, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_ABSENT);
    KT_CHECK_INT_EQ(port, 0u);

    /* A memory-space GAS with a valid 32-bit field falls back to 0x40. */
    make_rev3(table, FADT_REV3_LEN, PM1_PORT, 0u /* GAS_SPACE_MEMORY */, 0xFED00000u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV3_LEN, false, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_OK);
    KT_CHECK_INT_EQ(port, PM1_PORT);

    /* An I/O GAS with address 0 is invalid: fall back to 0x40. */
    make_rev3(table, FADT_REV3_LEN, PM1_PORT, PORT_X86_64_ACPI_GAS_SPACE_IO, 0u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV3_LEN, false, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_OK);
    KT_CHECK_INT_EQ(port, PM1_PORT);

    /* An I/O GAS with address 0 and no 32-bit field is a refusal. */
    make_rev3(table, FADT_REV3_LEN, 0u, PORT_X86_64_ACPI_GAS_SPACE_IO, 0u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV3_LEN, false, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_ABSENT);
    KT_CHECK_INT_EQ(port, 0u);

    /* --- an I/O block at an address that is not a 16-bit port ---------- */
    make_rev3(table, FADT_REV3_LEN, 0u, PORT_X86_64_ACPI_GAS_SPACE_IO, 0x10000u);
    status = port_x86_64_acpi_fadt_pm1_cnt_port(table, FADT_REV3_LEN, false, &port, &address);
    KT_CHECK_INT_EQ(status, PORT_X86_64_ACPI_PM1_ABSENT);

    /* --- S5: SLP_TYP=5 in bits 10-12, SLP_EN in bit 13 ----------------- */
    s5 = port_x86_64_acpi_pm1_s5_value(0u);
    KT_CHECK(port_x86_64_acpi_pm1_s5_ok(s5));
    KT_CHECK_INT_EQ((s5 & PORT_X86_64_ACPI_PM1_SLP_TYP_MASK) >> 10, 5u);
    KT_CHECK((s5 & PORT_X86_64_ACPI_PM1_SLP_EN) != 0u);
    KT_CHECK_INT_EQ(s5, PORT_X86_64_ACPI_PM1_SLP_TYP_S5 | PORT_X86_64_ACPI_PM1_SLP_EN);

    /* SLP_TYP set to something other than S5, or no SLP_EN, is not ok. */
    KT_CHECK(!port_x86_64_acpi_pm1_s5_ok(PORT_X86_64_ACPI_PM1_SLP_EN));     /* SLP_TYP=0 */
    KT_CHECK(!port_x86_64_acpi_pm1_s5_ok(PORT_X86_64_ACPI_PM1_SLP_TYP_S5)); /* no SLP_EN */
    KT_CHECK(!port_x86_64_acpi_pm1_s5_ok((4u << 10) | PORT_X86_64_ACPI_PM1_SLP_EN));

    /* Other bits are kept; only SLP_TYP and SLP_EN are rewritten. */
    s5 = port_x86_64_acpi_pm1_s5_value(0x0001u | (3u << 10) | PORT_X86_64_ACPI_PM1_SLP_EN);
    KT_CHECK((s5 & 0x0001u) != 0u); /* SCI_EN preserved */
    KT_CHECK(port_x86_64_acpi_pm1_s5_ok(s5));
    KT_CHECK_INT_EQ((s5 & PORT_X86_64_ACPI_PM1_SLP_TYP_MASK) >> 10, 5u);

    /* --- S5 with a platform SLP_TYP from the DSDT \_S5_ package -------- */
    {
        /*
         * NameOp "_S5_" PackageOp PkgLength(0x06) NumElements(2)
         *   ByteConst 0x05  ByteConst 0x00
         * SLP_TYPa=5, SLP_TYPb=0.
         */
        static const k_u8_t dsdt_s5[] = {
            0x08u, 0x5Fu, 0x53u, 0x35u, 0x5Fu, /* NameOp "_S5_" */
            0x12u, 0x06u, 0x02u,               /* Package(6) count=2 */
            0x0Au, 0x05u,                      /* ByteConst 5 */
            0x0Au, 0x00u                       /* ByteConst 0 */
        };
        struct port_x86_64_acpi_s5 pkg;
        char hex[64];
        k_u16_t v;

        KT_CHECK_INT_EQ(port_x86_64_acpi_dsdt_s5(dsdt_s5, (k_u32_t)sizeof(dsdt_s5), &pkg), 0);
        KT_CHECK_INT_EQ(pkg.typ_a, 5u);
        KT_CHECK_INT_EQ(pkg.typ_b, 0u);
        KT_CHECK(pkg.has_b);

        v = port_x86_64_acpi_pm1_s5_value_typ(0u, pkg.typ_a);
        KT_CHECK_INT_EQ(v, 0x3400u);
        KT_CHECK(port_x86_64_acpi_pm1_s5_ok_typ(v, pkg.typ_a));
        KT_CHECK(!port_x86_64_acpi_pm1_s5_ok_typ(v, 0u));

        /* The log line carries the value in hex. */
        snprintf(hex, sizeof(hex), "acpi: S5: port=0x%x value=0x%x (typ=%u, en=1), DSDT \\_S5",
                 (unsigned)0x1804u, (unsigned)v, (unsigned)pkg.typ_a);
        KT_CHECK(strstr(hex, "port=0x1804") != NULL);
        KT_CHECK(strstr(hex, "value=0x3400") != NULL);
        KT_CHECK(strstr(hex, "typ=5") != NULL);
    }

    /* A \_S5_ package with SLP_TYP=0 (ZeroOp) and no SLP_TYPb. */
    {
        static const k_u8_t dsdt_s5_0[] = {
            0x08u, 0x5Fu, 0x53u, 0x35u, 0x5Fu, /* NameOp "_S5_" */
            0x12u, 0x04u, 0x01u,               /* Package(4) count=1 */
            0x00u                              /* ZeroOp */
        };
        struct port_x86_64_acpi_s5 pkg;
        k_u16_t v;

        KT_CHECK_INT_EQ(port_x86_64_acpi_dsdt_s5(dsdt_s5_0, (k_u32_t)sizeof(dsdt_s5_0), &pkg), 0);
        KT_CHECK_INT_EQ(pkg.typ_a, 0u);
        KT_CHECK(!pkg.has_b);

        v = port_x86_64_acpi_pm1_s5_value_typ(0u, pkg.typ_a);
        KT_CHECK_INT_EQ(v, 0x2000u); /* SLP_TYP=0, SLP_EN=1 */
        KT_CHECK(port_x86_64_acpi_pm1_s5_ok_typ(v, 0u));
    }

    /* A \_S5_ object under RootChar: 08 5C 5F 53 35 5F ... */
    {
        static const k_u8_t dsdt_root[] = {
            0x08u, 0x5Cu, 0x5Fu, 0x53u, 0x35u, 0x5Fu, /* NameOp \ "_S5_" */
            0x12u, 0x06u, 0x02u,                      /* Package(6) count=2 */
            0x0Au, 0x07u,                             /* ByteConst 7 */
            0x0Au, 0x07u                              /* ByteConst 7 */
        };
        struct port_x86_64_acpi_s5 pkg;

        KT_CHECK_INT_EQ(port_x86_64_acpi_dsdt_s5(dsdt_root, (k_u32_t)sizeof(dsdt_root), &pkg), 0);
        KT_CHECK_INT_EQ(pkg.typ_a, 7u);
        KT_CHECK_INT_EQ(pkg.typ_b, 7u);
        KT_CHECK(pkg.has_b);
    }

    /* No \_S5_ in the DSDT: the caller falls back to the default 5. */
    {
        static const k_u8_t dsdt_empty[] = {0x00u, 0x01u, 0x02u, 0x03u};
        struct port_x86_64_acpi_s5 pkg;
        k_u16_t v;
        char hex[64];

        KT_CHECK_INT_EQ(port_x86_64_acpi_dsdt_s5(dsdt_empty, (k_u32_t)sizeof(dsdt_empty), &pkg),
                        -1);
        v = port_x86_64_acpi_pm1_s5_value_typ(0u, 5u);
        KT_CHECK_INT_EQ(v, 0x3400u);
        snprintf(hex, sizeof(hex), "acpi: S5: port=0x%x value=0x%x (typ=%u, en=1), default 5",
                 (unsigned)0x1804u, (unsigned)v, 5u);
        KT_CHECK(strstr(hex, "value=0x3400") != NULL);
        KT_CHECK(strstr(hex, "default 5") != NULL);
    }

    /* SMI_CMD / ACPI_ENABLE / SCI_EN fields (ACPI 6.x, 5.2.9 / 4.8.3.3). */
    {
        k_u8_t t[256];
        k_u32_t i;
        k_u32_t smi = 0u;

        for (i = 0; i < sizeof(t); i++) {
            t[i] = 0u;
        }
        t[PORT_X86_64_ACPI_FADT_REVISION] = 3u;
        put32(t, 0x04u, (k_u32_t)sizeof(t));
        put32(t, PORT_X86_64_ACPI_FADT_SMI_CMD, 0x0000B2u);
        t[PORT_X86_64_ACPI_FADT_ACPI_ENABLE] = 0xA0u;
        t[PORT_X86_64_ACPI_FADT_ACPI_DISABLE] = 0xA1u;
        KT_CHECK_INT_EQ(PORT_X86_64_ACPI_FADT_SMI_CMD, 0x30u);
        KT_CHECK_INT_EQ(PORT_X86_64_ACPI_FADT_ACPI_ENABLE, 0x34u);
        KT_CHECK_INT_EQ(PORT_X86_64_ACPI_FADT_ACPI_DISABLE, 0x35u);
        KT_CHECK_INT_EQ(PORT_X86_64_ACPI_PM1_SCI_EN, 0x0001u);

        memcpy(&smi, t + PORT_X86_64_ACPI_FADT_SMI_CMD, sizeof(smi));
        KT_CHECK_INT_EQ(smi, 0xB2u);
        KT_CHECK_INT_EQ(t[PORT_X86_64_ACPI_FADT_ACPI_ENABLE], 0xA0u);
        KT_CHECK_INT_EQ(t[PORT_X86_64_ACPI_FADT_ACPI_DISABLE], 0xA1u);

        /* S5 value preserves SCI_EN when given a current value that has it. */
        {
            k_u16_t v = port_x86_64_acpi_pm1_s5_value_typ(0x0001u, 5u);
            KT_CHECK((v & PORT_X86_64_ACPI_PM1_SCI_EN) != 0u);
            KT_CHECK(port_x86_64_acpi_pm1_s5_ok_typ(v, 5u));
        }
    }
}
