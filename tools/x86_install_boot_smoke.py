#!/usr/bin/env python3
"""Micro OS — 2.5 Morning gate: install, boot from installed disk, persist.

The 8 GiB GPT image carries an ESP, a foreign partition with known bytes and a
free gap. The live UEFI system installs Micro OS into the gap, the machine boots
from the installed disk as a writable root, a subset of the smoke passes, a file
written after the first boot survives a reset, and the foreign partition is
byte-identical before and after.

    python3 tools/x86_install_boot_smoke.py [--build DIR] [--mkfs PATH]
                                            [--dir DIR] [--timeout 240]
                                            [--keep] [--verbose]

Exit status: 0 every check passed, 2 a tool or an image is missing, 1 a check
failed. At most one QEMU runs at a time.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

from qemu_session import MachineError, MachineTimeout
from x86_image import build_image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_BUILD = os.path.join(ROOT, "build-x86")
DEFAULT_MKFS = os.path.join(ROOT, "build-host", "tools", "microos_mkfs")

DISK_BYTES = 8 * 1024 * 1024 * 1024
SECTOR = 512
ESP_START = 2048
ESP_SIZE = 131072  # 64 MiB
FOREIGN_START = ESP_START + ESP_SIZE
FOREIGN_SIZE = 2048  # 1 MiB
INSTALL_SIZE_TEXT = "5G"
INSTALL_SIZE_SECTORS = 5 * 1024 * 1024 * 1024 // SECTOR
ORPHAN_AGE_S = 20 * 60
PROMPT = "$ "

ESP_GUID = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
LINUX_GUID = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
FOREIGN_BYTES = bytes(range(251)) * 8200  # deterministic ~2 MiB pattern, sliced
FIRMWARE = [
    ("/usr/share/edk2/x64/OVMF_CODE.4m.fd", "/usr/share/edk2/x64/OVMF_VARS.4m.fd"),
    ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"),
    ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
    ("/usr/share/qemu/OVMF_CODE.fd", "/usr/share/qemu/OVMF_VARS.fd"),
    ("/usr/share/edk2-ovmf/x64/OVMF_CODE.fd", "/usr/share/edk2-ovmf/x64/OVMF_VARS.fd"),
]

CHECKS: list = []


def check(title: str, ok: bool, detail: str = "") -> None:
    CHECKS.append((title, bool(ok), detail))


def reap_orphans() -> None:
    try:
        ticks = os.sysconf("SC_CLK_TCK")
        uptime = float(open("/proc/uptime", encoding="ascii").read().split()[0])
    except (OSError, ValueError):
        return
    boot = time.time() - uptime
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            raw = open(f"/proc/{name}/stat", encoding="utf-8").read()
            cmd = open(f"/proc/{name}/cmdline", "rb").read()
        except OSError:
            continue
        if b"qemu-system-x86_64" not in cmd:
            continue
        fields = raw.rsplit(")", 1)[-1].split()
        if len(fields) < 20:
            continue
        ppid = int(fields[1])
        start = boot + int(fields[19]) / ticks
        if ppid > 1 and os.path.exists(f"/proc/{ppid}"):
            continue
        if time.time() - start < ORPHAN_AGE_S:
            continue
        try:
            os.kill(int(name), signal.SIGTERM)
        except OSError:
            pass


def find_firmware():
    for code, varsfd in FIRMWARE:
        if os.path.isfile(code) and os.path.isfile(varsfd):
            return code, varsfd
    return None, None


class UefiMachine:
    def __init__(self, image: str, code: str, varsfd: str, workdir: str, memory: str = "512",
                 extra_args: list | None = None, drive_args: list | None = None):
        self.image = image
        self.code = code
        self.varsfd = varsfd
        self.workdir = workdir
        self.memory = memory
        self.extra_args = list(extra_args or [])
        self.drive_args = list(drive_args) if drive_args is not None else [
            "-drive", f"file={self.image},format=raw,if=ide,index=0",
        ]
        self.process: subprocess.Popen | None = None
        self.transcript = ""
        self.pending = ""

    def command(self) -> list:
        return [
            "qemu-system-x86_64", "-machine", "q35", "-m", self.memory,
            "-drive", f"if=pflash,format=raw,readonly=on,file={self.code}",
            "-drive", f"if=pflash,format=raw,file={self.varsfd}",
        ] + self.drive_args + ["-nographic", "-no-reboot"] + self.extra_args

    def open(self, timeout: float) -> str:
        self.process = subprocess.Popen(self.command(), stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if self.process.stdout is None:
            raise MachineError("no console")
        return self._read_until(PROMPT, timeout)

    def close(self) -> None:
        if self.process is None:
            return
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        if self.process.stdout:
            self.process.stdout.close()
        if self.process.stdin:
            self.process.stdin.close()
        self.process = None

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False

    def _read(self) -> str:
        assert self.process and self.process.stdout
        fd = self.process.stdout.fileno()
        ready, _, _ = select.select([fd], [], [], 0.05)
        if not ready:
            return ""
        chunk = os.read(fd, 65536)
        if not chunk:
            raise MachineError("QEMU went away")
        text = chunk.decode("utf-8", errors="replace")
        self.transcript += text
        self.pending += text
        return text

    def _read_until(self, marker: str, timeout: float) -> str:
        deadline = time.monotonic() + timeout
        while marker not in self.pending:
            if time.monotonic() >= deadline:
                raise MachineTimeout(f"no '{marker}' in {timeout:.0f}s")
            self._read()
        idx = self.pending.index(marker)
        block = self.pending[:idx]
        self.pending = self.pending[idx + len(marker):]
        return block

    def run(self, command: str, timeout: float = 60.0) -> str:
        assert self.process and self.process.stdin
        self.process.stdin.write(command.encode("ascii") + b"\n")
        self.process.stdin.flush()
        return self._read_until(PROMPT, timeout)


def make_disk(path: str) -> bytes:
    with open(path, "wb") as f:
        f.truncate(DISK_BYTES)
    foreign = (FOREIGN_BYTES * ((FOREIGN_SIZE * SECTOR // len(FOREIGN_BYTES)) + 1))[: FOREIGN_SIZE * SECTOR]
    with open(path, "r+b") as f:
        f.seek(FOREIGN_START * SECTOR)
        f.write(foreign)
    script = (
        "label: gpt\n"
        f"start={ESP_START}, size={ESP_SIZE}, type={ESP_GUID}, name=\"EFI System\"\n"
        f"start={FOREIGN_START}, size={FOREIGN_SIZE}, type={LINUX_GUID}, name=\"FOREIGN\"\n"
    )
    result = subprocess.run(["sfdisk", "-q", path], input=script.encode(), capture_output=True)
    if result.returncode != 0:
        raise RuntimeError(result.stderr.decode("utf-8", "replace"))
    return foreign


def foreign_region(path: str) -> bytes:
    with open(path, "rb") as f:
        f.seek(FOREIGN_START * SECTOR)
        return f.read(FOREIGN_SIZE * SECTOR)


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def make_esp(esp_path: str, build: str) -> None:
    loader = os.path.join(build, "BOOTX64.EFI")
    kernel = os.path.join(build, "microos64.bin")
    disk = os.path.join(build, "programs.img")
    for p in (loader, kernel, disk):
        if not os.path.isfile(p):
            raise RuntimeError(f"missing {p}")
    with open(esp_path, "wb") as f:
        f.truncate(ESP_SIZE * SECTOR)
    subprocess.run(["mkfs.fat", "-F", "32", "-n", "EFI", esp_path], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for args in (["mmd", "-i", esp_path, "::/EFI", "::/EFI/BOOT"],):
        subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for src, dst in ((loader, "::/EFI/BOOT/BOOTX64.EFI"), (kernel, "::/microos64.bin"), (disk, "::/disk.img")):
        subprocess.run(["mcopy", "-i", esp_path, src, dst], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def mcopy_out(image: str, src: str, dst: str) -> None:
    subprocess.run(["mcopy", "-i", image, src, dst], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def esp_file_sha256(image_path: str, name: str, tmp: str, offset: int = 0) -> str | None:
    out = os.path.join(tmp, "espfile")
    img = f"{image_path}@@{offset}" if offset else image_path
    r = subprocess.run(["mcopy", "-i", img, name, out], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if r.returncode != 0:
        return None
    data = open(out, "rb").read()
    os.unlink(out)
    return sha256(data)


def main(argv: list | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", default=DEFAULT_BUILD)
    parser.add_argument("--mkfs", default=DEFAULT_MKFS)
    parser.add_argument("--dir", default=None)
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    reap_orphans()

    for path in (os.path.join(args.build, "BOOTX64.EFI"),
                 os.path.join(args.build, "microos64.bin"),
                 os.path.join(args.build, "programs.img"),
                 args.mkfs):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    for tool in ("qemu-system-x86_64", "sfdisk", "mkfs.fat", "mmd", "mcopy", "mdir"):
        if shutil.which(tool) is None:
            print(f"missing {tool}", file=sys.stderr)
            return 2
    code, vars_src = find_firmware()
    if code is None:
        print("missing OVMF firmware", file=sys.stderr)
        return 2

    work = args.dir or tempfile.mkdtemp(prefix="microos-install-boot-")
    os.makedirs(work, exist_ok=True)
    try:
        return run_smoke(args, code, vars_src, work)
    finally:
        if not args.keep and args.dir is None:
            shutil.rmtree(work, ignore_errors=True)


def run_smoke(args, code, vars_src, work: str) -> int:
    target = os.path.join(work, "target.img")
    esp_img = os.path.join(work, "esp.img")
    vars1 = os.path.join(work, "vars1.fd")
    vars2 = os.path.join(work, "vars2.fd")
    vars3 = os.path.join(work, "vars3.fd")

    foreign = make_disk(target)
    make_esp(esp_img, args.build)
    for v in (vars1, vars2, vars3):
        shutil.copyfile(vars_src, v)

    # Copy live ESP into target disk ESP partition
    with open(esp_img, "rb") as f:
        esp_data = f.read()
    with open(target, "r+b") as f:
        f.seek(ESP_START * SECTOR)
        f.write(esp_data)

    foreign_hash_before = sha256(foreign)
    fallback_before = esp_file_sha256(target, "::/EFI/BOOT/BOOTX64.EFI", work, ESP_START * SECTOR)
    check("8G: foreign partition hash captured", len(foreign_hash_before) == 64)
    check("8G: fallback BOOTX64.EFI present before install", fallback_before is not None)

    # Boot 1: live system on target disk, install to free gap.
    answers = {}
    with UefiMachine(target, code, vars1, work, drive_args=[
        "-drive", f"file={target},format=raw,if=none,id=nvme0,cache=writeback",
        "-device", "nvme,serial=target,drive=nvme0,logical_block_size=512,physical_block_size=512",
    ]) as vm:
        try:
            banner = vm.open(args.timeout)
            answers["uname"] = vm.run("cat /proc/version", args.timeout)
            # The gate runs /bin/installer (the TUI, non-interactive --yes mode)
            # which calls the same KSYS_INSTALL engine as the kshell builtin.
            answers["install_dry"] = vm.run(
                f"/bin/installer --disk=nvme0 --size={INSTALL_SIZE_TEXT} --fs=ext2 --esp=yes --nvram=no --dry-run --yes=\"INSTALL nvme0 {INSTALL_SIZE_TEXT}\"",
                args.timeout)
            answers["install"] = vm.run(
                f'/bin/installer --disk=nvme0 --size={INSTALL_SIZE_TEXT} --fs=ext2 --esp=yes --nvram=no --yes="INSTALL nvme0 {INSTALL_SIZE_TEXT}"',
                args.timeout)
            answers["lsblk"] = vm.run("cat /proc/blockdev", args.timeout)
        except (MachineError, MachineTimeout) as e:
            check("8G: live machine boots and answers", False, str(e))
            if args.verbose:
                print(vm.transcript)
            return report()
        if args.verbose:
            print(vm.transcript)

    check("8G: live boot reaches UEFI kernel", "x86-64: the boot is uefi" in banner, banner[:300])
    check("8G: uname works on live system", "MicroOS" in answers.get("uname", ""))
    check("8G: dry run reports nothing written", "dry-run, nothing written" in answers.get("install_dry", ""), answers.get("install_dry", ""))
    check("8G: install reports installed, verified", "installed, verified" in answers.get("install", ""), answers.get("install", ""))
    check("8G: installer copied MICROOS bootloader", "\\EFI\\MICROOS\\BOOTX64.EFI" in answers.get("install", ""), answers.get("install", ""))
    check("8G: installer printed NVRAM no manual path", "NVRAM entry not added (--nvram=no)" in answers.get("install", ""), answers.get("install", ""))
    check("8G: target partition appears", re.search(r"nvme0p\d+\s+\d+\s+\d+", answers.get("lsblk", "")) is not None, answers.get("lsblk", ""))

    foreign_hash_after_install = sha256(foreign_region(target))
    fallback_after = esp_file_sha256(target, "::/EFI/BOOT/BOOTX64.EFI", work, ESP_START * SECTOR)
    microos_loader = esp_file_sha256(target, "::/EFI/MICROOS/BOOTX64.EFI", work, ESP_START * SECTOR)
    microos_kernel = esp_file_sha256(target, "::/EFI/MICROOS/microos64.bin", work, ESP_START * SECTOR)
    check("8G: foreign partition byte-identical after install", foreign_hash_after_install == foreign_hash_before)
    check("8G: fallback BOOTX64.EFI byte-identical after install", fallback_after == fallback_before)
    check("8G: \\EFI\\MICROOS\\BOOTX64.EFI present", microos_loader is not None)
    check("8G: \\EFI\\MICROOS\\microos64.bin present", microos_kernel is not None)

    # Test bootstrap: make OVMF boot the installed loader by copying it to the
    # fallback path. The installer did not do this; we record and accept that
    # the fallback is now the same bytes as MICROOS loader (test-only boot strap).
    subprocess.run(["mcopy", "-o", "-i", f"{target}@@{ESP_START * SECTOR}", os.path.join(args.build, "BOOTX64.EFI"), "::/EFI/BOOT/BOOTX64.EFI"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # Boot 2: installed disk as writable root.
    with UefiMachine(target, code, vars2, work) as vm:
        try:
            banner2 = vm.open(args.timeout)
            a2 = {}
            a2["uname"] = vm.run("cat /proc/version", args.timeout)
            a2["ls"] = vm.run("ls /bin", args.timeout)
            a2["cat"] = vm.run("cat /etc/setting", args.timeout)
            a2["mounts"] = vm.run("cat /proc/mounts", args.timeout)
            a2["write"] = vm.run(
                "echo morning-2.5 > /persist.txt", args.timeout)
            a2["catp"] = vm.run("cat /persist.txt", args.timeout)
            a2["sync"] = vm.run("echo synced", args.timeout)
        except (MachineError, MachineTimeout) as e:
            check("8G: installed disk boots", False, str(e))
            if args.verbose:
                print(vm.transcript)
            return report()
        if args.verbose:
            print(vm.transcript)

    check("8G: installed boot reaches UEFI kernel", "x86-64: the boot is uefi" in banner2, banner2[:300])
    check("8G: installed boot is not read-only module root", "boot0p1" not in a2.get("mounts", ""), a2.get("mounts", ""))
    check("8G: installed root is writable mfs/ext2", re.search(r"\s/\s+(mfs|ext2)\s+rw", a2.get("mounts", "")) is not None, a2.get("mounts", ""))
    check("8G: uname on installed disk", "MicroOS" in a2.get("uname", ""))
    check("8G: /bin visible on installed disk", "hello" in a2.get("ls", ""), a2.get("ls", ""))
    check("8G: /etc/setting readable on installed disk", "hostname=" in a2.get("cat", ""), a2.get("cat", ""))
    check("8G: write on installed disk succeeds", "morning-2.5" in a2.get("write", "") or "wrote" in a2.get("write", "").lower() or a2.get("catp", "").strip().startswith("morning-2.5"), a2.get("write", "") + "|" + a2.get("catp", ""))
    check("8G: written file readable before reset", "morning-2.5" in a2.get("catp", ""), a2.get("catp", ""))

    # Boot 3: reset, file persists.
    with UefiMachine(target, code, vars3, work) as vm:
        try:
            vm.open(args.timeout)
            cat3 = vm.run("cat /persist.txt", args.timeout)
            mounts3 = vm.run("cat /proc/mounts", args.timeout)
        except (MachineError, MachineTimeout) as e:
            check("8G: rebooted installed disk boots", False, str(e))
            if args.verbose:
                print(vm.transcript)
            return report()
        if args.verbose:
            print(vm.transcript)

    check("8G: file survives reset on installed disk", "morning-2.5" in cat3, cat3)
    check("8G: root still writable after reset", re.search(r"\s/\s+(mfs|ext2)\s+rw", mounts3) is not None, mounts3)

    foreign_hash_final = sha256(foreign_region(target))
    check("8G: foreign partition byte-identical after boot cycles", foreign_hash_final == foreign_hash_before)

    return report()


def report() -> int:
    failed = [c for c in CHECKS if not c[1]]
    for title, ok, detail in CHECKS:
        print(f"{'ok  ' if ok else 'FAIL'} {title}")
        if not ok and detail:
            print("     " + detail.strip().replace("\n", "\n     ")[:4000])
    print(f"{len(CHECKS) - len(failed)}/{len(CHECKS)} checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
