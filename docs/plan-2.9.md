# 2.9 "Moonlit Night": the machine at rest

* Kuindzhi, *Moonlit Night on the Dnieper*, 1880 (`docs/release-names.md`).
* The machine goes quiet, keeps the hour, and comes back where it was. The
  picture is a still night over a wide water: nothing happens, and that is the
  work.
* 2.8 gave the machine a voice on the network; 2.9 gives it a night.

**This is a release of the machines the tree actually runs**: the x86-64 port on
a real laptop and the host substrate. The ESP32 board is a compatibility port
since 1.1.0 (ADR 0018, section 6), so it keeps one lane here and gets no theme of
its own: the microphone, the IR driver and the enclosure modes are not a minor
release, and their fate belongs to 4.0 "Black Square", where the promise of the
board is decided by the owner.

## The one criterion

The release is done when this sentence is true and proven by a gate:

> the machine goes to sleep, wakes at the hour it was given (or on the lid) and
> returns to the state it had before sleeping, without loss of the files it
> committed.

"Same state" means the running session, the clock and the committed volume; it
does not mean RAM that was never written to durable storage, and it does not mean
hibernation to disk.

## Lanes

A lane is done when its gate is green. A lane that needs hardware the host does
not have says so; absence is a skip, never a pass.

### The machine at rest

| Lane | Work | Gate |
|---|---|---|
| **S1 Sleep and wake** | Suspend to RAM on x86-64: ACPI FADT/PM1, save the port state the kernel owns, resume path that re-enters the scheduler | host: a fake rest hook saves, advances the clock, restores, the tasks continue. metal: sleep, wake, shell alive |
| **S2 The hour across the sleep** | Read the CMOS RTC (BCD, `UIP`, retry on update in progress), a time zone in `/etc`, NTP resync after wake | unit test against a virtual RTC; metal: the clock is right after ten seconds of sleep |
| **S3 Quiesce** | Sync every volume and stop the disk before the sleep; a wake that finds a dirty volume is a defect | gate: sleep with a written file, cut the power during the sleep, the file is whole (the `cut-smoke` contract of 2.6) |
| **S4 The panel** | Backlight and plane off before the sleep, the present path re-established after it (the frame path of 2.5.2) | metal: no black screen after wake, `present verified` again |
| **S5 Idle and heat** | `HLT`/`MWAIT` when there is no runnable task, a tick that does not spin, idle time that can be counted | gate: the idle counter grows with nothing to do and stops when a task runs |

### The compatibility lane

| Lane | Work | Gate |
|---|---|---|
| **B1 Board deep sleep** | The board's deep sleep and RTC wake keep working as they do; no new wearable feature | `device-test.sh` on the stick; a short alarm and a wake |

## What is not in 2.9

* No wearable release: no microphone capture, no `drv_ir`, no enclosure modes, no
  factory reset. ADR 0018 makes the board a compatibility port; a release themed
  on it would spend the ladder on a port that is kept, not grown.
* No hibernate to disk, no suspend-to-idle beyond `HLT`, no CPU frequency policy.
* No battery fuel gauge model beyond the curve the tree already has; see
  `docs/debts.md`.
* No WiFi power saving beyond what the driver does; radio power is its own lane
  when association exists at all.
* No secure erase stronger than the filesystem and the flash can give.

## The rules that cost us days

1. **A gate that says "answered nothing" must bring a dump.** A sleep/wake hang
   without a wake reason or a last-step line is not a result.
2. **Diagnostics are off by default.** Wake traces and RTC reads are behind a
   flag; they must not flood the serial line during a normal sleep.
3. **One source of truth per fact.** The clock, the time zone and the wake hour
   live in one place; the doc, the command and the test read it.
4. **Hardware absence is a skip, not a pass.** "No RTC on this machine" is
   reported; it is not counted as a green wake.
5. **One QEMU per machine.** Sleep gates on the host port are host tests; the
   x86-64 gate follows the one-emulator rule like every other.
6. **A lane commits and pushes after every step.** Sleep and wake are slow to
   reproduce and smell of timing; the commit is the record.
