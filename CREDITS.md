# Credits

Micro OS includes code and data from other projects. The full component
list, versions, and license texts are in [`docs/licensing.md`](docs/licensing.md).
Each vendored component keeps its own license in `third_party/<name>/LICENSE`.

## Intel iwlwifi 8265 firmware

The x86-64 disk, ISO, and UEFI stick images include Intel iwlwifi 8265
firmware files:

- `iwlwifi-8265-34.ucode`
- `iwlwifi-8265-36.ucode`

**Source:** [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/),
directory `intel/iwlwifi/`.

**License:** Intel firmware license (`LICENCE.iwlwifi_firmware`, copied
beside the files in `tools/firmware/iwlwifi-8265/` and in `/etc/firmware/`
inside the image). Redistribution in binary form is permitted with the
copyright notice and license text; reverse engineering, decompilation, and
disassembly are not permitted.

**Not GPL. Not our code.** These are redistributable Intel binary data files.
Micro OS does not embed them in the kernel; the WiFi driver reads them at
runtime through VFS from `/etc/firmware`, `/lib/firmware`, or `/firmware`
(`components/wifi/src/iwl8265_fw_file.c`).
