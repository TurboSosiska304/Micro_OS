# ADR 0061 - MOX v2: a shared libc and dynamic linking

* Status: proposed
* Date: 2026-12-04

## Context

A program of Micro OS is a flat `MOX1` image: a 32-byte header, the text, the
initialised data and a zeroed part, linked at a fixed address and copied or
demand-paged into the window of the port (`components/kernel/include/kernel/exec.h`,
`components/kernel/src/exec.c`, `ports/port_x86_64/src/port_exec.c`). The format
is version 2, the magic is `MOX1` (`0x31584F4D`), and the header carries
`magic, version, flags, entry, text_size, data_size, bss_size, arch`
(`exec.h:43-47,101-175`).

Every program is linked statically against the user libc
(`components/libc/user/`, ADR 0016): `_start` (`src/start.c`) takes `argc, argv,
envp` (and the door on Xtensa), each wrapper in `src/syscall.c` is a thin layer
over `int $0x80` / the Xtensa door, and the rest of the library - strings,
stdio, malloc, dirent, regex, getopt, ... - is compiled into the image of the
program. The link is `-nostdlib -static -no-pie` with `--build-id=none -N`
(`tools/link_program.sh:206-214`), and `tools/mkprog.sh` slices the ELF into the
flat MOX image (`mkprog.sh:435-453`).

The cost is duplication. Once `less` works, ports are frozen (owner decision):
the system must not grow by "add one more libc symbol for port N+1", but by a
shared libc and a dynamic link. This ADR decides the shape of MOX v2 and the
loader; it does not implement it.

### Measurements (from the tree, build artifacts)

Measured on 2026-12-04 from `build-x86-all`, `build-x86`, `build-x86-net`,
`build-x86-disk` against `release_candidate` `07c9c60f`. MOX header fields read
directly (`text/data/bss` are the padded segment sizes `mkprog.sh` writes;
`file` is `32 + text + data`). "libc" bytes are estimated by `nm -S --defined-only`
symbol-size classification against names defined in `components/libc/user/src/*.c`
and `__ulibc_*` internals; it is an approximation (gc-sections per program,
alignment/padding not attributed, static helpers may be missed). Union is the
max observed size per libc symbol name across all measured ELFs.

| Scope | Programs | Total file | Avg file | Total text | Total data | Total bss |
|---|---:|---:|---:|---:|---:|---:|
| `tools/x86_image.py` `PROGRAMS` (deduped) | 99 | 8,797,920 B | 88,867 B | 3,777,440 B | 5,017,312 B | 19,248,108 B |
| `build-ports/programs/*.mox` (ports) | 16 | 225,888 B | 14,118 B | 216,928 B | 26,560 B | 3,951,860 B |

Libc duplication estimate (`PROGRAMS`, nm classification, 99/99 ELFs found):

| Metric | Value |
|---|---:|
| libc text+ro, summed over all programs | 1,206,574 B |
| app text+ro, summed over all programs | 2,310,753 B |
| libc share of text+ro | 34.3% |
| libc data (nm-classified) | 0 B |
| libc bss (nm-classified) | 1,328 B |
| union of libc symbols used by any program | 356 symbols, 62,608 B |

Selected per-program examples (file/text/data/bss from MOX header, libc/app text
from nm):

| Program | file | text | data | bss | libc text+ro | app text+ro | note |
|---|---:|---:|---:|---:|---:|---:|---|
| `crash` | 4,240 | 4,064 | 144 | 8 | 0 | 258 | raw door, no ulibc |
| `hello` | 4,288 | 4,064 | 192 | 0 | 0 | 2,014 | raw door, no ulibc |
| `cat` | 37,792 | 32,736 | 5,024 | 133,800 | 25,371 | 3,609 | sbase-style, libc-heavy |
| `sed` | 55,776 | 45,024 | 10,720 | 527,296 | 25,480 | 15,167 | |
| `procs` | 54,944 | 49,120 | 5,792 | 68,256 | 39,466 | 6,375 | large libc slice |
| `sqlite3` | 858,656 | 688,096 | 170,528 | 791,112 | 39,187 | 648,501 | own code dominates |
| `zstd` | 450,656 | 409,568 | 41,056 | 984,480 | (large app) | | |
| `big` | 4,208,704 | 12,256 | 4,196,416 | 1,232 | (data-dominated) | | |

