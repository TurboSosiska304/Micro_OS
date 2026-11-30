# 2.7 "Knight at the Crossroads": a program is a file

* Vasnetsov, *Knight at the Crossroads*, 1878 (`docs/release-names.md`).
* A program stands at the stone and takes its road: a format the loader reads, an
  owner the filesystem names, and a shell that is a file like any other program.
* 2.6 closed the disk and the diagnosis; 2.7 makes the userland real.

## The one criterion

The release is done when this sentence is true and proven by a gate:

> a person builds a program outside the kernel tree, puts it into the image as a
> file, and the machine runs it without the kernel being rebuilt.

The proof is a program that is not in the kernel image, installed through the
normal file and package path, executed by name, and observed to read its `argv`,
its `envp`, and its file mode.

## Lanes

A lane is done when its gate is green. A lane that needs a syscall number takes
the next free number and updates `docs/syscall-abi.md` and its tests in the same
change (the ABI rule of `AGENTS.md`).

### Programs

| Lane | Work | Gate |
|---|---|---|
| **P1 Format and loader** | `execve` loads MOX1 (ADR 0005, 0016 | right argv; bad image refused |
| **P2 Per-file uid, gid, mode** | Inode carries uid/gid/mode. | no-`x` -> `EPERM` execve (the code of this ABI, `docs/syscall-abi.md`: POSIX would say `EACCES`, and the frozen table wins). |
| **P3 The shell as a program** | Shell is a `/bin` program; | after boot shell is a |
| **P4 `/bin` loaded on demand** | `/bin` is files on the volume. | gate program not in kernel. |

### The edges

| Lane | Work | Gate |
|---|---|---|
| **E1 The syscall edge** | `execve`/`chmod`/`chown`/`stat`/pat. | bad-pointer/bad-image tests. |
| **E2 Port contract** | Port that cannot run says so; x86-64 | `make test`, `x86-smoke` |

## What is not in 2.7

* No per-process address space with an MMU; the x86-64 user window and paging
  work that exists is used, but full MMU isolation is 3.0.
* No `setuid` execution beyond the metadata the filesystem stores, unless a
  separate lane proves it; the identity transition is a security boundary and
  needs its own gate.
* No dynamic linker, no shared libraries, no ELF loader. MOX1 is the format.
* No package signature trust chain beyond what `pkg` already has; 3.0 carries the
  signed package/update line.
* No shell job control beyond what already exists, unless it falls out of P3.

## The rules that cost us days

1. **One QEMU per machine.** An orphan QEMU makes the next gate lie.
2. **The ABI is a contract.** A new syscall takes the next free number, is added
   to `docs/syscall-abi.md`, and gets a test in the same commit.
3. **A bad pointer is `EFAULT`, not a panic.** The edge copies or checks; it does
   not trust the caller.
4. **One source of truth per fact.** The format is described by the header and
   the loader code; the plan names the files, it does not copy the struct.
5. **Diagnostics are off by default.** Loader traces go behind a flag.
6. **A gate that says "answered nothing" must bring a dump.** A program that
   hangs the machine is a bug report, not silence.
7. **A lane commits and pushes after every step.** Small steps make a bad loader
   change bisectable.
