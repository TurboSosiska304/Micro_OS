#!/usr/bin/env python3
"""Micro OS — /bin/sh diagnostics and not-found gate (fix/sh-cmds2).

Boots the x86 image into /bin/sh and verifies that the machine diagnostics
are userland programs, that an unknown command is an error, and that suspend
prints an honest usage.

    tools/x86_sh_cmds2_smoke.py [--build DIR] [--disk BUS] [--timeout SECONDS]
                                [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import select
import shutil
import subprocess
import sys
import time

from qemu_session import drive_args, machine_args

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86")
BASE_IMAGE = os.path.join(BUILD, "programs.img")
DEFAULT_IMAGE = os.path.join(BUILD, "sh-cmds2-smoke.img")
SH_PROMPT = b"$ "


class MachineGone(RuntimeError):
    pass


class Machine:
    def __init__(self, image: str, disk: str, timeout: float, verbose: bool) -> None:
        self.image = image
        self.disk = disk
        self.timeout = timeout
        self.verbose = verbose
        self.buffer = b""
        self.process: subprocess.Popen | None = None

    def command(self) -> list:
        return [
            "qemu-system-x86_64",
            "-kernel",
            os.path.join(BUILD, "loader32.elf"),
            "-initrd",
            os.path.join(BUILD, "microos64.bin"),
            "-m",
            "256",
            "-nographic",
            "-no-reboot",
            *machine_args(self.disk),
            *drive_args(self.image, self.disk),
        ]

    def open(self) -> str:
        self.process = subprocess.Popen(
            self.command(),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        self.buffer = b""
        return self.wait_prompt(self.timeout)

    def _read(self, timeout: float) -> None:
        p = self.process
        if p is None or p.stdout is None:
            raise MachineGone("not running")
        ready, _, _ = select.select([p.stdout.fileno()], [], [], timeout)
        if not ready:
            return
        chunk = os.read(p.stdout.fileno(), 4096)
        if not chunk:
            raise MachineGone("QEMU ended")
        self.buffer += chunk
        if self.verbose:
            sys.stdout.write(chunk.decode("utf-8", errors="replace"))
            sys.stdout.flush()

    def wait_prompt(self, timeout: float) -> str:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            idx = self.buffer.find(SH_PROMPT)
            if idx >= 0:
                block = self.buffer[: idx + len(SH_PROMPT)]
                self.buffer = self.buffer[idx + len(SH_PROMPT) :]
                return block.decode("utf-8", errors="replace")
            self._read(0.1)
        raise TimeoutError(f"no $ prompt in {timeout:.0f}s")

    def run(self, command: str, timeout: float | None = None) -> str:
        p = self.process
        if p is None or p.stdin is None:
            raise MachineGone("not running")
        p.stdin.write((command + "\n").encode("ascii"))
        p.stdin.flush()
        return self.wait_prompt(timeout or self.timeout)

    def close(self) -> None:
        p = self.process
        if p is None:
            return
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        for f in (p.stdout, p.stdin):
            try:
                if f:
                    f.close()
            except Exception:
                pass
        self.process = None

    def transcript(self) -> str:
        return self.buffer.decode("utf-8", errors="replace")


def make_image(path: str) -> None:
    if not os.path.isfile(BASE_IMAGE):
        raise FileNotFoundError(f"missing {BASE_IMAGE}: run make x86-disk")
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    shutil.copyfile(BASE_IMAGE, path)


def main(argv: list[str]) -> int:
    global BUILD, BASE_IMAGE

    parser = argparse.ArgumentParser(description="acpi/gpuring/suspend and not-found smoke")
    parser.add_argument("--build", default=BUILD)
    parser.add_argument("--image", default=None)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    BUILD = os.path.abspath(args.build)
    BASE_IMAGE = os.path.join(BUILD, "programs.img")
    image = os.path.abspath(args.image) if args.image else os.path.join(BUILD, DEFAULT_IMAGE)

    loader = os.path.join(BUILD, "loader32.elf")
    kernel_bin = os.path.join(BUILD, "microos64.bin")
    for path in (loader, kernel_bin, BASE_IMAGE):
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
        if detail and not cond:
            print(detail[-500:])

    make_image(image)
    m = Machine(image, args.disk, args.timeout, args.verbose)
    try:
        m.open()
        expect("boot reaches /bin/sh ($ prompt)", True)

        out = m.run("acpi", timeout=30.0)
        expect("acpi prints PM1a", "PM1a" in out, out)
        expect("acpi prints S5", "S5" in out, out)

        out = m.run("gpuring 2", timeout=60.0)
        expect("gpuring 2 prints fences ok", "fences ok" in out, out)

        out = m.run("nosuchcommand", timeout=20.0)
        expect("nosuchcommand reports not found", "not found" in out.lower(), out)
        expect("nosuchcommand reports code 127", "127" in out, out)

        out = m.run("suspend", timeout=20.0)
        expect("suspend prints usage", "usage" in out.lower(), out)

    except (TimeoutError, MachineGone) as err:
        expect("smoke completes", False, f"{err}\n{m.transcript()}")
    finally:
        m.close()
        if not args.keep and os.path.isfile(image):
            os.unlink(image)

    failures = [n for n, ok, _ in checks if not ok]
    print(f"checks: {len(checks) - len(failures)}/{len(checks)} passed")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