Interpretation: a shared libc removes duplicated libc text/ro from programs that
link ulibc. The duplicated libc text+ro is ~1.21 MB summed over 99 programs;
the union of libc symbols actually used is ~62.6 KB. A single shared `libc.mox`
containing that union would therefore save roughly **~1.14 MB of text/ro** on
disk across the measured `PROGRAMS` set (1,206,574 - 62,608 = 1,143,966 B, ~13.0%
of total MOX file bytes), plus smaller per-program data/bss overheads not fully
captured by nm classification. Programs that do not link ulibc (`hello`, `crash`,
`fork`, `badptr`, most `mmu_*`, etc.) gain nothing and must keep working
unchanged.

## Decision

### Summary

MOX v2 adds **optional dynamic linking** for a single system library,
`/lib/libc.mox`. The kernel loader resolves undefined symbols **eagerly at exec
time**, before the program enters user mode. The shared libc is mapped at a
**fixed virtual address** in every program address space. Relocations are a
small explicit set applied by the kernel; the initial binding writes a writable
GOT/data slot, never text, preserving W^X. Per-task libc state (errno, stdio,
locale, atexit, malloc arena metadata) stays **per task**; libc code/ro is
shared. Static MOX images remain valid and are the compatibility path.

The answers below are the requested decisions.

### 1. Where does the resolver live: kernel (`exec.c` / port exec) or userland (`/bin/ld.mox`)?

**Decision: kernel-side resolver, in the exec/load path (portable decision in
`kernel/exec` + `kernel/mm`, port mapping help where needed), not `/bin/ld.mox`.**

Arguments for kernel resolver:

- The load path already exists in the kernel: `k_exec_parse`/`k_exec_run`
  (`components/kernel/src/exec.c:63-322`) validate and hand an image to the
  port; the x86-64 port creates a space, maps text/data/bss/file-backed regions,
  audits W^X, installs restorer/stack and enters ring 3
  (`ports/port_x86_64/src/port_exec.c:740+`, `k_mm_image` at
  `components/kernel/src/mm.c:928`). Adding symbol resolution is an extension of
  "load an image" not a new trust domain.
- No memory protection / no security isolation boundary is the stated system
  property for this design. A userland `ld.mox` would not gain a security
  sandbox; it would only add bootstrapping complexity.
- Bootstrap problem: a dynamic `ld.mox` would itself need libc or a carefully
  static minimal runtime. A static `ld.mox` would duplicate libc again.
- Failure mode is cleaner: the kernel can refuse an image with a clear exec/load
  error before entering user mode (`ENOEXEC`/`EINVAL`/`ENOENT` path), same as
  today's bad-header path (`exec.c:89-176`).
- File-backed demand paging already goes through kernel `k_mm_*`
  (`kernel/mm.h:129-150`, `port_exec.c:916-936`); mapping one more
  file-backed object (libc) fits the same model.

Arguments for userland `/bin/ld.mox`:

- Keeps kernel smaller and moves policy/format complexity out of ring 0.
- Easier to update libc loader independently of kernel.
- Traditional Unix shape; can support richer features later.

Why not now: the complexity cost is real (bootstrap, two-stage exec, arguments/
auxv/env handoff, error reporting), while the security benefit is absent in this
system. The kernel already owns the MMU/page-fault/load contract for programs.

**Recommendation:** kernel resolver. The format parsing/validation stays in
`kernel/exec`; object mapping/relocation application may live in a small
`kernel/dyn` or `kernel/moxdyn` unit called by exec/port exec. The port
provides mapping primitives it already has (`k_mm_map`, `k_mm_touch`,
`k_port_mm_*`).

### 2. Eager or lazy binding?

**Decision: eager binding at exec/load time.**

