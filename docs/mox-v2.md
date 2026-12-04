# MOX v2 — shared libc and dynamic linking (design)

*Status: draft design for ADR 0061, no code in this change.*

## Goal

Let programs link against one shared `/lib/libc.mox` instead of carrying a copy
of `components/libc/user` in every `.mox` image. Static MOX v2 images remain
valid.

## Current baseline (MOX v2 header, static image)

Defined by `components/kernel/include/kernel/exec.h` and parsed by
`components/kernel/src/exec.c`.

| Offset | Field | Type | Notes |
|---:|---|---|---|
| 0 | magic | u32 | `MOX1` = `0x31584F4D` |
| 4 | version | u32 | `2` |
| 8 | flags | u32 | `WX` refused, `SETUID` known (`ADR 0053`) |
| 12 | entry | u32 | offset from image start, inside text |
| 16 | text_size | u32 | padded, multiple of 4 |
| 20 | data_size | u32 | padded, multiple of 4 |
| 24 | bss_size | u32 | <= 4 MiB, multiple of 4 |
| 28 | arch | u32 | `0=x86-64`, `1=Xtensa` |

Segments: `[header][text][data]`, bss zeroed by loader. Image linked at fixed
port base (`PORT_X86_64_USER_BASE = 0x10000000`, window 256MiB..448MiB per
`ports/port_x86_64/include/port_x86_64.h`).

## Proposed MOX v3 (dynamic program)

Version bump, not a new magic: old kernels reject unknown version with a clear
message (`exec.c:100-104`).

Header keeps the 32-byte prefix for cheap validation, adds dynamic fields in an
extended header or a header extension block whose offset/size is in reserved
space (exact layout frozen in implementation). Required fields:

| Field | Purpose |
|---|---|
| `dyn_off`, `dyn_size` | location of dynamic table |
| `import_off`, `import_count` | undefined symbols needed from libc |
| `reloc_off`, `reloc_count` | relocations to apply |
| `strtab_off`, `strtab_size` | symbol name bytes |
| `libc_abi_major/minor` | required libc ABI |
| `flags` | includes `DYNAMIC` (name TBD) |

Dynamic program has no libc code/data copied in; it has imports and GOT/data
slots for resolved addresses.

## Proposed `libc.mox` format

A normal loadable MOX object (not entered as a user program) with an export
table:

| Field | Purpose |
|---|---|
| export table | `(name_off, value_off, type, flags)` sorted or hashed |
| string table | NUL-terminated symbol names |
| libc ABI version | integer major/minor |
| segments | text/ro shared, data/bss template private per task |

`libc.mox` is mapped at a fixed VA reserved in the user window (same VA in every
process). x86-64: text/ro pages can share physical frames across address spaces;
data/bss are per-task private mappings.

## Symbol/relocation model

- **Exports**: function and data symbols explicitly exported by libc. No symbol
  versioning; additive exports within ABI major.
- **Imports**: program references an export by name. Loader resolves all imports
  eagerly before user entry.
- **Relocations (x86-64 initial set)**: `R_X86_64_NONE`, `R_X86_64_64`,
  `R_X86_64_GLOB_DAT`, `R_X86_64_JUMP_SLOT`, `R_X86_64_RELATIVE` (trivial).
  `R_X86_64_PC32`/`PLT32` in executable text rejected: W^X forbids text
  patching (`port_exec.c` W^X audit, `k_mm_prot_allowed`). GOT/data slots are
  writable NX and are patched by loader.

## Load steps (exec path)

1. **Parse program header** - `k_exec_parse`/version 3 validation: bounds,
   flags, arch, segment sizes, dyn table bounds.
2. **Locate libc** - open `/lib/libc.mox` (or configured path), parse/validate
   export table, check ABI compatibility. Missing/incompatible -> exec error, no
   user entry.
3. **Map libc** - if not already mapped in this space, map libc text/ro (shared)
   and data/bss (private per task) at fixed libc VA. Reuse mapping across exec
   in same address space policy TBD; simplest is per-space mapping.
4. **Map program** - existing path: text/data/bss image, heap base, stack,
   restorer, W^X audit (`port_exec.c:916-997`).
5. **Resolve imports eagerly** - for each import, lookup symbol in libc export
   table. Missing required symbol -> `ENOEXEC`, tear down mappings, no entry.
6. **Apply relocations** - write GOT/data slots only. No executable page writes.
7. **Audit W^X** - existing `port_x86_64_paging_audit(space)` must pass.
8. **Enter** - set RIP/stack/argc/argv/envp as today.

## Data model

| libc part | per-task? | reason |
|---|---:|---|
| text/ro | no, shared | immutable code/constants |
| data/bss | yes | `errno`, FILE state, malloc arena metadata, atexit, getopt, locale, environ, cwd caches |
| GOT slots written by loader | per-task unless proven read-only after load | imports are addresses; can be RO after eager bind |

A single system-wide mutable libc instance would corrupt errno/stdio/malloc/
atexit across tasks.

## Savings (measurement, 2026-12-04, 07c9c60f build artifacts)

Method: MOX headers for sizes; `nm -S --defined-only` symbol-size classification
against `components/libc/user/src/*.c` names for libc/app split; union = max size
per libc symbol name across all measured ELFs. Approximate (gc-sections, padding,
static helpers).

| Scope | Programs | Total file | Avg file | libc text+ro sum | libc text+ro share | union libc symbols | union bytes |
|---|---:|---:|---:|---:|---:|---:|---:|
| `x86_image.py` `PROGRAMS` | 99 | 8,797,920 B | 88,867 B | 1,206,574 B | 34.3% | 356 | 62,608 B |
| `build-ports/programs` | 16 | 225,888 B | 14,118 B | n/a (small) | n/a | n/a | n/a |

Estimated disk saving if all ulibc-linked PROGRAMS become dynamic and share one
`libc.mox` containing the used union: **~1,143,966 B** (1,206,574 - 62,608),
~13.0% of measured PROGRAMS MOX file bytes. Real saving depends on final export
set, relocation tables, and GOT/data layout; per-program data/bss duplication of
libc mutable state remains.

## Open implementation details (for code phase)

- Exact MOX v3 extended header layout and `DYNAMIC` flag/version field.
- Export table format (sorted names + binary search vs small hash).
- Where libc VA is carved in `port_x86_64.h` and how it interacts with heap/mmap.
- Whether GOT becomes RO after eager bind (`mprotect`-like port op).
- Toolchain flags for dynamic imports (avoid text PC32/PLT32).
- Xtensa support.
