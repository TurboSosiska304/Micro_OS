# The road from 3.0 to 3.5

The owner's decision of 4 December 2026: **3.0 ships what is already started or
almost done; everything else goes to the releases after it.** The criterion of
3.0 does not move (a program cannot read the memory of the kernel or of another
program, proven by a gate that failed before the fix), and neither does its
honesty: a lane that is not green is named in the release notes, not dressed as
done.

A release below is a theme and a set of lanes with gates. The exact lanes are
chosen again when the release starts; this file says what belongs where, so a
lane has a home and the ground does not shift under a release that is being
finished.

## 3.0 — the boundary (in flight now)

| Lane | Gate |
|---|---|
M1 per-process address spaces | `x86-isolation-smoke`: program B reads a known address of program A -> `EFAULT`, A stays alive |
M2 SMEP/SMAP and the fault boundary | `mmu-smoke` 53/53, in the cloud ci |
M3 the page-fault contract | the fault line names vector, address and `EFAULT` |
MOX v2, phase P2 (the loader) | `x86-dyn-smoke` (five conditions) + `x86-nolib-smoke` |
The installer of a person | `x86-installer-smoke`, `x86_install_smoke`, `x86_install_boot_smoke` |

**Explicitly not in 3.0, and named in its notes:** the promise of "ten debts by
3.0" (2 of 10 are closed: D1, D2; the other eight move to 3.1), auto-update,
`pkg` with a verified signature as a gate, WiFi association, GPU compositing.

## 3.1 — the update (the debts and the proof)

**Priority of the owner (5 December 2026):** the release is about **the strong
libc** and **`pkg` with a checked signature**. Both are the requirement, with a
gate each. The debts are closed **when the chance comes** - they are not a
promise of this release any more and they never block it.


The release of a system that can be trusted to change itself.

* **The eight debts of `docs/plan-debts-3.0.md`** (D3 permissions on the way
  down, D4 `readlink`, D5 `printf` of a float, D6 ext2 on the board, D7
  `SIGWINCH`, D8 scroll region, D9 honest `ESRCH`/`EEXIST`, D10 a wider `envp`),
  one lane each, one gate each. The promise of ten debts is kept here.
* **`pkg` with a signature that is checked**: a gate that installs a signed
  package and refuses an unsigned or a tampered one, over the real index.
* **The strong libc, part one**: the POSIX-conformance gate
  (`x86-libc-posix-smoke`) - `stat` fields, `utime` round trip, `opendir`,
  `glob`, file `mmap` + `msync`, `printf` widths, `errno` names.
* **MOX v2 everywhere**: the loader of P2 lands here (`x86-dyn-smoke`,
  `x86-nolib-smoke`), every program of the image is built as v2, and the last
  MOX1 reader is removed in its own commit with the gate "the image carries no
  v1". The owner's decision: 3.0 does not carry it, the versions are not
  broken to fit it in.

## 3.2 — the radio

The release where the machine is on a network a person can use.

* **The 8265 to ALIVE on metal**: the metal run, then the firmware, the RX ring
  and the ALIVE notification (W4), gated by the line `ALIVE status 0xcafe`.
* **Association and scan** (W5): connect to a known network, list the networks
  around, honest failures for a wrong key.
* **A server, not only a client**: the HTTP server of the plan, a page served
  from the machine and fetched by another.
* **The clock**: NTP at boot with a time zone in `/etc`, the hour right after a
  sleep (S2 of 2.9).

## 3.3 — the device

The release of the graphics that are not a promise.

* **The blitter in the compositor**: `ui_blit_frame` moves a finished frame with
  `XY_SRC_COPY_BLT`, the fence is waited on, and the gate compares the composed
  scene byte for byte with the software reference.
* **The plane**: the panel set up by our own driver (no firmware), the same
  picture on the panel and in the frame.
* **The 100 000 operations**: the demonstration of `docs/achievements.md`, run
  by the GPU, with the number in the log.
