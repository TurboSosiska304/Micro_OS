#!/usr/bin/env python3
"""Build a MOX2 image (libc.mox or dynamic program) from an ELF.

Usage:
  mkprog_mox2.py --elf FILE --out FILE --arch x86-64|xtensa --abi N
                 [--lib] [--dynamic] [--base HEX] [--data-base HEX]
                 [--entry SYMBOL] [--text-vaddr HEX] [--data-vaddr HEX]

The ELF is linked at the final VAs. The tool extracts load segments/sections,
builds the MOX2 header, and appends export (LIB) or relocation (DYNAMIC)
tables. See docs/mox-v2.md for the exact layout.
"""
from __future__ import annotations

import argparse
import struct
import subprocess
import sys
from pathlib import Path

MOX2_MAGIC = 0x32584F4D
MOX2_VERSION = 2
MOX2_HEADER_SIZE = 80
MOX1_HEADER_SIZE = 32
MOXS_MAGIC = 0x53584F4D

FLAG_WX = 0x1
FLAG_SETUID = 0x2
FLAG_DYNAMIC = 0x4
FLAG_LIB = 0x8
KNOWN_FLAGS = FLAG_WX | FLAG_SETUID | FLAG_DYNAMIC | FLAG_LIB

ARCH_X86_64 = 0
ARCH_XTENSA = 1

# Export flags
EXP_FUNC = 0x1
EXP_OBJECT = 0x2

# Relocation types (D3)
R_NONE = 0
R_64 = 1
R_GLOB_DAT = 2
R_JUMP_SLOT = 3
R_RELATIVE = 4

ELF_R_X86_64_64 = 1
ELF_R_X86_64_GLOB_DAT = 6
ELF_R_X86_64_JUMP_SLOT = 7
ELF_R_X86_64_RELATIVE = 8


def die(msg: str) -> "None":
    print(f"mkprog_mox2: {msg}", file=sys.stderr)
    raise SystemExit(1)


def run(cmd: list[str], **kw) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, check=False, text=True, capture_output=True, **kw)


def tool(name: str) -> str:
    import os
    v = os.environ.get(name.upper(), "")
    return v if v else name


def align16(n: int) -> int:
    return (n + 15) & ~15


def align4(n: int) -> int:
    return (n + 3) & ~3


def align_page(n: int) -> int:
    return (n + 4095) & ~4095


def read_section(elf: str, name: str) -> bytes:
    objcopy = tool("objcopy")
    import tempfile, os
    fd, path = tempfile.mkstemp()
    os.close(fd)
    try:
        p = run([objcopy, "-O", "binary", f"--only-section={name}", elf, path])
        if p.returncode != 0:
            return b""
        data = Path(path).read_bytes()
        return data
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass


def section_info(elf: str) -> dict[str, tuple[int, int]]:
    objdump = tool("objdump")
    p = run([objdump, "-h", elf])
    if p.returncode != 0:
        die(f"objdump -h failed: {p.stderr.strip()}")
    info = {}
    for line in p.stdout.splitlines():
        parts = line.split()
        if len(parts) < 6:
            continue
        # idx name size vma lma fileoff ...
        try:
            idx = int(parts[0])
        except ValueError:
            continue
        name = parts[1]
        try:
            size = int(parts[2], 16)
            vma = int(parts[3], 16)
        except ValueError:
            continue
        info[name] = (vma, size)
    return info


def parse_nm(elf: str) -> list[tuple[int, str, str, int]]:
    # returns (value, type, name, size)
    nm = tool("nm")
    p = run([nm, "-S", "--defined-only", "-n", elf])
    if p.returncode != 0:
        # try without -S
        p = run([nm, "--defined-only", "-n", elf])
        if p.returncode != 0:
            die(f"nm failed: {p.stderr.strip()}")
    out = []
    for line in p.stdout.splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        try:
            value = int(parts[0], 16)
        except ValueError:
            continue
        if len(parts) == 4:
            size_s, typ, name = parts[1], parts[2], parts[3]
            try:
                size = int(size_s, 16)
            except ValueError:
                size = 0
        else:
            typ, name = parts[1], parts[2]
            size = 0
        out.append((value, typ, name, size))
    return out


