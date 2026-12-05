# Lane `wifi-alive` (3.2 step A)

- Branch: `feat/wifi-alive`
- Base: `f461efb8` (`origin/release_candidate`, 3.1.0)
- Commits:
  - `5b194109` wifi: parse the real 8265-36.ucode TLV format
  - `408e42de` wifi: print ALIVE status and NVM identity after start

## Gates

| Gate | Result |
|---|---|
| `make test` (6/6) | PASS |
| `make test-asan` (6/6) | PASS |
| `make x86-smoke` (445 checks) | PASS, `RESULT: PASS` |
| `make integrity` (38 checks) + wiki | PASS |
| `make format` | clean |
| virtual 8265: load + ALIVE | PASS (`test_wifi_8265_virtual`: whole path -> READY, ALIVE posted) |
| virtual 8265: missing ALIVE / bad fw | PASS (timeout -> FAILED, bad TLV / truncated -> FAILED) |
| real ucode parse (host, ASan) | PASS (`test_wifi_8265_fw`: real file parses) |
| metal `wifi start --yes` | NOT RUN (owner run) |

## What changed

| What | Number |
|---|---|
| Firmware file | `tools/firmware/iwlwifi-8265/iwlwifi-8265-36.ucode`, 2,432,528 B, api 36, build 0xc8e8e144 |
| Parsed sections | 25 total: 10 runtime data + 2 separators, 11 init data + 2 separators |
| Section bytes (sum) | runtime 796,928 B, init 837,380 B; paging marker only (0 paging sections) |
| Format fixes | API accepted from low ver byte (real file) or bits 15:8; modern per-TLV SEC_RT/SEC_INIT + separator TLVs; section table 16 -> 64; loader image table 16 -> 64 |
| New host proof | `test_real_firmware_file()` parses the real tree ucode (sections in-buffer, lengths, sums) |
| ALIVE proof line | `wifi: ALIVE status 0x%04x, LMAC %u.%u, UMAC %u.%u` + NVM EEPROM/OTP status words |

## Metal run (owner)

Image: `build-uefi/stick.img` (1090 MB, built by `make uefi-stick`).

```sh
# write stick (adjust device)
sudo dd if=build-uefi/stick.img of=/dev/sdX bs=4M conv=fsync status=progress
# boot laptop from the stick (UEFI menu), then in shell:
wifi start --yes
cat /proc/wifi_trace
```

Expected proof line: `wifi: ALIVE status 0xcafe` (plus LMAC/UMAC and NVM status).
Also expect firmware log: `wifi: firmware: /etc/firmware/iwlwifi-8265-36.ucode api 36, 2432528 bytes ok (crc32 0x...)`.

## Open

- Metal ALIVE not proven here (no 8265 hardware in this session). Lane not closed until owner confirms.
- Real MAC not printed: reading it needs CSR_EEPROM_REG read command (forbidden by bring-up contract); NVM EEPROM/OTP status words are reported instead.
- The real 36.ucode has 12 type-21 (WOWLAN/extra) TLVs skipped as unknown; loader loads SEC_RT sections as runtime. If metal stalls before/after ALIVE, compare `/proc/wifi_trace` with `/home/nik/microos/autopilot/laptop/hw-regs/iwl/dmesg-watch.txt` (Linux sequence) and confirm section mapping.
- `wifi start` currently does stop->init->config restart after ALIVE (matches Linux step) and leaves state POWER_UP; single-stage runtime load only.
