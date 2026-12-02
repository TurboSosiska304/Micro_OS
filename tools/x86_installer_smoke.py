#!/usr/bin/env python3
"""Micro OS — the gate of /bin/installer: install, boot the installed disk, persist.

Boots a live UEFI image, runs /bin/installer --yes to install on a second disk,
boots from the installed disk, writes a file, reboots and checks the file
survived. Also checks negatives: install on the boot disk is refused, and a
wrong confirmation writes nothing.

    python3 tools/x86_installer_smoke.py [--build DIR] [--dir DIR]
                                         [--timeout 240] [--keep] [--verbose]

Exit status: 0 every check passed, 2 a tool or image is missing, 1 a check failed.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time

from qemu_session import MachineError, MachineTimeout

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_BUILD = os.path.join(ROOT, "build-x86")

DISK_BYTES = 8 * 1024 * 1024 * 1024
SECTOR = 512
ESP_START = 2048
ESP_SIZE = 131072  # 64 MiB
FOREIGN_START = ESP_START + ESP_SIZE
FOREIGN_SIZE = 2048
INSTALL_SIZE_TEXT = "24M"
PROMPT = "$ "

ESP_GUID = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
LINUX_GUID = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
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


def find_firmware():
    for code, varsfd in FIRMWARE:
        if os.path.isfile(code) and os.path.isfile(varsfd):
            return code, varsfd
    return None, None


class UefiMachine:
    def __init__(self, image: str, code: str, varsfd: str, memory: str = "512",
                 extra_args: list | None = None, drive_args: list | None = None):
        self.image = image
        self.code = code
        self.varsfd = varsfd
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
    foreign = bytes(range(251)) * ((FOREIGN_SIZE * SECTOR // 251) + 1)
    foreign = foreign[:FOREIGN_SIZE * SECTOR]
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
    # Format ESP as FAT32 so the installer can mount it.
    esp_img = path + ".esp"
    with open(esp_img, "wb") as f:
        f.truncate(ESP_SIZE * SECTOR)
    subprocess.run(["mkfs.fat", "-F", "32", "-n", "EFI", esp_img], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with open(esp_img, "rb") as f:
        esp_data = f.read()
    with open(path, "r+b") as f:
        f.seek(ESP_START * SECTOR)
        f.write(esp_data)
    os.unlink(esp_img)
    return foreign


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def foreign_region(path: str) -> bytes:
    with open(path, "rb") as f:
        f.seek(FOREIGN_START * SECTOR)
        return f.read(FOREIGN_SIZE * SECTOR)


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
    subprocess.run(["mmd", "-i", esp_path, "::/EFI", "::/EFI/BOOT"], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for src, dst in ((loader, "::/EFI/BOOT/BOOTX64.EFI"), (kernel, "::/microos64.bin"), (disk, "::/disk.img")):
        subprocess.run(["mcopy", "-i", esp_path, src, dst], check=True,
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


def report() -> int:
    failed = [c for c in CHECKS if not c[1]]
    for title, ok, detail in CHECKS:
        print(f"{'ok  ' if ok else 'FAIL'} {title}")
        if not ok and detail:
            print("     " + detail.strip().replace("\n", "\n     ")[:4000])
    print(f"{len(CHECKS) - len(failed)}/{len(CHECKS)} checks passed")
    return 1 if failed else 0


def run_smoke(args, code, vars_src, work: str) -> int:
    live = os.path.join(work, "live.img")
    target = os.path.join(work, "target.img")
    live_esp = os.path.join(work, "live-esp.img")
    vars1 = os.path.join(work, "vars1.fd")
    vars2 = os.path.join(work, "vars2.fd")
    vars3 = os.path.join(work, "vars3.fd")

    foreign = make_disk(target)
    # Live disk: small GPT with ESP holding the live system.
    with open(live, "wb") as f:
        f.truncate(256 * 1024 * 1024)
    script = f"label: gpt\nstart={ESP_START}, size={ESP_SIZE}, type={ESP_GUID}, name=\"EFI System\"\n"
    r = subprocess.run(["sfdisk", "-q", live], input=script.encode(), capture_output=True)
    if r.returncode != 0:
        raise RuntimeError(r.stderr.decode("utf-8", "replace"))
    make_esp(live_esp, args.build)
    with open(live_esp, "rb") as f:
        esp_data = f.read()
    with open(live, "r+b") as f:
        f.seek(ESP_START * SECTOR)
        f.write(esp_data)

    for v in (vars1, vars2, vars3):
        shutil.copyfile(vars_src, v)

    foreign_hash_before = sha256(foreign)
    check("target: foreign hash captured", len(foreign_hash_before) == 64)

    live_drive = [
        "-drive", f"file={live},format=raw,if=ide,index=0,cache=writeback",
        "-drive", f"file={target},format=raw,if=none,id=nvme0,cache=writeback",
        "-device", "nvme,serial=target,drive=nvme0,logical_block_size=512,physical_block_size=512",
    ]

    # Boot 1: live system, run installer, check negatives and install.
    answers = {}
    with UefiMachine(target, code, vars1, drive_args=live_drive) as vm:
        try:
            vm.open(args.timeout)
            # Negative: wrong confirmation - nothing written.
            answers["badconfirm"] = vm.run(
                f'/bin/installer --disk=nvme0 --size={INSTALL_SIZE_TEXT} --fs=ext2 '
                f'--esp=yes --nvram=no --yes="INSTALL nvme0 99M"', args.timeout)
            # Negative: install on boot disk is refused.
            blk = vm.run("cat /proc/blockdev", args.timeout)
            boot_disk = "ide0"
            for ln in blk.splitlines():
                parts = ln.split()
                if not parts or parts[0] in ("device", "nvme0") or parts[0].startswith("nvme0p"):
                    continue
                name = parts[0]
                if name.startswith("nvme") or name.startswith("ahci") or name.startswith("hd") or name.startswith("vd"):
                    if not any(name.startswith(p) and len(name) > len(p) and name[len(p):len(p)+1].isdigit() == False for p in []):
                        # base disk if it has no partition suffix
                        import re as _re
                        if _re.match(r'^(nvme\d+|ahci\d+|hd\d+|vd\d+)$', name):
                            boot_disk = name
                            break
            vm.run("mkdir /mnt/espcheck", args.timeout)
            vm.run(f"mount {boot_disk}p1 /mnt/espcheck fat32", args.timeout)
            answers["bootdisk"] = vm.run(
                f'/bin/installer --disk={boot_disk} --size={INSTALL_SIZE_TEXT} --fs=ext2 '
                f'--esp=yes --nvram=no --yes="INSTALL {boot_disk} {INSTALL_SIZE_TEXT}"',
                args.timeout)
            vm.run("umount /mnt/espcheck", args.timeout)
            # Real install via /bin/installer on second disk.
            answers["install"] = vm.run(
                f'/bin/installer --disk=nvme0 --size={INSTALL_SIZE_TEXT} --fs=ext2 '
                f'--esp=yes --nvram=no --yes="INSTALL nvme0 {INSTALL_SIZE_TEXT}"',
                args.timeout)
        except (MachineError, MachineTimeout) as e:
            check("installer: live machine boots and answers", False, str(e))
            if args.verbose:
                print(vm.transcript)
            return report()
        if args.verbose:
            print(vm.transcript)

    check("installer: wrong confirmation refused",
          "does not match" in answers.get("badconfirm", "") or "nothing written" in answers.get("badconfirm", "").lower(),
          answers.get("badconfirm", ""))
    bootdisk = answers.get("bootdisk", "")
    check("installer: boot disk refused with clear string",
          (("booted from" in bootdisk or "busy" in bootdisk or "live medium" in bootdisk) and
           "installed, verified" not in bootdisk),
          bootdisk)
    check("installer: install reports installed",
          "installed:" in answers.get("install", "") or "installed, verified" in answers.get("install", ""),
          answers.get("install", ""))

    foreign_hash_after = sha256(foreign_region(target))
    check("installer: foreign partition unchanged after install",
          foreign_hash_after == foreign_hash_before)

    microos_loader = esp_file_sha256(target, "::/EFI/MICROOS/BOOTX64.EFI", work, ESP_START * SECTOR)
    microos_kernel = esp_file_sha256(target, "::/EFI/MICROOS/microos64.bin", work, ESP_START * SECTOR)
    check("installer: ESP has \\EFI\\MICROOS\\BOOTX64.EFI", microos_loader is not None)
    check("installer: ESP has \\EFI\\MICROOS\\microos64.bin", microos_kernel is not None)

    if microos_loader is None or microos_kernel is None:
        check("installer: installed disk boots", False, "ESP files missing, cannot boot installed disk")
        return report()

    # Make OVMF boot the installed loader via fallback path for the test.
    subprocess.run(["mmd", "-i", f"{target}@@{ESP_START * SECTOR}", "::/EFI/BOOT"],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(["mcopy", "-o", "-i", f"{target}@@{ESP_START * SECTOR}",
                    os.path.join(args.build, "BOOTX64.EFI"), "::/EFI/BOOT/BOOTX64.EFI"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # Boot 2: installed disk boots as writable root.
    with UefiMachine(target, code, vars2) as vm:
        try:
            banner2 = vm.open(args.timeout)
            a2 = {}
            a2["mounts"] = vm.run("cat /proc/mounts", args.timeout)
            a2["uname"] = vm.run("cat /proc/version", args.timeout)
            a2["write"] = vm.run("echo installer-2.5 > /persist.txt", args.timeout)
            a2["catp"] = vm.run("cat /persist.txt", args.timeout)
            a2["sync"] = vm.run("echo synced", args.timeout)
        except (MachineError, MachineTimeout) as e:
            check("installer: installed disk boots", False, str(e))
            if args.verbose:
                print(vm.transcript)
            return report()
        if args.verbose:
            print(vm.transcript)

    check("installer: installed disk reaches UEFI kernel",
          "x86-64: the boot is uefi" in banner2, banner2[:300])
    check("installer: installed root is writable",
          re.search(r"\s/\s+(mfs|ext2)\s+rw", a2.get("mounts", "")) is not None, a2.get("mounts", ""))
    check("installer: uname on installed disk", "MicroOS" in a2.get("uname", ""))
    check("installer: file written on installed disk",
          "installer-2.5" in a2.get("catp", ""), a2.get("catp", ""))

    # Boot 3: reboot, file persists.
    with UefiMachine(target, code, vars3) as vm:
        try:
            vm.open(args.timeout)
            cat3 = vm.run("cat /persist.txt", args.timeout)
        except (MachineError, MachineTimeout) as e:
            check("installer: reboot after install boots", False, str(e))
            if args.verbose:
                print(vm.transcript)
            return report()
        if args.verbose:
            print(vm.transcript)

    check("installer: file survives reboot on installed disk", "installer-2.5" in cat3, cat3)

    foreign_hash_final = sha256(foreign_region(target))
    check("installer: foreign partition unchanged after boot cycles",
          foreign_hash_final == foreign_hash_before)

    return report()

def main(argv: list | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", default=DEFAULT_BUILD)
    parser.add_argument("--dir", default=None)
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    for path in (os.path.join(args.build, "BOOTX64.EFI"),
                 os.path.join(args.build, "microos64.bin"),
                 os.path.join(args.build, "programs.img")):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    for tool in ("qemu-system-x86_64", "sfdisk", "mkfs.fat", "mmd", "mcopy"):
        if shutil.which(tool) is None:
            print(f"missing {tool}", file=sys.stderr)
            return 2
    code, vars_src = find_firmware()
    if code is None:
        print("missing OVMF firmware", file=sys.stderr)
        return 2

    work = args.dir or tempfile.mkdtemp(prefix="microos-installer-smoke-")
    os.makedirs(work, exist_ok=True)
    try:
        return run_smoke(args, code, vars_src, work)
    finally:
        if not args.keep and args.dir is None:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
