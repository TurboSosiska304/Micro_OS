# MOX v2 — shared libc image and dynamic program format (P1)

*Status: P1 format/build spec. ADR 0061 decides the shape; this file gives the
exact layout with offsets so P2 (kernel loader) can implement from the document,
not from code.*

## Two MOX2 artifacts

| Artifact | Magic | Purpose |
|---|---|---|
| `libc.mox` | `MOX2` (`0x32584F4D`) | Shared libc image, loaded once per address space, exports symbols |
| `*.mox` (dynamic program) | `MOX2` (`0x32584F4D`) | Program with imports; no libc objects linked in |

MOX1 (`MOX1`, `0x31584F4D`, version 2, 32-byte header, `kernel/exec.h`) remains
valid and unchanged (D7). A parser distinguishes by the first four bytes.

All multi-byte fields are little-endian. Sizes/offsets are `u32` unless noted.
An offset is from the start of the file/image.

## Common header (80 bytes)

| Off | Size | Field | Notes |
|---:|---:|---|---|
| 0 | 4 | `magic` | `0x32584F4D` (`'M','O','X','2'`) |
| 4 | 4 | `version` | Format version, `2` for MOX2 (same version field position as MOX1) |
| 8 | 4 | `abi` | ABI integer (D6). `libc.mox` carries the ABI it provides; a dynamic program carries the ABI it requires. Current: `1`. |
| 12 | 4 | `flags` | Bit 0 `WX` (0x1) reserved/refused as in MOX1; bit 1 `SETUID` (0x2) as in MOX1; bit 2 `DYNAMIC` (0x4) program with imports; bit 3 `LIB` (0x8) shared library image. Unknown bits refuse. |
| 16 | 4 | `entry` | Entry offset from image start, inside text. `0` for `libc.mox`. |
| 20 | 4 | `text_size` | Bytes of text, padded to 16. |
| 24 | 4 | `data_size` | Bytes of initialised data, padded to 16. |
| 28 | 4 | `bss_size` | Bytes of zeroed data, multiple of 4, <= 4 MiB. |
| 32 | 4 | `arch` | `0` = x86-64, `1` = Xtensa. |
| 36 | 4 | `text_vaddr` | Virtual address where text segment is mapped. |
| 40 | 4 | `data_vaddr` | Virtual address where data segment is mapped (may differ from text_vaddr+text_size for libc). |
| 44 | 4 | `export_off` | File offset of export table block, or 0. |
| 48 | 4 | `export_cnt` | Number of export entries. |
| 52 | 4 | `reloc_off` | File offset of relocation table, or 0. |
| 56 | 4 | `reloc_cnt` | Number of relocation entries. |
| 60 | 4 | `strtab_off` | File offset of string table. |
| 64 | 4 | `strtab_size` | Bytes of string table. |
| 68 | 4 | `image_base` | Link/load base VA of the image (text_vaddr - header size for normal images). |
| 72 | 4 | `data_file_off` | File offset of data segment; allows data_vaddr != text_vaddr+text_size. Normally `64 + text_size`. |
| 76 | 4 | `reserved` | 0. |

Segments follow the header: `[header 80B][text][text_pad][data][data_pad]`.
BSS is not in the file. `text_size` and `data_size` are padded sizes stored in
the header. File offset of text is 80. File offset of data is `data_file_off`
(normally `80 + text_size`). Text maps at `text_vaddr`, data maps at
`data_vaddr`; for a normal contiguous MOX2 program `data_vaddr == text_vaddr + text_size`.

## `libc.mox` layout

```
[MOX2 header, 80B, flags has LIB]
[text segment, text_size bytes, at fixed VA text base]
[data segment, data_size bytes, at fixed VA data base]
[export table block at export_off]
[string table at strtab_off, strtab_size bytes]
```

The export table block begins at `export_off` and contains a 16-byte block
header followed by `export_cnt` entries. The string table contains NUL-terminated
symbol names; all `name_off` fields are byte offsets into this string table and
must be < `strtab_size`.

### Export table block header (16 bytes)

| Off | Size | Field | Notes |
|---:|---:|---|---|
| 0 | 4 | `magic` | `0x53584F4D` (`'M','O','X','S'`) |
| 4 | 4 | `count` | Number of entries; must equal header `export_cnt`. |
| 8 | 4 | `ent_size` | Entry size in bytes, `20` for this version. |
| 12 | 4 | `reserved` | 0. |

### Export entry (20 bytes)

| Off | Size | Field | Notes |
|---:|---:|---|---|
| 0 | 4 | `name_off` | Offset into string table. |
| 4 | 4 | `value` | Virtual address of symbol (fixed VA, in libc text/data/bss range). |
| 8 | 4 | `size` | Symbol size in bytes, or 0 if unknown/not applicable. |
| 12 | 4 | `flags` | Bit 0 `FUNC` (0x1), bit 1 `OBJECT` (0x2), bit 2 `WEAK` (0x4, reserved). Unknown bits ignored by P1 tools. |
| 16 | 4 | `reserved` | 0. |

Entries are sorted lexicographically by symbol name (bytes, not by name_off) so
a kernel loader can binary-search. P1 builder emits sorted entries; P1 gate
verifies.

## Dynamic program (MOX2) layout