Eager binding resolves every imported symbol before the program's first
instruction runs. The loader walks the program's import table, finds each symbol
in the shared libc export table, applies relocations, and fails the exec if any
required symbol is missing.

Arguments for eager:

- Deterministic failure: missing symbol is `ENOEXEC`/`EINVAL` at exec, not a
  crash at first use deep in program execution.
- Simple debugging: no PLT stubs, no resolver state, no "first call" side
  effects.
- W^X compatible by construction. On x86-64 the port audits W^X before entry
  (`port_exec.c:989-997`, `kinfo("x86-64: the map of a program is W^X")`).
  Lazy binding typically patches PLT/GOT; patching executable text would violate
  W^X, and even patching GOT requires writable data pages. Eager binding can
  write GOT/import slots once during load (before or as writable data mapping)
  and then leave them read-only if desired; simplest is writable GOT in data,
  no text patching.
- No concurrency/signal/reentrancy concerns from a runtime resolver.
- Cost is small: relocation count is proportional to imports/call sites, done
  once at exec. Programs already pay exec/load overhead.

Arguments for lazy:

- Faster startup for large libraries with many unused symbols.
- Standard on ELF systems.

Why not now: Micro OS has one shared library, small programs, no isolation gain,
and W^X is a hard invariant. Lazy binding's main benefit (large unused surface)
is reduced by the fact that we control libc and can keep exports tight. The
union of libc symbols used by all measured programs is 356 symbols / ~62.6 KB,
so binding the needed subset eagerly is trivial.

**Recommendation:** eager. A future `MOX3` may add lazy PLT/GOT if a real
measurement justifies it; it must not patch executable pages.

### 3. Addresses: fixed VA for `libc.mox`, programs in `0x10000000` window, or PIC with relocations?

**Decision: fixed virtual address for `libc.mox` in every program address
space; programs remain fixed at the existing window base. No PIC requirement for
the initial v2.**

Current layout (`ports/port_x86_64/include/port_x86_64.h:882-924`):

| Constant | Value | Meaning |
|---|---:|---|
| `PORT_X86_64_USER_BASE` | `0x10000000` (256 MiB) | program window base |
| `PORT_X86_64_USER_LIMIT` | `0x1C000000` (448 MiB) | window limit, 192 MiB window |
| `PORT_X86_64_USER_PHYS` | `0x04000000` (64 MiB) | phys arena base |
| `PORT_X86_64_USER_ARENA` | 192 MiB | arena/window size |
| `PORT_X86_64_USER_TOP` | base + restorer offset | heap/mmap ceiling below stack/restorer |
| user stack | 64 KiB initial, 1 MiB room | grows down on fault |
| restorer page | 1 page below guard | kernel-installed |

`k_mm_image` places image regions at `PORT_X86_64_USER_BASE`
(`components/kernel/src/mm.c:928+`); heap starts after image; mappings grow
above heap below `k_port_mm_top()` (`kernel/mm.h:16-30`).

Recommendation:

- Reserve a fixed VA range for the shared libc inside the user window, below
  `USER_TOP` and away from the program image/heap growth. A concrete candidate
  is a page-aligned range near the top of the mappable area but below the
  restorer/guard/stack, e.g. a dedicated `PORT_X86_64_LIBC_BASE` carved from the
  window with an explicit max size. The exact number is an implementation detail
  to fix in the v2 implementation patch; the invariant is: **same VA in every
  process, mapped read-only/shared for text/ro, private per-task for data/bss
  pages after COW/write as needed**.
- On x86-64 with per-process page tables (`port_exec.c:4-16`), same VA can map
  same physical frames for shared read-only segments - this is the main memory
  win beyond disk dedup.
- Programs keep their current fixed base and MOX layout. Dynamic programs gain
  an import table; they are not PIE.
- PIC/ET_DYN-style relocation of libc itself is not required for v1 of MOX v2
  because there is one libc, one fixed VA, and no ASLR. It can be added later
  if we need multiple libs or address randomization.

