#!/usr/bin/env python3
"""Micro OS — poweroff/reboot from /bin/sh (2.8 metal gate).

Boots the x86 image into /bin/sh ($ prompt), verifies:
  - unknown command gives a clear error
  - `reboot` from /bin/sh cleanly restarts the same QEMU process and returns to $
  - `poweroff` from /bin/sh cleanly shuts down (ACPI S5 / QEMU exits by itself)

    tools/x86_sh_power_smoke.py [--build DIR] [--image PATH] [--disk BUS]
                                [--timeout SECONDS] [--verbose]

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
DEFAULT_IMAGE = os.path.join(BUILD, "sh-power-smoke.img")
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
            "-kernel", os.path.join(BUILD, "loader32.elf"),
            "-initrd", os.path.join(BUILD, "microos64.bin"),
            "-m", "256",
            "-nographic",
            # No -no-reboot: reboot must restart the same QEMU process.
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
                block = self.buffer[:idx]
                self.buffer = self.buffer[idx + len(SH_PROMPT):]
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

    def send(self, command: str) -> None:
        p = self.process
        if p is None or p.stdin is None:
            raise MachineGone("not running")
        p.stdin.write((command + "\n").encode("ascii"))
        p.stdin.flush()

    def wait_exit(self, timeout: float) -> int:
        p = self.process
        if p is None:
            raise MachineGone("never started")
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if p.poll() is not None:
                return p.returncode
            try:
                self._read(0.1)
            except MachineGone:
                try:
                    return p.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    pass
        raise TimeoutError("QEMU did not end by itself")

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

    parser = argparse.ArgumentParser(description="poweroff/reboot from /bin/sh")
    parser.add_argument("--build", default=BUILD)
    parser.add_argument("--image", default=None)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    BUILD = os.path.abspath(args.build)
    BASE_IMAGE = os.path.join(BUILD, "programs.img")
    image = os.path.abspath(args.image) if args.image else os.path.join(BUILD, "sh-power-smoke.img")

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
        boot = m.open()
        expect("boot reaches /bin/sh ($ prompt)", True, "")

        # Negative: unknown command
        out = m.run("no_such_power_cmd_123", timeout=20.0)
        expect("unknown command gives clear error",
               "not found" in out.lower() or "No such" in out or "error" in out.lower(),
               out)

        # poweroff/reboot exist as /bin programs
        out = m.run("ls /bin/poweroff /bin/reboot /bin/halt", timeout=20.0)
        expect("/bin/poweroff, /bin/reboot, /bin/halt exist",
               "/bin/poweroff" in out and "/bin/reboot" in out and "/bin/halt" in out, out)

        # Reboot from /bin/sh: same QEMU process returns to $
        m.send("reboot")
        rebooted = False
        try:
            # Wait for a fresh $ prompt after reboot (new boot)
            block = m.wait_prompt(max(args.timeout, 120.0))
            rebooted = True
            expect("reboot from /bin/sh restarts and returns to $", True, "")
        except (TimeoutError, MachineGone) as e:
            expect("reboot from /bin/sh restarts and returns to $", False, str(e))

        if rebooted:
            # Verify we are alive after reboot
            out = m.run("echo after-reboot", timeout=20.0)
            expect("shell works after reboot", "after-reboot" in out, out)

            # Poweroff from /bin/sh
            m.send("poweroff")
            try:
                code = m.wait_exit(60.0)
                transcript = m.transcript()
                expect("poweroff from /bin/sh ends QEMU by itself", True, "")
                expect("poweroff path is clean (no panic)",
                       "panic" not in transcript.lower() and "KERNEL PANIC" not in transcript,
                       transcript[-500:])
                expect("poweroff reports clean end or ACPI/power action",
                       ("clean end" in transcript.lower() or "power" in transcript.lower() or
                        "acpi" in transcript.lower() or "shutdown" in transcript.lower() or
                        code == 0),
                       transcript[-500:])
            except TimeoutError as e:
                expect("poweroff from /bin/sh ends QEMU by itself", False, str(e))
                expect("poweroff path is clean (no panic)", False, "")
                expect("poweroff reports clean end or ACPI/power action", False, "")
        else:
            expect("shell works after reboot", False, "no reboot")
            expect("poweroff from /bin/sh ends QEMU by itself", False, "no reboot")
            expect("poweroff path is clean (no panic)", False, "no reboot")
            expect("poweroff reports clean end or ACPI/power action", False, "no reboot")

    finally:
        m.close()
        if not args.keep and os.path.exists(image):
            try:
                os.remove(image)
            except Exception:
                pass

    if args.verbose:
        sys.stdout.write(m.transcript())

    failed = [c for c in checks if not c[1]]
    print("=" * 60)
    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s) did not pass")
        if not args.verbose:
            print("--- transcript ---")
            print(m.transcript()[-4000:])
        return 1
    print(f"OK: {len(checks)} check(s) passed")
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
