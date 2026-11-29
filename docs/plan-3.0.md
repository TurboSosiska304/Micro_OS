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