Tradeoff: fixed VA means one libc slot and no flexible placement. That is
acceptable for a single system libc on a small OS. It avoids RELATIVE
relocations for libc text/data and keeps loader simple.

### 4. Symbol table: custom compact format or ELF `.dynsym`/`.rela` subset?

**Decision: custom compact MOX symbol/import format, not ELF dynsym/rela.**

Arguments for custom compact format:

- The current loader is deliberately not ELF (`exec.h:3-10`): "The format is
  ours and not ELF because the loader of Linux is a chapter of its own...". The
  same constraint applies: small, auditable, no ELF parser in kernel.
- We need only a small subset: exported symbol name -> address/size/type, and
  imported symbol name -> relocation sites. ELF dynsym/dynstr/hash/gnu-hash/
  rela/plt/got is a large surface.
- A compact format can be fixed-size records + string table + small hash/index,
  easy to validate, bounds-check, and demand-page.
- Debugging is easier with a purpose-built `moxdump`/`readelf`-like tool in
  `tools/` that prints human-readable names and relocations.

Arguments for ELF subset:

- Reuse binutils/objdump/readelf knowledge and tooling.
- Easier future compatibility if we ever take ELF objects.

Why not now: ELF subset drags in format complexity and tool expectations; our
kernel loader and mkprog are custom shell/C tools. We control both sides.

**Recommended v2 shape (design level, to be frozen by implementation ADR/patch):**

- `libc.mox` export table: count, hash or sorted-name index, string table,
  entries `(name_off, value_off, flags)`. Value is offset from libc base.
- Program import table: count, entries `(name_off, reloc_kind, patch_off)`.
  Name is interned/deduped; multiple relocations may reference same symbol.
- Tables live in a dedicated loadable/read-only section or a trailer referenced
  by header fields/extended header. They must be bounds-checked like segments.
- No symbol versions, no ELF hash tables, no PLT generation in kernel beyond
  GOT-slot fixups.

### 5. Relocations: exact `R_X86_64_*` set and eager behavior

Initial x86-64 relocation set for v2 (minimal, extend only with evidence):

| Relocation | Meaning | Eager handling | W^X / notes |
|---|---:|---|---|
| `R_X86_64_NONE` | no-op | ignore | keeps table parsing simple |
| `R_X86_64_64` | `S + A`, 64-bit absolute | write 64-bit value into data slot | used for data pointers/GOT-like entries; patch target must be writable data/NX |
| `R_X86_64_PC32` | `S + A - P`, 32-bit PC-relative | write 32-bit signed value | used by calls/jumps if code patched; **forbidden in executable text** under W^X. Allowed only in data or in a pre-entry writable fixup window that is never executable. Prefer GOT/64 for v2. |
| `R_X86_64_PLT32` | like PC32 for PLT call | treat as PC32 to resolved symbol, or reject in v2 | if emitted by compiler, loader must map to GOT+indirect call pattern or reject. Do not patch text. |
| `R_X86_64_GLOB_DAT` | GOT entry = `S` | write symbol address into GOT slot | primary eager mechanism; slot in writable data, can be remapped RO after load if desired |
| `R_X86_64_JUMP_SLOT` | PLT/GOT slot = `S` | same as GLOB_DAT under eager binding | no lazy resolver; slot becomes final address at load |
| `R_X86_64_RELATIVE` | `B + A`, base-relative | add base to slot | needed only if libc/program is load-address relative; not needed for fixed-VA v2 but cheap to support and useful for future PIC |

**Decision:** support `R_X86_64_NONE`, `R_X86_64_64`, `R_X86_64_GLOB_DAT`,
`R_X86_64_JUMP_SLOT` first. `R_X86_64_RELATIVE` is accepted for
forward-compatibility (trivial). `R_X86_64_PC32`/`PLT32` in executable text are
**rejected** at load time because W^X forbids text patching (`port_exec.c:989-997`,
`k_mm_prot_allowed` in `kernel/mm.h:94-98`). If compiler output produces them,
the build must use GOT-relative/indirect call model for dynamic imports (toolchain
flag/design in implementation phase).

This keeps eager binding W^X-clean: only writable data/GOT slots are written.

