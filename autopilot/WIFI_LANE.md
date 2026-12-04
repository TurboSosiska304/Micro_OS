# WIFI lane

## W5a — first host command, scan transport (virtual slice)

Base: `release_candidate` 3252f8ad, branch `feature/wifi-scan`.

### Proven on the host virtual device

- **TX ring / host command doorbell**: q9 TFDIB_CTRL0/1 + TCSR_BUF_STATUS +
  TCSR_CONFIG (DMA_ENABLE|CIRQ_ENDTFD), same BAR0 door used by firmware loading.
  Bounded wait on FH_TX DMA completion. `tx-r`/`tx-w` trace kinds are recorded
  for FH TX register accesses (visible in `wifi trace`).
- **SCAN_REQ**: passive scan command (`ssid_len=0`, `dwell_ms=20`, wildcard
  channel) sent as a host command after ALIVE. Command header carries
  cmd/group/sequence/length; the exact 8265 UMAC scan TLV layout is a
  TODO(PRM) against `iwlwifi/fw/api/scan.h` and `pcie/tx.c` (Linux v6.12,
  GPL-2.0; facts only).
- **RX parse**: virtual device posts `SCAN_COMPLETE` + 3 `SCAN_RESULT` packets
  (SSID, BSSID, channel, RSSI). Driver parses them into
  `struct wifi_iwl8265_scan_out` and sorts by RSSI descending.
- **Timeout**: no response returns `-KERR_TIMEOUT` after
  `WIFI_IWL8265_SCAN_WAIT_MS` (2000 ms); no hang, no fake networks.
- **Host gate**: `test_wifi_8265_virtual.c` — `test_virtual_scan_parses_and_sorts`
  (request went out, 3 networks, RSSI order) and `test_virtual_scan_timeout`
  (honest timeout, count stays 0).

### Metal (honest)

`wifi scan` / `wifi scan --virtual` prints `wifi: scan: SKIP (not associated)`.
No scan/association/radio backend is implemented on metal; the command must not
claim networks.

### TODO(PRM) / next on laptop

- Confirm 8265 HCmd queue doorbell (HBUS_TARG_WRPTR / SCD WRPTR) and real TFD
  format against PRM/Linux iwlwifi tx.c.
- Confirm UMAC SCAN_REQ/SCAN_COMPLETE/SCAN_RESULT IDs and TLV layout for the
  8265 firmware API.
- Replace virtual-contract wire format with PRM-confirmed structures.
- Prove on real 8086:24fd: ALIVE already reached, then scan command accepted,
  real scan results or honest firmware error.
