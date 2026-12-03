/*
 * Micro OS — the trace of the last register accesses of the Intel 8265.
 *
 * The ring is the answer to the questions a single boot on the laptop has to
 * settle: which raw address was presented to the HBUS door, what word was
 * written into WDAT, what RDAT answered, and what PCIDEV_STT and GP_CNTRL said
 * before the attempt. The tests drive the real helpers with a tiny door model,
 * so the numbers are the ones the metal prints, not a second implementation.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/errno.h"
#include "port_x86_64_wifi.h"

#define TRACE_STT_ADDR 0x03003010u /* (0x3010 & 0xfffff) | (3 << 24) */
#define TRACE_PS_ADDR 0x0300300cu  /* (0x300c & 0xfffff) | (3 << 24) */

/* A register file of one word: a PRPH address is written into the door, then
 * the data word is written or read. `drop` reproduces the card that takes the
 * address but loses the word, which is the failure the trace must explain. */
struct trace_door {
    k_u32_t data;
    bool drop;
};

static k_u32_t door_read(k_u32_t offset, void *opaque)
{
    struct trace_door *door = (struct trace_door *)opaque;

    return offset == IWL8265_HBUS_TARG_PRPH_RDAT ? door->data : 0u;
}

static void door_write(k_u32_t offset, k_u32_t value, void *opaque)
{
    struct trace_door *door = (struct trace_door *)opaque;

    if (offset == IWL8265_HBUS_TARG_PRPH_WDAT && !door->drop) {
        door->data = value;
    }
}

static k_u64_t door_ticks(void *opaque)
{
    static k_u64_t ticks;

    (void)opaque;
    return ++ticks;
}

static void dead_write(k_u32_t offset, k_u32_t value, void *opaque)
{
    (void)offset;
    (void)value;
    (void)opaque;
}

static k_u32_t dead_read(k_u32_t offset, void *opaque)
{
    (void)offset;
    (void)opaque;
    return 0u;
}

