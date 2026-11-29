# 2.6 "Bogatyrs": the last guard before the wave

* Vasnetsov, *Bogatyrs*, 1898 (`docs/release-names.md`).
* The last minor before 3.0: the disk holds, the faults are named, and the
  machine keeps its own files. The three heroes at the border are the
  durability, the diagnosis and the root that belongs to the disk.
* This release does not add a new shape to the system; it closes the debts that
  make the next shape honest.

## The one criterion

The release is done when this sentence is true and proven by its gates:

> the page cache keeps the cut contract, the installed disk is the writable
> root on metal, NVRAM is written from Micro OS, and the named TSan and WiFi
> lanes end in a green gate or a diagnosis that names the cause.

## Lanes

A lane is done when its gate is green; a diagnosis without a gate is a debt, not
a lane.

### The disk and the root (the theme)

| Lane | Work | Gate |
|---|---|---|
| **D1 Page cache, fifth attempt** | Restore ADR 0047 cut contract. | uefi-stick 21, x86-smoke 431 |
| **D2 NVRAM from kernel** | UEFI efivars/runtime, `Boot####`. | NVRAM boot; old `BootOrder` saved |
| **D3 Installed disk as writable root** | Close `romount`; installed | metal `rw`; `/etc` |

* D1: `mfs_write_at` (path `vfs_write_page`) publishes a partial inode as
  committed, no draft/publish barrier. `ata_sync` is fixed (FLUSH in busy channel,
  masked IRQ14); `x86-cut-smoke` is 105/105 without the cache.
* D2: `install --nvram=yes` has no efivars/runtime today
  (`ports/port_x86_64/src/install.c`, `docs/plan-2.5.md`); create `Boot####`,
  save old `BootOrder`, write new one, never touch a foreign entry, no default.
* D3: 2.5 boots installed disk as writable root in QEMU; on metal root falls
  back to the live module, so `/etc` and log are lost.

### The faults that have names

| Lane | Work | Gate |
|---|---|---|
| **F1 TSan races** | Close named 2.6 races; diagnose | `test-tsan` clean; release |
| **F2 WiFi 8265, first ALIVE** | OpenBSD iwm/net80211 bring-up order. | `wifi info` stage/cause |

* F1: `task_reap`, `lock.c`, `watchdog.c`, `sched.c`. `docs/debts.md` K7/K8
  also names `g_last_error`, pipe signal flag, SMP double-claim test and Lua
  longjmp toolchain fault; do not hide a race by removing a test.
* F2: ADR 0039, `docs/plan-wifi.md`. Order: `prepare_card_hw` -> NIC_READY,
  `finish_nic_init` -> INIT_DONE/CLOCK_READY, APMG over PRPH, `set_pwr` VMAIN,
  then wait for `ALIVE`. A failure names step, register, value.

## What is not in 2.6

* No `execve` of a userland program format beyond what the tree already carries;
  that is 2.7.
* No HTTP server rewrite, MQTT, NTP time zone or telnet sessions; that is 2.8.
* No sleep and wake, and no board hardware work: 2.9 is the machine at rest on
  the machines the tree runs, and the microphone, the IR driver and the
  enclosure modes belong to 4.0, where the promise of the board is decided
  (ADR 0018, section 6).
* No MMU address spaces, SMEP/SMAP return, guard page or 3D GPU; that is 3.0.
* No BIOS/MBR install, no encryption, no LVM, no swap.
* No claim that WiFi associates: 2.6 proves the bring-up order and the diagnosis,
  association is the next step after `ALIVE`.

## The rules that cost us days

1. **One QEMU per machine.** A process older than twenty minutes with a dead
   parent is an orphan: kill it, do not wait for `host busy` to expire.
2. **Diagnostics are off by default.** A trace that floods COM1 makes a gate say
   "answered nothing" and hides the real fault.
3. **A gate that says "answered nothing" must bring a dump.** The watchdog dump
   is the diagnosis; without it the result is a rumour (`docs/hangs.md`,
   `kernel/watchdog.h`).
4. **One source of truth per fact.** The page cache diagnosis lives in
   `docs/debts.md`; this plan points at it and does not copy it.
5. **The cut contract is not negotiable.** A page cache that is fast and loses a
   draft on a power cut is not a page cache for this system (ADR 0047,
   `docs/debts.md`).
6. **A lane commits and pushes after every step.** A rate limit or a reboot must
   cost minutes, not a day of lost work.