### 6. libc data: one instance per task or per system?

**Decision: per-task mutable libc state; shared read-only libc code/ro; shared
physical pages for clean text/ro only.**

Current static model: every program contains its own libc data/bss - `errno`
(`components/libc/user/src/errno.c`), stdio FILE state (`src/file.c`), malloc
arena metadata (`src/malloc.c`, `ULIBC_HEAP_SIZE` default 256 KiB per
`ulibc.h`/libc.md), atexit handlers, getopt state, locale, environ pointer,
cwd/path caches, etc. `start.c` sets `environ`/`__ulibc_environ`.

If libc mutable data were one instance per system, it would break:

- `errno`: concurrent/independent tasks would clobber each other's error.
- stdio buffers/FILE state: descriptors and buffering are per process/task.
- malloc heap/metadata: two tasks would corrupt one allocator.
- atexit handlers: exit of one task would run another's handlers.
- getopt/reentrancy state, locale state, static buffers (`strtok`-like APIs if
  added), `getcwd` caches.
- signal/fork/exec interactions.

Therefore the shared libc object must be split into:

| Part | Mapping | Sharing |
|---|---|---|
| `.text`, `.rodata`, export table | read-only, NX/exec as appropriate | shared physical pages across tasks, same VA |
| `.data` | writable, NX, private | per-task; initially copied/COW from template |
| `.bss` / per-task libc runtime block | writable, NX, private | per-task, zeroed on load |

Implementation shape: `libc.mox` has segments like a normal image; loader maps
text/ro shared, data/bss private per task. Per-task libc state may live in the
libc data/bss segment or in a kernel-provided per-task user TLS-like block; for
v2, keep it simple: libc data/bss is per-task mapping of libc image's data/bss.

The kernel must not keep one global mutable libc state.

### 7. Versions: ABI integer in `libc.mox` header, no symbol versioning

**Decision: integer ABI/version gate in libc/program headers; no symbol
versioning in v2.**

- `libc.mox` carries an ABI version (e.g. `libc_abi` or header version bump) and
  the kernel refuses a program requiring a newer libc ABI than the loaded libc.
- Program dynamic header carries required libc ABI major/minor or exact integer.
- No GNU-style symbol versioning (`foo@LIBC_1.2`) in v2: too much format and
  lookup complexity.

Is one integer enough for a year? Yes, if disciplined:

- Additive exports are backward compatible: old programs run against newer libc.
- Removing/changing symbol signature/semantics requires ABI bump and
  compatibility window (keep old symbol name as alias where possible).
- The libc is system-owned and built from the same tree/release; we are not
  supporting arbitrary third-party libc binaries.
- We already have a frozen syscall ABI discipline (`kernel/ksys.h`, ADR 0006).
  Dynamic libc ABI gets the same discipline: append-only exports within ABI
  major, bump major for breaks.

Risk: one integer is coarse. Mitigation: reserve `minor` field for additive
exports; loader checks `program.minor <= libc.minor` when major matches.

### 8. Backward compatibility: old static `.mox` continue to work

**Decision: static MOX remains valid; dynamic is opt-in by format flag/version.**

Current format: version 2, flags known `WX|SETUID` (`exec.h:45,57-73`), arch
x86-64/Xtensa, fixed 32-byte header. `k_exec_parse` rejects unknown flags and
unknown versions (`exec.c:100-123`).

v2 plan:

- Bump MOX format version to 3 for dynamic programs, **or** define a new known
  flag bit (e.g. `K_EXEC_FLAG_DYNAMIC`) and an extended header/trailer referenced
  safely. Preferred: **version 3** for dynamic images, because dynamic linking
  changes loader semantics (imports, relocations, libc dependency) and unknown
  old kernels must reject it cleanly. Static images remain version 2.
- `k_exec_parse` accepts version 2 exactly as today and version 3 when dynamic
  fields validate. A kernel without v2 support already rejects unknown version
  (today: "this kernel reads version 2"), which is the right failure.
- Static images are loaded by the existing path unchanged. No relocation table,
  no libc dependency.
