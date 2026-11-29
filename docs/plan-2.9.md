# 2.9 "Moonlit Night": the machine sleeps and wakes

* Kuindzhi, *Moonlit Night on the Dnieper*, 1880 (`docs/release-names.md`).
* The machine sleeps under the night and wakes when it is called, with its state
  intact. The wearable is not a new product; it is the board behaving like a
  thing a person can carry.
* 2.8 gave the machine a voice on the network; 2.9 gives it a day and a night.

## The one criterion

The release is done when this sentence is true and proven by a gate:

> the machine enters deep sleep, wakes by the RTC alarm at the time it was
> given, and returns to the same state it had before sleep, without loss of the
> files it committed.

"Same state" means the running session, the clock, and the committed volume
state; it does not mean RAM contents that were never written to durable storage.

## Lanes

A lane is done when its gate is green. Board lanes name the hardware they need;
a lane without the hardware is marked as blocked by hardware, not silently
green.

### The wearable

| Lane | Work | Gate |
|---|---|---|
| **W1 RTC alarm and deep sleep** | Program RTC alarm, deep sleep. | board: short alarm, sleep. |
| **W2 Microphone** | Board I2S/PDM capture, bounded buffer | capture level; fixed duration |
| **W3 IR driver** | `drv_ir` sends/receives IR frames with. | transmit gives expected frame. |
| **W4 Factory reset** | Reset `/etc` and user settings to image. | after reset configs match. |
| **W5 Enclosure modes** | LED/IR share G19; modes define pin. | mode switch changes. |

### The edges

| Lane | Work | Gate |
|---|---|---|
| **E1 Power-loss honesty** | Deep sleep and factory reset are. | cut/power-loss around. |
| **E2 Hardware matrix** | Each board lane names hardware. | `device-test.sh` or board. |

## What is not in 2.9

* No speech recognition, no keyword model, no cloud audio.
* No WiFi power policy beyond what the driver already does; radio power is its own
  lane when WiFi association exists.
* No wearable UI redesign beyond the mode table and the existing display.
* No battery fuel gauge model beyond the curve the tree already has; see
  `docs/debts.md`.
* No secure erase guarantee stronger than the filesystem and flash can provide.

## The rules that cost us days

1. **A gate that says "answered nothing" must bring a dump.** A sleep/wake hang
   without a wake-reason log is not a result.
2. **Diagnostics are off by default.** Wake traces and IR frame dumps are behind
   a flag; they must not flood the serial line during normal sleep.
3. **One source of truth per fact.** The enclosure mode table lives in one place;
   the doc and the command read it, they do not redefine it.
4. **Hardware absence is a skip, not a pass.** "No receiver" is reported; it is
   not counted as a green receive test.
5. **One QEMU per machine.** Board tests do not use QEMU, but host/x86 gates in
   the same release still follow the rule.
6. **A lane commits and pushes after every step.** Hardware work is slow to
   reproduce; the commit is the record.