static void test_ring_wrap(void)
{
    struct wifi_8265_trace_rec rec;
    k_u32_t i;

    ktest_begin("wifi: the trace ring keeps the last 512 records");

    wifi_8265_trace_reset();
    KT_CHECK_INT_EQ(wifi_8265_trace_count(), 0u);
    KT_CHECK_INT_EQ(wifi_8265_trace_total(), 0u);
    KT_CHECK(!wifi_8265_trace_at(0u, &rec));

    /* One record per call keeps the arithmetic of the wrap exact. */
    for (i = 1u; i <= WIFI_8265_TRACE_MAX + 1u; i++) {
        wifi_8265_trace_pause(i, i);
    }

    KT_CHECK_INT_EQ(wifi_8265_trace_count(), WIFI_8265_TRACE_MAX);
    KT_CHECK_INT_EQ(wifi_8265_trace_total(), WIFI_8265_TRACE_MAX + 1u);
    KT_CHECK(wifi_8265_trace_at(0u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_PAUSE);
    KT_CHECK_INT_EQ(rec.wrote, 2u);
    KT_CHECK(wifi_8265_trace_at(WIFI_8265_TRACE_MAX - 1u, &rec));
    KT_CHECK_INT_EQ(rec.wrote, WIFI_8265_TRACE_MAX + 1u);
    KT_CHECK(!wifi_8265_trace_at(WIFI_8265_TRACE_MAX, &rec));
}

static void test_write_readback_order(void)
{
    struct trace_door door;
    struct iwl8265_wait_io io = {door_read, door_write, door_ticks, &door, NULL};
    struct wifi_8265_trace_rec rec;
    char line[128];

    ktest_begin("wifi: the ring names the door words and the STT before them");

    memset(&door, 0, sizeof(door));
    wifi_8265_trace_reset();
    wifi_8265_trace_stt(0u); /* the D0U-like word the card answered before APMG */

    wifi_8265_prph_write_io(&io, IWL8265_APMG_PCIDEV_STT_REG,
                            IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    KT_CHECK_INT_EQ(wifi_8265_prph_read_io(&io, IWL8265_APMG_PCIDEV_STT_REG),
                    IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);

    /* One PRPH write is WADDR, WDAT, the access; one read is RADDR, RDAT,
     * the access. The raw door word (address plus the 3<<24 size bits) is a
     * field of every record, not an inference from the PRPH offset. */
    KT_CHECK_INT_EQ(wifi_8265_trace_count(), 6u);
    KT_CHECK(wifi_8265_trace_at(0u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_HBUS_WRITE);
    KT_CHECK_INT_EQ(rec.offset, IWL8265_HBUS_TARG_PRPH_WADDR);
    KT_CHECK_INT_EQ(rec.wrote, TRACE_STT_ADDR);
    KT_CHECK_INT_EQ(rec.hbus_addr, TRACE_STT_ADDR);
    KT_CHECK_INT_EQ(rec.stt, 0u);
    KT_CHECK(wifi_8265_trace_at(1u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_HBUS_WRITE);
    KT_CHECK_INT_EQ(rec.offset, IWL8265_HBUS_TARG_PRPH_WDAT);
    KT_CHECK_INT_EQ(rec.wrote, IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    KT_CHECK(wifi_8265_trace_at(2u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_PRPH_WRITE);
    KT_CHECK_INT_EQ(rec.offset, IWL8265_APMG_PCIDEV_STT_REG);
    KT_CHECK_INT_EQ(rec.wrote, IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    KT_CHECK_INT_EQ(rec.hbus_addr, TRACE_STT_ADDR);
    KT_CHECK(wifi_8265_trace_at(3u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_HBUS_WRITE);
    KT_CHECK_INT_EQ(rec.offset, IWL8265_HBUS_TARG_PRPH_RADDR);
    KT_CHECK_INT_EQ(rec.wrote, TRACE_STT_ADDR);
    KT_CHECK(wifi_8265_trace_at(4u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_HBUS_READ);
    KT_CHECK_INT_EQ(rec.offset, IWL8265_HBUS_TARG_PRPH_RDAT);
    KT_CHECK_INT_EQ(rec.read_back, IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    KT_CHECK(wifi_8265_trace_at(5u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_PRPH_READ);
    KT_CHECK_INT_EQ(rec.read_back, IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);

    (void)wifi_8265_trace_line(2u, line, sizeof(line));
    KT_CHECK(strstr(line, "prph-w 0x003010 <- 0x00000800 waddr 0x03003010 stt 0x00000000") != NULL);

    /* The STT field changes with the gate: the next power word records the
     * value that was read before it, not the one from the first probe. */
    wifi_8265_trace_reset();
    wifi_8265_trace_stt(IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    wifi_8265_prph_write_io(&io, IWL8265_APMG_PS_CTRL_REG, 0x0c000010u);
    KT_CHECK(wifi_8265_trace_at(2u, &rec));
    KT_CHECK_INT_EQ(rec.hbus_addr, TRACE_PS_ADDR);
    KT_CHECK_INT_EQ(rec.stt, IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    (void)wifi_8265_trace_line(2u, line, sizeof(line));
    KT_CHECK(strstr(line, "prph-w 0x00300c <- 0x0c000010 waddr 0x0300300c stt 0x00000800") != NULL);

    /* The word that does not land: the ring still says what was written and
     * what the card answered instead. */
    door.data = 0u;
    door.drop = true;
    wifi_8265_trace_reset();
    wifi_8265_prph_write_io(&io, IWL8265_APMG_PCIDEV_STT_REG,
                            IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    KT_CHECK_INT_EQ(wifi_8265_prph_read_io(&io, IWL8265_APMG_PCIDEV_STT_REG), 0u);
    KT_CHECK(wifi_8265_trace_at(1u, &rec));
    KT_CHECK_INT_EQ(rec.wrote, IWL8265_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    KT_CHECK(wifi_8265_trace_at(4u, &rec));
    KT_CHECK_INT_EQ(rec.read_back, 0u);
}

static void test_line_and_proc_format(void)
{
    struct trace_door door;
    struct iwl8265_wait_io io = {door_read, door_write, door_ticks, &door, NULL};
    char small[16];
    char big[1024];

    memset(&door, 0, sizeof(door));
    wifi_8265_trace_reset();
    KT_CHECK(strcmp(wifi_8265_trace_line(0u, big, sizeof(big)), "") == 0);

    wifi_8265_prph_write_io(&io, IWL8265_APMG_PS_CTRL_REG, 0x1234u);
    wifi_8265_prph_read_io(&io, IWL8265_APMG_PS_CTRL_REG);
    wifi_8265_trace_pause(1000u, 1002u);

    (void)wifi_8265_trace_line(0u, small, sizeof(small));
    KT_CHECK(small[sizeof(small) - 1u] == '\0');
    KT_CHECK(strlen(small) < sizeof(small));
    KT_CHECK(strcmp(wifi_8265_trace_line(7u, big, sizeof(big)), "") == 0);
    KT_CHECK(strcmp(wifi_8265_trace_line(0u, NULL, sizeof(big)), "") == 0);

    KT_CHECK(strstr(port_x86_64_wifi_trace_format(big, sizeof(big)),
                    "wifi trace: 7 kept of 7 since reset") != NULL);
    KT_CHECK(strstr(big, "hbus-w 0x000444 <- 0x0300300c") != NULL);
    KT_CHECK(strstr(big, "prph-w 0x00300c <- 0x00001234 waddr 0x0300300c") != NULL);
    KT_CHECK(strstr(big, "hbus-r 0x000450 -> 0x00001234") != NULL);
    KT_CHECK(strstr(big, "prph-r 0x00300c -> 0x00001234") != NULL);
    KT_CHECK(strstr(big, "pause wanted 1000 us, got 1002 us") != NULL);

    /* A small procfs buffer is still complete text, newest records first. */
    KT_CHECK(strlen(port_x86_64_wifi_trace_format(small, sizeof(small))) < sizeof(small));
    KT_CHECK(strcmp(port_x86_64_wifi_trace_format(NULL, sizeof(big)), "") == 0);
}

static void test_apmg_expect_in_trace(void)
{
    struct trace_door door;
    struct iwl8265_wait_io io = {door_read, door_write, door_ticks, &door, NULL};
    struct wifi_8265_trace_rec rec;
    char line[192];

    ktest_begin("wifi: the APMG trace names the mask and the expected field");

    memset(&door, 0, sizeof(door));
    wifi_8265_trace_reset();
    wifi_8265_trace_expect(IWL8265_APMG_PS_CTRL_MSK_PWR_SRC,
                           IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN);
    (void)wifi_8265_prph_read_io(&io, IWL8265_APMG_PS_CTRL_REG);
    KT_CHECK(wifi_8265_trace_at(2u, &rec));
    KT_CHECK_INT_EQ(rec.kind, WIFI_8265_TRACE_PRPH_READ);
    KT_CHECK_INT_EQ(rec.mask, IWL8265_APMG_PS_CTRL_MSK_PWR_SRC);
    KT_CHECK_INT_EQ(rec.expect, IWL8265_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN);
    (void)wifi_8265_trace_line(2u, line, sizeof(line));
    KT_CHECK(strstr(line, "mask 0x03000000 expect 0x00000000") != NULL);
}

static void test_bringup_resets_and_names_step(void)
{
    struct trace_door door;
    struct iwl8265_wait_io io = {door_read, door_write, door_ticks, &door, NULL};
    struct iwl8265_wait_io dead = {dead_read, dead_write, door_ticks, NULL, NULL};
    struct wifi_8265_bringup brought;
    struct trace_door pre;

    ktest_begin("wifi: bring-up clears the ring and names the failed step");

    memset(&door, 0, sizeof(door));
    memset(&pre, 0, sizeof(pre));
    wifi_8265_trace_reset();
    wifi_8265_prph_write_io(&io, IWL8265_APMG_PS_CTRL_REG, 0x1u);
    KT_CHECK(wifi_8265_trace_total() > 0u);

    /* A card that answers nothing stops at step 1; the ring is reset before
     * the first word of this bring-up, so it must not carry the old write. */
    KT_CHECK_INT_EQ(wifi_8265_bringup(&dead, &brought), KERR_IO);
    KT_CHECK_INT_EQ(wifi_8265_trace_count(), 0u);
    KT_CHECK_INT_EQ(wifi_8265_trace_total(), 0u);
    KT_CHECK_STR_EQ(brought.reason,
                    "1/5 NIC_READY: HW_IF_CONFIG 0x000 read 0x00000000, expected 0x00400000 "
                    "(ME/AMT owns it or Wi-Fi is off in BIOS)");
}

void test_wifi_8265_trace(void)
{
    test_ring_wrap();
    test_write_readback_order();
    test_line_and_proc_format();
    test_apmg_expect_in_trace();
    test_bringup_resets_and_names_step();
}