- `libc.mox` itself may be a version 3 image with export table; or a dedicated
  variant identified by flag/version. It is not executed as a normal program.

When can static path be removed? Not in v2. Removal only after: all in-tree
programs are dynamic, all ports/smokes pass, and external/static image
compatibility period is explicitly declared in a release note/ADR update. Until
then static is a first-class format.

## Consequences

### Good

- Programs stop carrying duplicated libc text/ro; measured union is ~62.6 KB vs
  ~1.21 MB duplicated across 99 programs.
- libc grows once, not per-port symptom. New libc symbols become available to
  all dynamic programs after libc rebuild.
- Eager kernel-side resolution gives deterministic failures and keeps W^X.
- Fixed VA + shared read-only pages gives disk and RAM sharing on x86-64.
- Static MOX remains supported; rollout can be incremental.

### Bad / costs

- Loader complexity moves into kernel/exec/mm path; needs careful bounds
  checking and W^X audit.
- One shared libc VA slot consumes window address space.
- Per-task libc data/bss still duplicated in RAM (small compared to code).
- Custom format means custom tools (`mkprog`/linker/tooling changes in impl).
- Two formats/paths to test until static is retired.

## What is not in this ADR / implementation

- No kernel code, no `exec.c`/`port_exec.c`/`mkprog.sh`/`link_program.sh`
  changes.
- No lazy binding, no PLT patching, no symbol versioning.
- No dynamic loading of arbitrary user libraries (`dlopen`); only system libc.
- No PIC/PIE requirement for all programs.
- No Xtensa dynamic-link implementation detail beyond keeping format extensible;
  x86-64 is the first target.
- No roadmap/release plan edits.

## Implementation gates (for the follow-up)

1. **`x86-dyn-smoke`**: a dynamic program with no libc text in its image loads,
   resolves imports from `/lib/libc.mox`, runs, and exits 0. Compare against
   static equivalent behavior.
2. **Missing libc / missing symbol negative tests**: absent `/lib/libc.mox` ->
   clean exec error (`ENOENT`/`ENOEXEC` as decided), no crash/panic; unresolved
   required symbol -> clean `ENOEXEC` with diagnostic. No partial user entry.
3. **W^X preserved**: loader audit passes; no relocation writes executable text;
   `mmu-*` style smoke remains green.
4. **Size proof**: dynamic program file size is smaller than static by at least
   the measured libc text+ro it previously carried (report per program; aggregate
   saving reported). `libc.mox` size is bounded and reported.
5. **Static compatibility**: all existing version 2 static MOX programs still run
   unchanged (`x86-smoke`/existing gates).
6. **Per-task libc state**: two tasks using libc (`errno`, malloc, stdio)
   concurrently do not corrupt each other; fork/exec behavior documented and
   tested.
7. **Format/tooling**: `mkprog`/linker emits version 3 dynamic image;
   validator rejects bad import tables/relocations/bounds.

## References

- `components/kernel/include/kernel/exec.h` - MOX format, version 2, flags,
  `K_EXEC_*`, `k_exec_image`.
- `components/kernel/src/exec.c` - parse/run, W^X flag refusal, arch check.
- `ports/port_x86_64/src/port_exec.c` - image mapping, W^X audit, stack/restorer,
  file-backed `k_mm_image` path.
- `ports/port_x86_64/include/port_x86_64.h` - user window 256MiB..448MiB.
- `components/kernel/include/kernel/mm.h` - regions, file-backed mappings,
  `k_mm_prot_allowed`, `k_mm_image`.
- `components/kernel/src/mm.c` - mm implementation, `k_mm_image`.
- `components/libc/user/src/start.c`, `syscall.c`, `malloc.c`, `errno.c`, `file.c`.
- `tools/link_program.sh`, `tools/mkprog.sh`, `tools/x86_image.py`.
- ADR 0006 (program entry), ADR 0016 (userland/libc), ADR 0007 (paging/W^X),
  ADR 0048 (guard/W^X audit), ADR 0057 (fork/COW).
