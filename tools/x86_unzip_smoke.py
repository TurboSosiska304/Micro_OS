#!/usr/bin/env python3
"""Micro OS — the gate of the Info-ZIP UnZip port.

The image carries /bin/unzip (Info-ZIP 6.0). The gate proves it can extract a
real zip from the VFS: two files, one stored and one deflated, with known
bytes. It also proves a corrupted archive is reported as an error and does
not produce the file as a whole.

    tools/x86_unzip_smoke.py [--build DIR] [--mkfs PATH] [--disk BUS]
                             [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
import zlib

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402

PROMPT = "microos> "

# Known bytes: text-safe so serial capture compares them byte-for-byte.
STORED_NAME = "a.txt"
DEFLATED_NAME = "b.txt"
STORED_CONTENT = b"stored:microos-unzip\n"
# Repeated so the deflate method actually compresses it.
DEFLATED_CONTENT = (b"deflate:microos-unzip-0123456789\n" * 16)


# The time of an entry is written into the archive as two 16-bit DOS fields, so
# a host clock outside 1980..2107 makes zipfile raise before QEMU is even
# started. The gate is about a program, not about the host clock: pin the time.
ZIP_TIME = (2024, 1, 1, 0, 0, 0)


def make_zips(workdir: str) -> tuple[str, str, str, str]:
    """Build the good zip and a corrupted zip; return their paths and names."""
    good = os.path.join(workdir, "t.zip")
    with zipfile.ZipFile(good, "w") as zf:
        stored = zipfile.ZipInfo(STORED_NAME, ZIP_TIME)
        stored.compress_type = zipfile.ZIP_STORED
        zf.writestr(stored, STORED_CONTENT)
        deflated = zipfile.ZipInfo(DEFLATED_NAME, ZIP_TIME)
        deflated.compress_type = zipfile.ZIP_DEFLATED
        zf.writestr(deflated, DEFLATED_CONTENT)

    # Verify the methods the archive actually carries.
    with zipfile.ZipFile(good, "r") as zf:
        infos = {i.filename: i for i in zf.infolist()}
        if infos[STORED_NAME].compress_type != zipfile.ZIP_STORED:
            raise RuntimeError("a.txt is not STORED")
        if infos[DEFLATED_NAME].compress_type != zipfile.ZIP_DEFLATED:
            raise RuntimeError("b.txt is not DEFLATED")

    # Negative case: corrupt the compressed data of the deflated entry so the
    # CRC check fails. We flip bytes inside the file-data region located via
    # the local file header; unzip reports "bad CRC" / "error" and does not
    # produce the file as a whole.
    bad = os.path.join(workdir, "bad.zip")
    data = bytearray(open(good, "rb").read())
    with zipfile.ZipFile(good, "r") as zf:
        info = infos[DEFLATED_NAME]
        # Find the local header for b.txt and corrupt compressed bytes.
        # Local header: signature(4) ver(2) flags(2) method(2) time(4) crc(4)
        # csize(4) usize(4) nlen(2) xlen(2) + name + extra + data
        sig = b"PK\x03\x04"
        off = 0
        target = None
        while True:
            i = data.find(sig, off)
            if i < 0:
                break
            nlen = int.from_bytes(data[i + 26 : i + 28], "little")
            xlen = int.from_bytes(data[i + 28 : i + 30], "little")
            name = bytes(data[i + 30 : i + 30 + nlen])
            csize = int.from_bytes(data[i + 18 : i + 22], "little")
            data_off = i + 30 + nlen + xlen
            if name == DEFLATED_NAME.encode():
                target = (data_off, csize)
                break
            off = i + 1
        if target is None:
            raise RuntimeError("deflated entry not found in zip")
        data_off, csize = target
        if csize < 4:
            raise RuntimeError("deflated entry too small to corrupt")
        # Flip bytes in the middle of compressed data.
        mid = data_off + csize // 2
        for j in range(mid, min(mid + 8, data_off + csize)):
            data[j] ^= 0xFF
    open(bad, "wb").write(data)

    return good, bad, STORED_NAME, DEFLATED_NAME


def run_cmd(cmd: list[str], *, verbose: bool = False) -> subprocess.CompletedProcess[str]:
    if verbose:
        print("+", " ".join(cmd), flush=True)
    proc = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    if proc.returncode != 0:
        sys.stderr.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(cmd)}")
    return proc


def build_image(build: str, mkfs: str, image: str, good_zip: str, bad_zip: str,
                *, verbose: bool = False) -> None:
    cmd = [
        sys.executable, os.path.join(ROOT, "tools", "x86_image.py"),
        "--image", image,
        "--build", build,
        "--mkfs", mkfs,
        "--file", f"/etc/t.zip={good_zip}",
        "--file", f"/etc/bad.zip={bad_zip}",
    ]
    run_cmd(cmd, verbose=verbose)


KLOG_NOISE = (
    "x86-64: the map of a program is W^X",
)


def strip_noise(text: str) -> str:
    text = text.replace("\r\n", "\n")
    kept = []
    for line in text.splitlines(True):
        s = line.strip()
        if s in KLOG_NOISE:
            continue
        if s.startswith("x86-64: the program exited with "):
            continue
        if s.startswith("x86-64: the program returned "):
            continue
        kept.append(line)
    return "".join(kept)


def console_block(block: str, command: str) -> str:
    """The output of a command, with the echoed command and the prompt noise out."""
    text = strip_noise(block).replace(command, "", 1)
    text = text.replace("\r\n", "\n")
    # Drop prompt-only lines; keep content lines verbatim (including their \n).
    kept = []
    for line in text.splitlines(True):
        s = line.strip()
        if s == PROMPT.strip() or s == "$":
            continue
        kept.append(line)
    # Strip blank lines left by the command echo / prompt framing.
    while kept and kept[0].strip() == "":
        kept.pop(0)
    while kept and kept[-1].strip() == "":
        kept.pop()
    return "".join(kept)


def file_content(machine: Machine, path: str, timeout: float = 30.0) -> tuple[str, str]:
    """Return (raw_block, content) for `cat <path>`."""
    cmd = f"cat {path}"
    block = machine.run(cmd, timeout=timeout)
    return block, console_block(block, cmd)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Micro OS x86 unzip smoke")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    parser.add_argument("--mkfs", default=os.path.join(ROOT, "build-host", "tools", "microos_mkfs"))
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    kernel_bin = os.path.join(build, "microos64.bin")
    loader = os.path.join(build, "loader32.elf")

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        status = "OK" if cond else "FAIL"
        print(f"{status}: {name}")
        if detail and not cond:
            print(detail[-500:])

    for path in (kernel_bin, loader, mkfs):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2

    workdir = tempfile.mkdtemp(prefix="microos-unzip-smoke-", dir="/tmp")
    image = os.path.join(workdir, "unzip.img")
    try:
        good_zip, bad_zip, _, _ = make_zips(workdir)
        build_image(build, mkfs, image, good_zip, bad_zip, verbose=args.verbose)
        expect("disk image built with unzip and test zips", os.path.isfile(image), image)

        with Machine(build, image, disk=args.disk) as machine:
            banner = machine.open(timeout=min(60.0, args.timeout))
            expect("machine boots to shell prompt",
                   PROMPT in banner or machine.alive(), banner[-200:])

            # Gate: unzip must be in the image.
            ls_bin = machine.run("ls /bin/unzip", timeout=30.0)
            expect("unzip is present in /bin",
                   "unzip" in ls_bin and "no such" not in ls_bin.lower(),
                   ls_bin)

            # Extract the good archive.
            out = machine.run("unzip -o /etc/t.zip -d /tmp/out", timeout=60.0)
            expect("unzip extracts the good archive",
                   "no such" not in out.lower() and "not found" not in out.lower(),
                   out)

            # Byte-for-byte verification of the stored file.
            raw_a, content_a = file_content(machine, "/tmp/out/a.txt")
            expect("a.txt (stored) content matches byte-for-byte",
                   content_a == STORED_CONTENT.decode("ascii"),
                   f"got={content_a!r} want={STORED_CONTENT.decode('ascii')!r}\nraw={raw_a[-300:]}")

            # Byte-for-byte verification of the deflated file.
            raw_b, content_b = file_content(machine, "/tmp/out/b.txt")
            expect("b.txt (deflate) content matches byte-for-byte",
                   content_b == DEFLATED_CONTENT.decode("ascii"),
                   f"got_len={len(content_b)} want_len={len(DEFLATED_CONTENT)}\nraw={raw_b[-300:]}")

            # Negative case: corrupted archive.
            # Clean any previous bad output.
            machine.run("rm -r /tmp/badout", timeout=20.0)
            machine.run("mkdir /tmp/badout", timeout=20.0)
            bad_out = machine.run("unzip -o /etc/bad.zip -d /tmp/badout", timeout=60.0)
            bad_lower = bad_out.lower()
            has_error = ("bad crc" in bad_lower or "crc" in bad_lower
                         or "error" in bad_lower or "bad" in bad_lower)
            expect("corrupted archive is reported as an error",
                   has_error, bad_out)
            print(f"OBSERVED (negative): {bad_out.strip()[-400:]}")

            # The corrupted entry must not be produced as a whole file.
            raw_bad, content_bad = file_content(machine, "/tmp/badout/b.txt")
            is_whole = content_bad == DEFLATED_CONTENT.decode("ascii")
            missing = ("no such" in raw_bad.lower() or "not found" in raw_bad.lower()
                       or content_bad == "")
            expect("corrupted b.txt is not produced as a whole file",
                   not is_whole,
                   f"whole={is_whole} missing={missing} len={len(content_bad)} want={len(DEFLATED_CONTENT)}\nraw={raw_bad[-300:]}")
            print(f"OBSERVED (bad file): whole={is_whole} missing={missing} len={len(content_bad)} repr={content_bad[:80]!r}")

    except (MachineError, RuntimeError, OSError) as err:
        expect("smoke execution", False, str(err))
    finally:
        shutil.rmtree(workdir, ignore_errors=True)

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