def parse_dynsym(elf: str) -> list[dict]:
    readelf = tool("readelf")
    p = run([readelf, "-W", "--dyn-syms", elf])
    if p.returncode != 0:
        return []
    syms = []
    for line in p.stdout.splitlines():
        # Num: Value Size Type Bind Vis Ndx Name
        line = line.rstrip()
        if not line or line.lstrip().startswith("Symbol") or line.lstrip().startswith("Num"):
            continue
        parts = line.split()
        if len(parts) < 8:
            continue
        try:
            idx = int(parts[0].rstrip(":"))
            value = int(parts[1], 16)
            size = int(parts[2])
        except ValueError:
            continue
        typ = parts[3]
        bind = parts[4]
        vis = parts[5]
        ndx = parts[6]
        name = parts[7] if len(parts) > 7 else ""
        name = name.split("@")[0]
        syms.append({"idx": idx, "value": value, "size": size, "type": typ,
                     "bind": bind, "vis": vis, "ndx": ndx, "name": name})
    return syms


def parse_relocs(elf: str) -> list[dict]:
    readelf = tool("readelf")
    relocs = []
    for sec in [".rela.dyn", ".rela.plt"]:
        p = run([readelf, "-W", "-r", elf])
        if p.returncode != 0:
            return []
        break
    # parse all relocation sections from readelf -r
    p = run([readelf, "-W", "-r", elf])
    if p.returncode != 0:
        return []
    cur_sec = None
    for line in p.stdout.splitlines():
        line = line.rstrip()
        if line.startswith("Relocation section"):
            # Relocation section '.rela.dyn' at offset ...
            m = line.split("'")
            cur_sec = m[1] if len(m) >= 2 else None
            continue
        if not line or line.lstrip().startswith("Offset") or line.startswith("The "):
            continue
        parts = line.split()
        if len(parts) < 4:
            continue
        try:
            offset = int(parts[0], 16)
        except ValueError:
            continue
        # Offset Info Type Sym.Value Sym.Name + Addend
        # or: Offset Info Type Value Sym.Name + Addend
        typ = parts[2]
        sym_val = 0
        sym_name = ""
        addend = 0
        try:
            sym_val = int(parts[3], 16)
        except ValueError:
            pass
        if len(parts) >= 5:
            # rest may be "name + addend" or "name + addend" or just name
            rest = " ".join(parts[4:])
            # split on ' + ' or ' - '
            if " + " in rest:
                sym_name, add_s = rest.rsplit(" + ", 1)
                try:
                    addend = int(add_s, 16)
                except ValueError:
                    try:
                        addend = int(add_s)
                    except ValueError:
                        addend = 0
            elif " - " in rest:
                sym_name, add_s = rest.rsplit(" - ", 1)
                try:
                    addend = -int(add_s, 16)
                except ValueError:
                    addend = 0
            else:
                sym_name = rest
        sym_name = sym_name.split("@")[0].strip()
        relocs.append({"section": cur_sec, "offset": offset, "type": typ,
                       "sym_value": sym_val, "name": sym_name, "addend": addend})
    return relocs


class StringTable:
    def __init__(self) -> None:
        self.buf = bytearray(b"\x00")
        self.off: dict[str, int] = {"": 0}

    def add(self, s: str) -> int:
        if s in self.off:
            return self.off[s]
        o = len(self.buf)
        self.buf += s.encode("utf-8") + b"\x00"
        self.off[s] = o
        return o

    def data(self) -> bytes:
        return bytes(self.buf)


def u32(x: int) -> bytes:
    return struct.pack("<I", x & 0xFFFFFFFF)


def u64(x: int) -> bytes:
    return struct.pack("<Q", x & 0xFFFFFFFFFFFFFFFF)


def s32(x: int) -> bytes:
    return struct.pack("<i", x)


