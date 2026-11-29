# 2.5 "Morning": the machine boots from its own disk

* Shishkin, *Morning in a Pine Forest*, 1889 (`docs/release-names.md`).
* 2.4 taught the installer to write and verify; 2.5 is the morning after: the
  machine wakes up on the disk it wrote, without the stick and without the other
  system.
* The name is about the first boot, not about the copying: the hauling was 2.4.

## The one criterion

The release is done when this sentence is true and proven by a gate:

> the installer writes the system to a disk, the machine boots from that disk as
> a writable root, a file written after that boot survives a reset, and the
> partition that belongs to another system is byte-identical.

Everything else in this document is worth having and none of it replaces that
sentence.

## The install, finished (L5 and L6)

| Lane | Work | Gate |
|---|---|---|
| **L5 the loader** | copy `\EFI\MICROOS\BOOTX64.EFI` into the existing ESP, never touching `\EFI\BOOT\BOOTX64.EFI` or another vendor directory; the NVRAM entry is a question with **no default answer** (`--nvram=yes|no` in a script, a prompt for a person) | OVMF boots it; the foreign ESP is byte-identical |
| **L6 the root** | the kernel mounts the installed volume as a writable root and does not regress the live ISO/stick path (today the root falls back to the read-only boot module) | a file written after the first boot survives a reset |
| **L7 the gate** | `tools/x86_install_boot_smoke.py`: an 8 GiB disk image with an ESP, a foreign partition of known bytes and a free gap; install, boot from the installed disk, a subset of the smoke, SHA-256 of the foreign partition | green, and run by hand before the tag |
| **L8 the owner** | the checklist for a real NVMe, including how to come back to the other system | the other system still boots |

## The debts that matter more than new features

1. **The release job of CI must be green.** 2.4.1 and 2.4.2 were published by
   hand with three assets because the `release` workflow fails; `release_check`
   says it out loud ("3 assets, expected at least 16"). Until this is closed
   every release costs a person an hour and a half of manual work.
2. **The page cache, third attempt.** Yesterday's condition stands: one tree
   where `x86-cut-smoke` is 105, `uefi-stick-smoke` is 21 and `x86-smoke` is 431,
   plus "a file survives a power cut". Twice reverted for breaking exactly that.
3. **The stick as a writable root on metal.** On the laptop the root falls back
   to the read-only boot module, so `/etc` and the machine log are lost. Without
   it there is no install and no post-mortem of a hang.
4. **A log that survives a hang.** pstore, an EFI variable or the volume itself:
   the next `exception 13` on the laptop should arrive as a file and not as a
   photograph.

## The metal

| Lane | Work | Gate |
|---|---|---|
| **WiFi** | the first real `ALIVE`, then scan and association | `wifi info` shows `READY`, a scan lists the owner's networks |
| **AMD** | `wm` draws into a VRAM block (the mapping ABI and `FBIO_PRESENT` by block identity), no copy | `bufflip` verified on the RX 570, a drag frame without a copy |
| **Intel** | present already goes through the device; next are modeset and backlight under an ADR of their own | `display enable --yes` prints `present verified` on the laptop |

## What is not in 2.5

* 3D: the software pipeline (matrices, triangles, z-buffer, textures) is the 2.6
  theme, and the GPU acceleration comes after it, not before.
* The ARM port: deferred by the owner; the phone is a QEMU runner, not a target.
* Encryption, LVM, swap, automatic updates: the 3.0 line.
* BIOS/MBR install: UEFI only, a foreign MBR is never touched.

## The rules that cost the most, again

One QEMU per machine and an orphan older than twenty minutes is killed, not
awaited; two active lanes and the rest queued; diagnostics behind a flag;
a gate that says "answered nothing" must bring a dump; one source of truth per
fact; a lane commits and pushes after every step. These are not advice: they are
the price already paid for 2.3 and 2.4.

## Deferred to 2.6: the page cache

The third attempt ended where the first two did, and for the first time with a
different suspect. With the cache in the tree every gate is green except one:
`x86-cut-smoke` hangs **on the baseline**, after `mkbig write /big.bin 6`
(166 MiB/s, exit 0) the shell answers nothing for sixty seconds. A debugger
attached at the hang shows

```
#0  ata_sync ()
#1  cache_sync ()
```

and a watchdog dump from another run shows one anonymous mutex held by `init`,
but the simultaneous capture of the stack and of `g_lock`/`mfs.s_lock` with the
owner pid was never taken. Without it the honest statement is: **the root cause
is not named**, and "the cache calls sync more often, so the hang is in `ata_sync`
and was always there" is a hypothesis, not a diagnosis.

The next step is therefore not the cache but the disk layer: one run that
captures `bt`, `g_lock`, `mfs.s_lock` and the owner pid in the same instant, to
separate "the page cache holds the kernel lock across I/O" from "`ata_sync` /
`cache_sync` deadlocks under writeback". The page cache moves to 2.6 together
with that answer.

## The state of the lanes (28-29 November 2026)

* **L5, L6, L7 are done and green**: `install --nvram=yes|no` copies
  `\EFI\MICROOS\BOOTX64.EFI` and `microos64.bin` into the existing ESP and never
  touches the foreign fallback; the loader prefers the installed kernel and the
  kernel picks the `MICROOS_ROOT` partition as a writable root;
  `tools/x86_install_boot_smoke.py` passes **24/24** (foreign partition
  byte-identical, a file written after the first boot survives a reset, root
  `ext2 rw`).
* **The NVRAM entry is not written from Micro OS**: there is no in-kernel efivars
  yet, so `--nvram=yes` prints the exact path through the firmware menu. This is
  a limitation of the release, not a silent default.
* **The release job of CI is green** (`aa2942c8`): the page of a tag carries 16
  assets automatically again, and the bootable media is a hard gate instead of
  `|| echo`.
* **The page cache is deferred to 2.6** (see below): the third attempt hangs
  `ata_sync` on the baseline, and the stack and the locks were never captured in
  one instant.