* **Video from the network** (first light): one demuxer, one decoder, a frame
  path that keeps up.

## 3.4 — the programs

The release of the software other people wrote.

* **The strong libc, part two**: `ncurses` (or our own curses) and `nano`;
  wide characters and locale; the list of gaps that `less` and `nano` name.
* **`git`**: it needs the permissions, the symlinks, `mmap` of a file and a real
  `fork`/`exec`, all of which the releases above build; the gate is
  `init`/`add`/`commit`/`log` on the machine.
* **The package repository** `microos-progs`: the copyleft programs live there
  (ADR 0025), each with a source digest and a patch, each installed by `pkg`.
* **Post-quantum, first step** (`docs/plan-pq.md`): the key exchange of the
  package and TLS paths, measured, not promised.

## 3.5 — the many cores

The release of the second processor, if the debts let it.

* **The K8 table of `docs/debts.md`**: I/O APIC, the wake IPI of the scheduler,
  the FPU state of a task, the guard page of the stack - each with its gate.
* **SMP on by default** for the x86-64 machine, with `make test-smp`,
  `make soak-smp` and `make x86-smp-smoke` in the cloud gate.
* **KPTI**, if it is worth its price: measured, with the number of a syscall
  before and after, and the ADR that says why.
* **The board**: one lane, as ADR 0018 says - kept, not grown.

## The rules that hold across all of them

1. A lane is done when its gate is green, and the gate must be able to fail.
2. A gate that the cloud does not run is not a gate: every release moves its new
   gates into `ci.yml` in the same change.
3. The old format, the old ABI and the old command stay until a gate proves the
   new one and a note says how to migrate.
4. An achievement never blocks a release; a release note that hides a red gate
   is worse than a late release.

## 3.6 — the voice of the machine

This release is not in the title of this file yet, and it is written here so the
audio work has a home and a gate with a number in it.

* **The HDA controller** of the laptop (`8086:9d71`): PCI BAR0, `GCAP`, `GCTL`,
  `STATESTS`, `INTCTL`, reset and enumeration of the codec on the link.
* **The codec verbs**: `GET_PARAMETER`, `SET_STREAM_FORMAT`,
  `SET_CONVERTER_STREAM_CHANNEL`, `SET_AMP_GAIN`, `SET_PIN_WIDGET_CONTROL` - one
  output, one format, 48 kHz, 16 bit, stereo.
* **PCM**: buffers in memory, a buffer descriptor list, the interrupt of the
  end of a buffer, and a program that writes a WAV file.
* **`/bin/music`**: the generator of the gate - see below. It is ours: a few
  hundred lines of additive synthesis, no dependency.

### The gate of 3.6: ten seconds of music, not a sine

A single sine proves a wire; music proves a stream, a clock and a mixer.

1. `/bin/music` writes ten seconds of **Bach** - the first bars of the Prelude
   in C major (BWV 846), each note a sum of **two or three sinusoids** (the
   fundamental and its first harmonics, with a short attack and release), 48
   kHz, 16 bit, stereo, a WAV of 1 920 000 bytes.
2. The machine plays it through the speakers.
3. The laptop records it with **its own microphone** for those ten seconds.
4. The gate compares the recording with the score: for every 100 ms window the
   **strongest spectral peaks** must fall on the frequencies of the notes
   written for that window (tolerance 1 %), and the **order** of the notes must
   match. A single peak, a wrong octave or silence fails the gate.
5. The file itself is checked before playing: length, rate, channels, and the
   number of non-zero samples.

A gate that cannot fail is not a gate: if the speakers are muted, if the stream
stops at the second bar, or if the notes come out in the wrong order, the
recording disagrees with the score and the gate is red.

### What is not in 3.6

No mixer UI, no volume policy beyond one gain, no HDMI audio, no microphone
capture as a feature (it is used by the gate and only there), no sound on the
board beyond the buzzer it has.
