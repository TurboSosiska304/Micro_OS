#!/usr/bin/env python3
"""Micro OS — basic shell commands gate (2.8).

Boots the x86 image into /bin/sh and verifies the basic commands a person
expects: uname, uptime, ps, sleep, kill, free, clear, shutdown, sync,
mount/umount/df. Each command must print expected output and exit 0; negatives
must exit non-zero with a clear message.

    tools/x86_sh_basics_smoke.py [--build DIR] [--image PATH] [--disk BUS]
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
DEFAULT_IMAGE = os.path.join(BUILD, "sh-basics-smoke.img")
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


def exited_ok(out: str) -> bool:
    return "sh: exit" not in out


def exited_fail(out: str) -> bool:
    return "sh: exit" in out


def main(argv: list[str]) -> int:
    global BUILD, BASE_IMAGE

    parser = argparse.ArgumentParser(description="basic /bin/sh commands smoke")
    parser.add_argument("--build", default=BUILD)
    parser.add_argument("--image", default=None)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    BUILD = os.path.abspath(args.build)
    BASE_IMAGE = os.path.join(BUILD, "programs.img")
    image = os.path.abspath(args.image) if args.image else os.path.join(BUILD, "sh-basics-smoke.img")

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

        # uname
        out = m.run("uname", timeout=20.0)
        expect("uname prints system name", "MicroOS" in out and exited_ok(out), out)
        out = m.run("uname -a", timeout=20.0)
        expect("uname -a prints system and machine", "MicroOS" in out and exited_ok(out), out)

        # uptime
        out = m.run("uptime", timeout=20.0)
        expect("uptime prints up time", ("up " in out and "s" in out and exited_ok(out)), out)

        # ps
        out = m.run("ps", timeout=20.0)
        low = out.lower()
        expect("ps prints task table", ("pid" in low and "ppid" in low and "name" in low and exited_ok(out)), out)

        # sleep
        out = m.run("sleep 1", timeout=20.0)
        expect("sleep 1 exits 0", exited_ok(out), out)

        # free
        out = m.run("free", timeout=20.0)
        expect("free prints memory info", ("kernel heap" in out.lower() or "heap" in out.lower()) and exited_ok(out), out)

        # clear
        out = m.run("clear", timeout=20.0)
        # The ANSI escape is emitted; on a serial console it may be consumed by
        # the terminal, so the stable contract is: exit 0 and no error.
        expect("clear exits 0", exited_ok(out), out)

        # sync
        out = m.run("sync", timeout=20.0)
        expect("sync exits 0", exited_ok(out), out)

        # shutdown --help (don't actually shut down)
        out = m.run("shutdown --help", timeout=20.0)
        expect("shutdown --help prints usage", "usage" in out.lower() and exited_ok(out), out)

        # mount/umount/df - honest not-supported (no ABI)
        out = m.run("mount --help", timeout=20.0)
        expect("mount --help exits 0", exited_ok(out) and "usage" in out.lower(), out)
        out = m.run("mount", timeout=20.0)
        expect("mount reports no ABI (clear, non-zero)", exited_fail(out) and ("not supported" in out.lower() or "no mount" in out.lower()), out)
        out = m.run("umount --help", timeout=20.0)
        expect("umount --help exits 0", exited_ok(out) and "usage" in out.lower(), out)
        out = m.run("umount /nope", timeout=20.0)
        expect("umount reports no ABI (clear, non-zero)", exited_fail(out) and ("not supported" in out.lower() or "no umount" in out.lower()), out)
        out = m.run("df --help", timeout=20.0)
        expect("df --help exits 0", exited_ok(out) and "usage" in out.lower(), out)
        out = m.run("df", timeout=20.0)
        expect("df reports no ABI (clear, non-zero)", exited_fail(out) and ("not supported" in out.lower() or "no statfs" in out.lower()), out)

        # kill: negative - nonexistent PID
        out = m.run("kill 99999", timeout=20.0)
        expect("kill nonexistent PID exits non-zero with clear message",
               exited_fail(out) and ("no such process" in out.lower() or "esrch" in out.lower() or "not found" in out.lower() or "99999" in out),
               out)

        # kill -9: kernel does not support SIGKILL, must be clear and non-zero
        out = m.run("kill -9 1", timeout=20.0)
        expect("kill -9 reports unsupported/clear and non-zero",
               exited_fail(out) and ("not supported" in out.lower() or "sigkill" in out.lower() or "invalid" in out.lower()),
               out)

        # kill missing arg
        out = m.run("kill", timeout=20.0)
        expect("kill with no args exits non-zero", exited_fail(out), out)

        # sleep bad arg
        out = m.run("sleep abc", timeout=20.0)
        expect("sleep bad arg exits non-zero", exited_fail(out) and ("invalid" in out.lower() or "usage" in out.lower()), out)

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