```
[MOX2 header, 80B, flags has DYNAMIC, abi = required libc ABI]
[text segment]
[data segment]
[relocation table, reloc_cnt * 16 bytes]  (if reloc_cnt > 0)
[string table, strtab_size bytes]          (if reloc_cnt > 0 or other names)
```

A dynamic program is linked at the normal program base (`PORT_X86_64_USER_BASE`,
0x10000000) with the same program linker script layout rules as MOX1. Imports
are recorded as relocations. A symbol **defined inside the program image does
not appear in the import table** - this is a property of linking, not a manual
list: if a libc object is linked into the program, the linker resolves it and no
dynamic relocation is emitted.

**Zero imports / hybrid / fully static (D11):** MOX2 has no separate static
format. A fully static program is a MOX2 image with `reloc_cnt == 0` (and no
relocation table). A hybrid program links some libc objects in and imports the
rest; only the imported symbols appear in the relocation table. The format and
tools must allow hybrid from P1 onward.

### Relocation entry (16 bytes)

| Off | Size | Field | Notes |
|---:|---:|---|---|
| 0 | 4 | `offset` | Offset from image start where the value is written (a slot inside text/data segment). |
| 4 | 4 | `type` | Relocation type (see below). |
| 8 | 4 | `name_off` | Offset into string table, symbol name, or 0 for `RELATIVE`. |
| 12 | 4 | `addend` | Signed addend stored as u32 bit pattern. |

### Relocation types (D3)

| Value | Name | Meaning | Where |
|---:|---|---|---|
| 0 | `NONE` | ignore | anywhere |
| 1 | `R_64` / `ABS64` | write `S + A` as u64 | writable data/GOT slot only |
| 2 | `GLOB_DAT` | write `S` as u64 | writable data/GOT slot only |
| 3 | `JUMP_SLOT` | write `S` as u64 (eager) | writable data/GOT slot only |
| 4 | `RELATIVE` | write `B + A` as u64 | writable data/GOT slot only |

`S` = resolved symbol address, `A` = addend, `B` = load base of the object being
relocated. `PC32/PLT32` in executable text are **never applied** (D3, W^X): the
toolchain must emit GOT/ABS64 references for dynamic imports (`-fno-plt` and
code model appropriate for fixed addresses / GOT). The kernel loader (P2) must
reject a relocation whose target is in an executable segment.

## `libc.mox` fixed VA (x86-64, P1 decision)

| Range | VA | Rationale |
|---|---:|---|
| Text/ro base | `0x08000000` (128 MiB) | Below the program window (`USER_BASE=0x10000000`, 256 MiB). Leaves a 128 MiB gap below text for future use and keeps libc out of the 256..448 MiB program window. Fixed across all processes so shared text pages map at same VA. |
| Data/bss base | `0x0C000000` (192 MiB) | Separate from text by 64 MiB, still below `USER_BASE`. Gives text room up to 64 MiB (far more than needed) and places mutable per-task data in its own range. Data is per-task private mapping (D5); VA is fixed so GOT/RELATIVE math is stable. |

Constraints checked against `ports/port_x86_64/include/port_x86_64.h`:
`USER_BASE=0x10000000`, `USER_LIMIT=0x1C000000`, user window is 256..448 MiB.
Libc VA ranges 128..256 MiB are below the program window and do not overlap
program image, heap, stack, or restorer. The exact carve-out in `port_x86_64.h`
is a P2 kernel change.

## The programs that carry the library (D11)

Some programs must work when `/lib/libc.mox` is missing, broken, or the root is
not mounted yet. These rescue/early tools carry the libc objects they need
inside their own image and are **static by policy, not by forgetfulness**:

| Program | Why it carries libc |
|---|---|
| `sh` | rescue shell, must run without a mounted root/lib |
| `installer` | installs/repairs the system, must run before libc is in place |
| `init` | early boot, before mounts/services |
| `memtest` | hardware diagnostic, minimal dependencies |
| `mfetch` | system fetch/diagnostic, useful in rescue |
| `pkg` | package/repair tool, must recover a broken libc |

Rule: `add_libc_program()` selects which libc objects to embed. Default for a
normal dynamic program is **only `start.c`** (the rest is imported from
`libc.mox`). Rescue programs embed all libc objects they need (up to "all").
While MOX1 is the default, "all inside" is the existing static path and is not
broken. A symbol defined inside the program is never emitted as an import.

## Validation rules (P1 tools / P2 kernel)

- Magic is `MOX2`, version 2, arch known, header sizes/offsets within file.
- `abi` must be 1 for libc.mox produced by this tree; a program's `abi` must
  match the libc ABI it is loaded against (P2).
- Unknown flags refused. `WX` refused.
- Export/reloc entries do not overlap segments; string offsets within strtab.
- Relocation target offset must fall inside a writable data/GOT slot, never in
  text.
- MOX1 parser must continue to accept MOX1 and reject MOX2 only by its own
  rules; MOX2 parser must not claim MOX1.

## P1 build products

- `build-x86/lib/libc.mox` - MOX2, `abi=1`, `LIB` flag, exports sorted.
- `build-x86/hello.mox` may be built as MOX2 pilot when `MICRO_OS_MOX2=ON` (P2
  switches default); P1 gate builds a MOX2 hello explicitly.
