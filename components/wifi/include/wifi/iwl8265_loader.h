/*
 * Micro OS — firmware load plan for the Intel 8265.
 *
 * Facts from drivers/net/wireless/intel/iwlwifi/pcie/trans.c,
 * pcie/ctxt-info.c, iwl-context-info.h, iwl-fh.h and iwl-prph.h
 * (GPL-2.0, Linux v6.12); code written here (MIT).
 *
 * This is the original Micro OS implementation of the documented register
 * protocol. It deliberately has no Linux types, allocation model or code.
 */
#ifndef MICRO_OS_WIFI_IWL8265_LOADER_H
#define MICRO_OS_WIFI_IWL8265_LOADER_H

#include "kernel/types.h"

#include "wifi/iwl8265_fw.h"

#define WIFI_IWL8265_LOAD_WAIT_MS 5000u
#define WIFI_IWL8265_ALIVE_WAIT_MS 10000u
#define WIFI_IWL8265_SCAN_WAIT_MS 2000u
#define WIFI_IWL8265_CONTEXT_BYTES (208u + 3u * 64u * 8u + 64u)

#define WIFI_IWL8265_SCAN_MAX 16u
#define WIFI_IWL8265_SCAN_SSID_MAX 32u

/* Host command group and command IDs.
 * TODO(PRM): confirm stable UMAC group/id for 8265 scan request/complete/result
 * against the 8265 PRM or iwlwifi mvm/fw/api/scan.h for this firmware family.
 * Values here define the virtual-device contract for the W5a slice. */
#define WIFI_IWL8265_HCMD_GROUP_LONG 0x01u
#define WIFI_IWL8265_CMD_SCAN_REQ 0x00u
#define WIFI_IWL8265_CMD_SCAN_COMPLETE 0x01u
#define WIFI_IWL8265_CMD_SCAN_RESULT 0x02u

struct wifi_iwl8265_alive {
    k_u16_t status;
    k_u16_t flags;
    k_u32_t lmac_major;
    k_u32_t lmac_minor;
    k_u32_t umac_major;
    k_u32_t umac_minor;
    k_u32_t scd_base;
    bool valid;
};

struct wifi_iwl8265_scan_result {
    char ssid[WIFI_IWL8265_SCAN_SSID_MAX + 1u];
    k_u8_t bssid[6];
    k_i8_t rssi;
    k_u8_t channel;
};

struct wifi_iwl8265_scan_out {
    struct wifi_iwl8265_scan_result results[WIFI_IWL8265_SCAN_MAX];
    k_u32_t count;
};

/*
 * Host command wire format for the W5a virtual-device slice.
 *
 * TODO(PRM): the real 8265 uses iwl_cmd_header/iwl_tx_cmd and UMAC scan TLVs;
 * confirm exact layout, queue, and doorbell against
 * drivers/net/wireless/intel/iwlwifi/fw/api/scan.h and pcie/tx.c (Linux v6.12,
 * GPL-2.0; facts only, no code copied). The fields below are the minimal
 * contract shared by this driver and the virtual device.
 */
struct wifi_iwl8265_hcmd_hdr {
    k_u8_t cmd;
    k_u8_t group_id;
    k_u16_t sequence;
    k_u32_t length; /* payload bytes after this header */
};

struct wifi_iwl8265_scan_req {
    struct wifi_iwl8265_hcmd_hdr hdr;
    k_u8_t channel;
    k_u8_t dwell_ms;
    k_u8_t ssid_len; /* 0 = passive scan */
    k_u8_t reserved;
};

struct wifi_iwl8265_scan_resp_hdr {
    struct wifi_iwl8265_hcmd_hdr hdr;
    k_u8_t count;
    k_u8_t reserved[3];
};

struct wifi_iwl8265_scan_result_wire {
    k_u8_t ssid_len;
    char ssid[WIFI_IWL8265_SCAN_SSID_MAX];
    k_u8_t bssid[6];
    k_i8_t rssi;
    k_u8_t channel;
};

/* Hardware access used by the loader; the x86-64 port supplies it. */
struct wifi_iwl8265_load_ops {
    void *context;
    k_u32_t (*read)(void *context, k_u32_t offset);
    void (*write)(void *context, k_u32_t offset, k_u32_t value);
    void (*write64)(void *context, k_u32_t offset, k_u64_t value);
    k_u32_t (*read_prph)(void *context, k_u32_t offset);
    void (*write_prph)(void *context, k_u32_t offset, k_u32_t value);
    k_u64_t (*dma_phys)(void *context, const void *buffer);
    k_u64_t (*now_ms)(void *context);
};

/*
 * Load all image sections, paging blocks and the context descriptor, then
 * wait for ALIVE. The firmware buffer and ops must remain valid for the call.
 * No scan, association, NVM write or radio state change is performed.
 */
int wifi_iwl8265_load(const struct wifi_iwl8265_fw *firmware,
                      const struct wifi_iwl8265_load_ops *ops, struct wifi_iwl8265_alive *alive);

const char *wifi_iwl8265_loader_last_error(void);

/*
 * Send one passive SCAN_REQ and collect SCAN_COMPLETE + SCAN_RESULT packets.
 * Returns 0 and fills out on success, -KERR_TIMEOUT when the device did not
 * answer in time, or a negative error. The virtual device proves the transport;
 * a real radio needs association/radio state not implemented in W5a.
 */
int wifi_iwl8265_scan(const struct wifi_iwl8265_load_ops *ops, struct wifi_iwl8265_scan_out *out);

#endif /* MICRO_OS_WIFI_IWL8265_LOADER_H */