def build_export_table(elf: str, info: dict[str, tuple[int, int]], args) -> tuple[bytes, bytes, int]:
    # Export table for libc.mox: global defined symbols in text/rodata/data/bss.
    syms = parse_nm(elf)
    exports = []
    seen = set()
    text_vma, text_sz = info.get(".text", (0, 0))
    # Accept any defined global symbol in alloc sections (text/data/bss/rodata/got...)
    allowed_types = set("TtDdBbRrGgSsWw")
    for value, typ, name, size in syms:
        if typ not in allowed_types:
            continue
        if not name or name.startswith(".L"):
            continue
        # skip internal linker symbols
        if name in {"__bss_start", "__bss_end", "__text_start", "__text_end",
                    "__data_start", "__rodata_start", "__rodata_end", "__kernel_end",
                    "__image_text", "__tls_start", "__tls_end", "__tls_data_end"}:
            continue
        if name in seen:
            continue
        seen.add(name)
        flags = 0
        if typ in "TtWw":
            flags |= EXP_FUNC
        if typ in "DdBbRrGgSs":
            flags |= EXP_OBJECT
        if typ in "WwVv":
            flags |= 0x4  # WEAK
        exports.append({"name": name, "value": value, "size": size, "flags": flags})

    # sort by name
    exports.sort(key=lambda e: e["name"])
    strtab = StringTable()
    # first pass to assign names
    for e in exports:
        e["name_off"] = strtab.add(e["name"])
    # table header + entries
    ent_size = 20
    hdr = u32(MOXS_MAGIC) + u32(len(exports)) + u32(ent_size) + u32(0)
    entries = bytearray()
    for e in exports:
        entries += u32(e["name_off"])
        entries += u32(e["value"])
        entries += u32(e["size"])
        entries += u32(e["flags"])
        entries += u32(0)
    return bytes(hdr) + bytes(entries), strtab.data(), len(exports)


def elf_to_mox_reloc(typ: str) -> int:
    # map readelf type names
    t = typ.upper()
    if "GLOB_DAT" in t:
        return R_GLOB_DAT
    if "JUMP_SLOT" in t:
        return R_JUMP_SLOT
    if "RELATIVE" in t and "R_X86_64" in t:
        return R_RELATIVE
    if t.endswith("R_X86_64_64") or t == "R_X86_64_64":
        return R_64
    if "NONE" in t:
        return R_NONE
    return -1


def build_reloc_table(elf: str, text_vaddr: int, text_size: int,
                      data_vaddr: int, data_size: int, bss_size: int,
                      image_base: int) -> tuple[bytes, bytes, int]:
    relocs = parse_relocs(elf)
    strtab = StringTable()
    out = []
    data_end = data_vaddr + data_size
    bss_end = data_vaddr + data_size + bss_size
    for r in relocs:
        mtype = elf_to_mox_reloc(r["type"])
        if mtype < 0:
            die(f"unsupported relocation {r['type']} at 0x{r['offset']:x} for {r['name']}")
        if mtype == R_NONE:
            continue
        off = r["offset"]
        # offset in file/image: for data slots, offset is vaddr - image_base + header? No.
        # MOX2 reloc.offset is "offset from image start where value is written".
        # image start is base; segments are at header. text is at text_vaddr, data at data_vaddr.
        # file offset of text: 80. file offset of data: data_file_off (80+text_size).
        # A GOT slot in data has vaddr; its file offset = data_file_off + (vaddr - data_vaddr).
        # But easier to store vaddr-relative-to-image-base? No, spec says "offset from image start".
        # Spec: "offset: Offset from image start where the value is written (a slot inside text/data segment)"
        # So file offset.
        # We need to compute file offset from vaddr.
        # Caller will pass data_file_off.
        out.append({"vaddr": off, "type": mtype, "name": r["name"], "addend": r["addend"]})
    return out, strtab


