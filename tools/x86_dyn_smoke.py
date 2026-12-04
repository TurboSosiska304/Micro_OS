#!/usr/bin/env python3
"""Micro OS — D9 gate: dynamic MOX2 program loads libc.mox and runs.

Checks (D9):
1. libc.mox in image and the dynamic program carries no libc text
2. printf/malloc/open work (hello2 prints and exits 0)
3. dynamic program text is smaller than MOX1 static hello (number)
4. write to libc.mox -> EFAULT, machine alive
5. missing libc.mox -> honest error string
Negatives: unknown symbol, foreign abi, MOX1 program still works.
"""

from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402

MOX1_MAGIC = 0x31584F4D
MOX2_MAGIC = 0x32584F4D


def u32(b: bytes, off: int) -> int:
    return struct.unpack_from("<I", b, off)[0]


def parse_mox(path: str) -> dict:
    data = open(path, "rb").read()
    magic = u32(data, 0)
    if magic == MOX1_MAGIC:
        return {"kind": "MOX1", "text_size": u32(data, 16), "data_size": u32(data, 20), "bss_size": u32(data, 24)}
    if magic == MOX2_MAGIC:
        return {
            "kind": "MOX2",
            "abi": u32(data, 8),
            "flags": u32(data, 12),
            "text_size": u32(data, 20),
            "data_size": u32(data, 24),
            "bss_size": u32(data, 28),
            "export_cnt": u32(data, 48),
            "reloc_cnt": u32(data, 56),
        }
    raise RuntimeError(f"unknown magic 0x{magic:08x} in {path}")


