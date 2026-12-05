# 3.0 "Ninth Wave": after the storm, a boundary

* Aivazovsky, *The Ninth Wave*, 1850 (`docs/release-names.md`).
* The morning after the storm: the machine survives, but survival is not enough.
  3.0 draws the boundary - an address space, a protection rule, an update that
  can be trusted, and a package that carries its proof.
* This is the major where the contracts may move. The number is the promise; the
  name is the warning and the light.

## The one criterion

The release is done when this sentence is true and proven by a gate:

> a user program cannot read the memory of the kernel or of another program, and
> the test that proves it fails before the fix and passes after it.

The proof is not a code review. It is a test that runs a program which attempts
the forbidden read and observes `EFAULT`, a fault signal, or the documented fault
path - never the bytes it asked for.

## Lanes

A lane is done when its gate is green. A lane that changes a contract updates
`docs/syscall-abi.md`, the ADR, and the tests in the same change.

### Protection (the theme)

| Lane | Work | Gate |
|---|---|---|
| **M1 Per-process address spaces** | MMU per process; kernel | kernel/other read -> |
| **M2 SMEP/SMAP and the fault boundary** | SMEP/SMAP back where CPU has | `make mmu-smoke` passes |
| **M3 The page fault contract** | Fault handler reports vector. | fault-injection produces. |

### The system above the boundary

| Lane | Work | Gate |
|---|---|---|
| **S1 GPU after software 3D** | Software 3D reference; GPU after it | scene matches reference |
| **S2 Auto-update of the installed system** | Installed system fetches. | update smoke: signed. |
| **S3 `pkg` with signature** | Packages carry signature `pkg`. | `pkg install` accepts signed. |

## What is not in 3.0

* No promise that every port has an MMU. A port without an MMU names its limit; it
  does not pretend to pass the 3.0 isolation gate.
* No new filesystem format unless it is required by the update or protection work.
* No SMP by default unless the K8 debts are closed; SMP stays a build flag until
  its own gate is green.
* No browser, no GUI toolkit rewrite, no sound stack redesign.
* No compatibility break without a migration note. The number may break
  contracts; the release notes must say which ones and how.

## The rules that cost us days

1. **A gate that says "answered nothing" must bring a dump.** A fault that
   triple-faults the machine is a missing diagnostic, not an acceptable test
   outcome.
2. **One QEMU per machine.** MMU smokes are fragile under orphan QEMU.
3. **Diagnostics are off by default.** Fault traces are behind a flag; the normal
   boot is quiet.
4. **One source of truth per fact.** The ABI, the port contract, and the fault
   format each have one document.
5. **The protection test is the criterion.** No amount of "it should work"
   replaces the program that tries the forbidden read.
6. **A lane commits and pushes after every step.** A protection change that
   breaks boot must be bisectable to one commit.
7. **A contract break is written down before it lands.** The ADR and
   `docs/syscall-abi.md` move in the same change as the code.

## What this release ships (the scope, 4 December 2026)

The owner's decision: 3.0 ships what is already started or almost done, and the
rest goes to the releases written down in `docs/roadmap-to-3.5.md`. The
criterion above does not move.

| In 3.0 | Gate |
|---|---|
| The isolation of ADR 0007/0052, with the test the criterion asks for | `x86-isolation-smoke`: program B reads a known address of program A -> `EFAULT`, A stays alive |
| `mmu-smoke` in the cloud | 53 checks, `ci.yml` |
| The installer of a person: the plan before the write, a wrong `--yes`, the disk it booted from, a foreign volume | `x86-installer-smoke`, `x86_install_smoke`, `x86_install_boot_smoke` |

**MOX v2 does not ship in 3.0.** The owner's decision of 5 December: the
versions are not broken to squeeze a feature in - the loader (P2), the v2
image and the removal of the MOX1 reader are the work of 3.1, where
`docs/roadmap-to-3.5.md` names them. The criterion of 3.0 is the isolation,
and that is the only thing it promises.

**Named, not hidden:** the promise of ten debts by 3.0 is not kept - D1 and D2
are closed, the other eight move to 3.1 together with the promise itself. Auto
update, the signed `pkg` gate, WiFi association and GPU compositing are not part
of 3.0 and are the themes of 3.1-3.3.