def build(args) -> int:
    elf = args.elf
    info = section_info(elf)

    # Collect sections for text and data. For a split-VMA image (libc.mox),
    # rodata stays with text; for contiguous programs, rodata goes with data
    # (MOX1 convention).
    split_vma = args.data_vaddr is not None
    text_secs = [".text"]
    data_secs = [".data", ".data.*",
                 ".data.rel.ro", ".data.rel.ro.*", ".got", ".got.plt",
                 ".sdata", ".sdata.*"]
    ro_secs = [".rodata", ".rodata.*"]
    if split_vma:
        text_secs += ro_secs
    else:
        data_secs = ro_secs + data_secs
    for name in info:
        if name.startswith(".rodata.") and name not in ro_secs:
            (text_secs if split_vma else data_secs).append(name)
        if name.startswith(".data.rel.ro.") and name not in data_secs:
            data_secs.append(name)
        if name.startswith(".data.") and name not in data_secs and name != ".data.rel.ro":
            data_secs.append(name)
        if name.startswith(".text.") and name not in text_secs:
            text_secs.append(name)

    def collect(secs: list[str]) -> bytes:
        # collect by VMA order
        found = []
        for s in secs:
            if s in info:
                found.append((info[s][0], s))
        # also wildcard matches
        for name, (vma, sz) in info.items():
            for pat in secs:
                if pat.endswith(".*") and name.startswith(pat[:-1]) and name != pat[:-1]:
                    if not any(n == name for _, n in found):
                        found.append((vma, name))
        found.sort(key=lambda x: x[0])
        buf = bytearray()
        cur_vma = None
        for vma, name in found:
            data = read_section(elf, name)
            if not data:
                continue
            if cur_vma is None:
                cur_vma = vma
            # fill gap
            end = cur_vma + len(buf)
            if vma > end:
                buf += b"\x00" * (vma - end)
            elif vma < end:
                # overlapping - should not happen, but trim
                overlap = end - vma
                if overlap < len(data):
                    buf += data[overlap:]
                continue
            buf += data
        return bytes(buf), (found[0][0] if found else 0)

    text_data, text_vma = collect(text_secs)
    data_data, data_vma_seg = collect(data_secs)

    if not text_data:
        die(f"{elf} has no .text")

    text_size = len(text_data)
    data_size = len(data_data)
    # bss
    bss_vma, bss_sz = info.get(".bss", (0, 0))
    bss_size = bss_sz
    # also .tbss/.sbss
    for name in (".tbss", ".sbss"):
        if name in info:
            bss_size += info[name][1]
    # include bss gap from data end if any
    if bss_vma and data_vma_seg and data_size > 0:
        data_end_vma = data_vma_seg + data_size
        if bss_vma > data_end_vma:
            gap = bss_vma - data_end_vma
            data_data += b"\x00" * gap
            data_size += gap

    # VAs
    if args.text_vaddr is not None:
        text_vaddr = args.text_vaddr
    elif args.base is not None:
        text_vaddr = args.base + MOX2_HEADER_SIZE
    else:
        text_vaddr = text_vma

    if args.data_vaddr is not None:
        data_vaddr = args.data_vaddr
    else:
        # contiguous: data follows text in the ELF layout
        if data_size > 0 and data_vma_seg:
            data_vaddr = data_vma_seg
        else:
            data_vaddr = text_vaddr + align16(text_size)

    # Compute aligned sizes respecting actual ELF layout.
    # For contiguous images, text_aligned covers the gap to data in the ELF.
    # For split-VMA images (libc.mox), file is contiguous but VMAs differ.
    split = (data_size > 0 and data_vma_seg and data_vaddr != text_vaddr + align16(text_size)
             and args.data_vaddr is not None)
    if (not split) and data_size > 0 and data_vma_seg and data_vaddr == data_vma_seg:
        text_aligned = data_vaddr - text_vaddr
        if text_aligned < text_size:
            text_aligned = align16(text_size)
    else:
        text_aligned = align16(text_size)
    # W^X: text must end on a page boundary so the loader can map RX and RW
    # without a shared page. Pad the text segment in the file to a page.
    text_aligned = align_page(MOX2_HEADER_SIZE + text_aligned) - MOX2_HEADER_SIZE
    data_aligned = align16(data_size)

    image_base = args.base if args.base is not None else (text_vaddr - MOX2_HEADER_SIZE)
    data_file_off = MOX2_HEADER_SIZE + text_aligned

    # Build tables
    export_blob = b""
    strtab_blob = b""
    export_cnt = 0
    reloc_blob = b""
    reloc_cnt = 0

    if args.lib:
        export_blob, strtab_blob, export_cnt = build_export_table(elf, info, args)

    if args.dynamic:
        rel_list, _ = build_reloc_table(elf, text_vaddr, text_aligned,
                                        data_vaddr, data_aligned, bss_size, image_base)
        strtab = StringTable()
        # compute file offsets for relocs
        rel_entries = []
        for r in rel_list:
            vaddr = r["vaddr"]
            # determine file offset
            if text_vaddr <= vaddr < text_vaddr + text_aligned:
                foff = MOX2_HEADER_SIZE + (vaddr - text_vaddr)
            elif data_vaddr <= vaddr < data_vaddr + data_aligned:
                foff = data_file_off + (vaddr - data_vaddr)
            else:
                die(f"relocation at vaddr 0x{vaddr:x} outside text/data segments")
            name_off = strtab.add(r["name"]) if r["name"] else 0
            rel_entries.append((foff, r["type"], name_off, r["addend"]))
        # reloc table: raw entries
        for foff, rtype, name_off, addend in rel_entries:
            reloc_blob += u32(foff) + u32(rtype) + u32(name_off) + s32(addend)
        reloc_cnt = len(rel_entries)
        strtab_blob = strtab.data()

    # finalize offsets
    tail = bytearray()
    export_off = 0
    reloc_off = 0
    strtab_off = 0

    cur = data_file_off + data_aligned
    if export_blob:
        export_off = cur
        tail += export_blob
        cur += len(export_blob)
    if reloc_blob:
        reloc_off = cur
        tail += reloc_blob
        cur += len(reloc_blob)
    if strtab_blob:
        strtab_off = cur
        tail += strtab_blob
        cur += len(strtab_blob)

    flags = 0
    if args.lib:
        flags |= FLAG_LIB
    if args.dynamic:
        flags |= FLAG_DYNAMIC
    if args.setuid:
        flags |= FLAG_SETUID

    arch = ARCH_X86_64 if args.arch == "x86-64" else ARCH_XTENSA
    entry = 0
    if args.entry:
        # find symbol
        nm = tool("nm")
        p = run([nm, elf])
        if p.returncode != 0:
            die(f"nm failed: {p.stderr.strip()}")
        sym_addr = None
        for line in p.stdout.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[-1] == args.entry:
                try:
                    sym_addr = int(parts[0], 16)
                except ValueError:
                    pass
        if sym_addr is None:
            die(f"no symbol '{args.entry}' in {elf}")
        # entry is offset from image start
        # sym_addr is vaddr; text starts at text_vaddr in memory, at MOX2_HEADER_SIZE in file
        entry = MOX2_HEADER_SIZE + (sym_addr - text_vaddr)
        if entry < MOX2_HEADER_SIZE or entry >= MOX2_HEADER_SIZE + text_size:
            die(f"entry '{args.entry}' not in text")

    hdr = bytearray()
    hdr += u32(MOX2_MAGIC)
    hdr += u32(MOX2_VERSION)
    hdr += u32(args.abi)
    hdr += u32(flags)
    hdr += u32(entry)
    hdr += u32(text_aligned)
    hdr += u32(data_aligned)
    hdr += u32(bss_size)
    hdr += u32(arch)
    hdr += u32(text_vaddr)
    hdr += u32(data_vaddr)
    hdr += u32(export_off)
    hdr += u32(export_cnt)
    hdr += u32(reloc_off)
    hdr += u32(reloc_cnt)
    hdr += u32(strtab_off)
    hdr += u32(len(strtab_blob))
    hdr += u32(image_base)
    hdr += u32(data_file_off)
    hdr += u32(0)
    assert len(hdr) == MOX2_HEADER_SIZE

    out = bytearray(hdr)
    out += text_data
    out += b"\x00" * (text_aligned - text_size)
    out += data_data
    out += b"\x00" * (data_aligned - data_size)
    out += tail

    Path(args.out).write_bytes(out)
    kind = "lib" if args.lib else ("dyn" if args.dynamic else "mox2")
    print(f"mkprog_mox2: {args.out}: {kind} abi={args.abi} text={text_aligned} data={data_aligned} bss={bss_size} "
          f"exports={export_cnt} relocs={reloc_cnt} entry={entry}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--arch", default="x86-64")
    ap.add_argument("--abi", type=int, default=1)
    ap.add_argument("--lib", action="store_true")
    ap.add_argument("--dynamic", action="store_true")
    ap.add_argument("--base", type=lambda x: int(x, 0), default=None)
    ap.add_argument("--data-base", type=lambda x: int(x, 0), default=None)
    ap.add_argument("--text-vaddr", type=lambda x: int(x, 0), default=None)
    ap.add_argument("--data-vaddr", type=lambda x: int(x, 0), default=None)
    ap.add_argument("--entry", default=None)
    ap.add_argument("--setuid", action="store_true")
    args = ap.parse_args()
    if args.data_base is not None and args.data_vaddr is None:
        args.data_vaddr = args.data_base
    return build(args)


if __name__ == "__main__":
    raise SystemExit(main())