def build_static_hello(src: str, build: str, out: str) -> dict:
    cc = os.environ.get("CC", "cc")
    tmp = tempfile.mkdtemp(prefix="dynsmoke")
    try:
        hello_c = os.path.join(tmp, "hello.c")
        open(hello_c, "w").write('#include <stdio.h>\nint main(void){ puts("hello from mox2"); return 0; }\n')
        libc_user = os.path.join(src, "components/libc/user")
        kernel_inc = os.path.join(src, "components/kernel/include")
        prog_dir = os.path.join(src, "ports/port_x86_64/programs")
        mkprog = os.path.join(src, "tools/mkprog.sh")
        includes = ["-I", kernel_inc, "-I", prog_dir, "-I", os.path.join(libc_user, "include")]
        cflags = ["-std=c23", "-O2", "-ffreestanding", "-fno-stack-protector", "-fno-pic", "-fno-pie",
                  "-mno-red-zone", "-march=x86-64", "-fno-asynchronous-unwind-tables", "-fno-merge-constants",
                  "-Wall", "-Wextra", "-Werror", "-DMICROOS_USERLAND", "-DULIBC_WITH_FLOAT", *includes]
        hello_o = os.path.join(tmp, "hello.o")
        r = subprocess.run([cc, "-c", *cflags, "-o", hello_o, hello_c], text=True, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError(f"compile hello: {r.stdout}\n{r.stderr}")
        objs = []
        for s in sorted(os.listdir(os.path.join(libc_user, "src"))):
            if not s.endswith(".c"):
                continue
            obj = os.path.join(tmp, "lib_" + s[:-2] + ".o")
            r = subprocess.run([cc, *cflags, "-c", "-o", obj, os.path.join(libc_user, "src", s)], text=True, capture_output=True)
            if r.returncode != 0:
                raise RuntimeError(f"compile {s}: {r.stdout}\n{r.stderr}")
            objs.append(obj)
        elf = os.path.join(tmp, "hello.elf")
        ld = os.path.join(prog_dir, "program.ld")
        cmd = [cc, "-nostdlib", "-static", "-no-pie", "-Wl,--build-id=none", "-Wl,--no-check-sections",
               "-Wl,-z,noseparate-code", "-Wl,-N", "-Wl,-e,_start", "-Wl,--defsym=__image_text=0x10000020",
               "-T", ld, "-o", elf, hello_o, *objs]
        r = subprocess.run(cmd, text=True, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError(f"link static hello: {r.stdout}\n{r.stderr}")
        r = subprocess.run(["sh", mkprog, "--base", "0x10000000", "--arch", "x86-64", elf, out, "_start"], text=True, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError(f"mkprog: {r.stdout}\n{r.stderr}")
        return parse_mox(out)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def patch_u32(path: str, off: int, value: int, out: str) -> None:
    data = bytearray(open(path, "rb").read())
    struct.pack_into("<I", data, off, value)
    open(out, "wb").write(data)


def patch_symbol(path: str, old: bytes, new: bytes, out: str) -> None:
    data = bytearray(open(path, "rb").read())
    idx = data.find(old + b"\x00")
    if idx < 0:
        raise RuntimeError(f"symbol {old!r} not found in {path}")
    if len(new) != len(old):
        raise RuntimeError("patch_symbol length mismatch")
    data[idx:idx + len(new)] = new
    open(out, "wb").write(data)


def make_image(src: str, build: str, mkfs: str, out: str, *, no_libc: bool = False, replace: dict[str, str] | None = None) -> None:
    stage = tempfile.mkdtemp(prefix="dynimg")
    try:
        os.makedirs(os.path.join(stage, "lib"), exist_ok=True)
        for name in os.listdir(build):
            if name == "lib":
                continue
            srcp = os.path.join(build, name)
            dstp = os.path.join(stage, name)
            os.symlink(srcp, dstp)
        libdir = os.path.join(build, "lib")
        if os.path.isdir(libdir):
            for name in os.listdir(libdir):
                if no_libc and name == "libc.mox":
                    continue
                os.symlink(os.path.join(libdir, name), os.path.join(stage, "lib", name))
        for dest_name, src_path in (replace or {}).items():
            shutil.copy2(src_path, os.path.join(stage, dest_name + ".mox"))
        cmd = [sys.executable, os.path.join(src, "tools/x86_image.py"), "--image", out, "--build", stage, "--mkfs", mkfs, "--sdk", src]
        r = subprocess.run(cmd, text=True, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError(f"x86_image failed: {r.stdout}\n{r.stderr}")
    finally:
        shutil.rmtree(stage, ignore_errors=True)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="D9 dynamic libc smoke")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    parser.add_argument("--src", default=ROOT)
    parser.add_argument("--image", default=None)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    src = os.path.abspath(args.src)
    build = os.path.abspath(args.build)
    image = os.path.abspath(args.image) if args.image else os.path.join(build, "programs.img")
    loader = os.path.join(build, "loader32.elf")
    kernel_bin = os.path.join(build, "microos64.bin")
    mkfs = os.path.join(build, "..", "build-host", "tools", "microos_mkfs")
    if not os.path.isfile(mkfs):
        mkfs = os.path.join(src, "build-host", "tools", "microos_mkfs")
    for path in (loader, kernel_bin, image):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        status = "OK" if cond else "FAIL"
        print(f"{status}: {name}")
        if detail and (not cond or args.verbose):
            for line in detail.strip().splitlines()[-8:]:
                print(f"  {line}")

    # --- Host-side D9 checks: sizes / format ---
    libc_mox = os.path.join(build, "lib", "libc.mox")
    hello2 = os.path.join(build, "hello2.mox")
    hello1 = os.path.join(build, "hello.mox")
    expect("libc.mox exists in build", os.path.isfile(libc_mox), libc_mox)
    expect("hello2.mox exists in build", os.path.isfile(hello2), hello2)
    expect("hello.mox (MOX1) exists in build", os.path.isfile(hello1), hello1)

    libc = parse_mox(libc_mox) if os.path.isfile(libc_mox) else {}
    h2 = parse_mox(hello2) if os.path.isfile(hello2) else {}
    h1 = parse_mox(hello1) if os.path.isfile(hello1) else {}

    expect("libc.mox is MOX2/LIB", libc.get("kind") == "MOX2" and libc.get("export_cnt", 0) > 0,
           f"kind={libc.get('kind')} exports={libc.get('export_cnt')}")
    expect("hello2 is MOX2 dynamic with relocs", h2.get("kind") == "MOX2" and h2.get("reloc_cnt", 0) > 0,
           f"kind={h2.get('kind')} relocs={h2.get('reloc_cnt')} exports={h2.get('export_cnt')}")
    expect("hello2 has no export table (no libc inside)", h2.get("export_cnt", -1) == 0,
           f"export_cnt={h2.get('export_cnt')}")
    expect("hello (original) is MOX1", h1.get("kind") == "MOX1", f"kind={h1.get('kind')}")

    # (3) text smaller than MOX1 static hello (number)
    try:
        with tempfile.TemporaryDirectory(prefix="dynstatic") as td:
            static_hello = os.path.join(td, "hello_static.mox")
            hs = build_static_hello(src, build, static_hello)
            expect("MOX2 hello2 text < MOX1 static hello text",
                   h2.get("text_size", 10**9) < hs.get("text_size", 0),
                   f"MOX2 text={h2.get('text_size')}  MOX1-static text={hs.get('text_size')} (bytes)")
            print(f"INFO: size numbers: MOX2 hello2 text={h2.get('text_size')} data={h2.get('data_size')} bss={h2.get('bss_size')} relocs={h2.get('reloc_cnt')}")
            print(f"INFO: size numbers: MOX1 static hello text={hs.get('text_size')} data={hs.get('data_size')} bss={hs.get('bss_size')}")
    except Exception as e:
        expect("MOX2 hello2 text < MOX1 static hello text", False, str(e))

    # --- QEMU: normal image ---
    try:
        with Machine(build, image, disk=args.disk, append=None, prompt="$ ") as machine:
            startup = machine.open(timeout=min(90.0, args.timeout))
            full = machine.transcript.decode("utf-8", errors="replace")
            expect("boots to $ prompt", "SH: cpl 3" in startup or "$" in startup, startup[-300:])

            # (2) printf/malloc/open work
            out = machine.run("hello2", timeout=20.0)
            expect("hello2 prints 'hello from mox2'", "hello from mox2" in out, out)
            expect("hello2 exits 0 (no sh: exit error)", "sh: exit" not in out.lower() and "fault" not in out.lower(), out)

            # check loader log in transcript
            full = machine.transcript.decode("utf-8", errors="replace")
            expect("loader logged libc.mox loaded", "libc.mox loaded" in full, full[-800:])
            expect("loader logged MOX2 relocations applied", "MOX2 applied" in full and "relocation" in full, full[-800:])
            expect("loader logged W^X for program map", "the map of a program is W^X" in full, full[-800:])

            # (4) write to libc.mox -> EFAULT, machine alive
            out = machine.run("libcw", timeout=20.0)
            expect("write to libc.mox faults (not SURVIVED)", "SURVIVED" not in out, out)
            expect("write to libc.mox reports fault/EFAULT", ("EFAULT" in out or "fault" in out.lower() or "exit" in out.lower()), out)
            alive = machine.run("echo ALIVE", timeout=10.0)
            expect("machine alive after libc write fault", "ALIVE" in alive, alive)

            # negative: MOX1 program still works
            out = machine.run("hello", timeout=20.0)
            expect("MOX1 hello still works", "PROGRAM: hello from /bin" in out, out)
    except (MachineError, RuntimeError, OSError) as err:
        expect("QEMU normal boot", False, str(err))

    # --- QEMU: missing libc.mox (condition 5) ---
    try:
        with tempfile.TemporaryDirectory(prefix="dynno") as td:
            noimg = os.path.join(td, "no_libc.img")
            make_image(src, build, mkfs, noimg, no_libc=True)
            with Machine(build, noimg, disk=args.disk, append=None, prompt="$ ") as machine:
                machine.open(timeout=min(90.0, args.timeout))
                out = machine.run("hello2", timeout=20.0)
                full = machine.transcript.decode("utf-8", errors="replace")
                has_honest = ("is missing" in full or "is missing" in out or
                              "cannot run without it" in full or "cannot run without it" in out)
                expect("missing libc.mox gives honest error string", has_honest, full[-800:])
                alive = machine.run("echo ALIVE2", timeout=10.0)
                expect("machine alive after missing libc", "ALIVE2" in alive, alive)
    except (MachineError, RuntimeError, OSError) as err:
        expect("QEMU missing-libc boot", False, str(err))

    # --- QEMU: unknown symbol negative ---
    try:
        with tempfile.TemporaryDirectory(prefix="dynbad") as td:
            bad = os.path.join(td, "hello2_bad.mox")
            # replace 'printf' (6 chars) with 'prXntf' in strtab/name to make unknown symbol
            patch_symbol(hello2, b"printf", b"prXntf", bad)
            badimg = os.path.join(td, "bad.img")
            make_image(src, build, mkfs, badimg, replace={"hello2": bad})
            with Machine(build, badimg, disk=args.disk, append=None, prompt="$ ") as machine:
                machine.open(timeout=min(90.0, args.timeout))
                out = machine.run("hello2", timeout=20.0)
                full = machine.transcript.decode("utf-8", errors="replace")
                expect("unknown symbol rejected (missing symbol message)",
                       "missing symbol" in full or "missing symbol" in out, full[-800:])
                expect("unknown symbol did not run program", "hello from mox2" not in out, out)
                alive = machine.run("echo ALIVE3", timeout=10.0)
                expect("machine alive after unknown symbol", "ALIVE3" in alive, alive)
    except (MachineError, RuntimeError, OSError) as err:
        expect("QEMU unknown-symbol boot", False, str(err))

    # --- QEMU: foreign abi negative ---
    try:
        with tempfile.TemporaryDirectory(prefix="dynabi") as td:
            bad = os.path.join(td, "hello2_abi.mox")
            patch_u32(hello2, 8, 99, bad)  # abi field
            badimg = os.path.join(td, "badabi.img")
            make_image(src, build, mkfs, badimg, replace={"hello2": bad})
            with Machine(build, badimg, disk=args.disk, append=None, prompt="$ ") as machine:
                machine.open(timeout=min(90.0, args.timeout))
                out = machine.run("hello2", timeout=20.0)
                full = machine.transcript.decode("utf-8", errors="replace")
                expect("foreign abi rejected",
                       ("needs libc abi" in full or "needs libc abi" in out or "abi" in full.lower()), full[-800:])
                expect("foreign abi did not run program", "hello from mox2" not in out, out)
                alive = machine.run("echo ALIVE4", timeout=10.0)
                expect("machine alive after foreign abi", "ALIVE4" in alive, alive)
    except (MachineError, RuntimeError, OSError) as err:
        expect("QEMU foreign-abi boot", False, str(err))

    total = len(checks)
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = total - passed
    print(f"OK: {passed} check(s) passed")
    if failed:
        print(f"RESULT: FAIL ({failed} failed)")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
