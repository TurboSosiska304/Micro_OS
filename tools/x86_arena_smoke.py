#!/usr/bin/env python3
"""Micro OS — arena/window smoke: bigmap works beyond the old 96 MiB window.

Boots the x86 image, runs:
  - bigmap 150: must map and touch 150 MiB, print 'ok'
  - bigmap 1000: must fail with a clear error, machine must still respond

Uses -m 1024 so physical RAM is enough for 150 MiB of user frames (with
the identity-map hole at 256 MiB-768 MiB the usable frames are 0-256 MiB
plus 768 MiB-1 GiB in that RAM size).

Exit 0 on success, 1 on a failed check, 2 when prerequisites missing.
"""

from __future__ import annotations

import argparse
import os
import re
import select
import shutil
import subprocess
import sys
import time

from qemu_session import drive_args, machine_args

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86")
BASE_IMAGE = os.path.join(BUILD, "programs.img")
DEFAULT_IMAGE = os.path.join(BUILD, "arena-smoke.img")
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

    def command(self) -> list[str]:
        return [
            "qemu-system-x86_64",
            "-kernel",
            os.path.join(BUILD, "loader32.elf"),
            "-initrd",
            os.path.join(BUILD, "microos64.bin"),
            "-m",
            "1024",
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
                block = self.buffer[:idx]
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


def make_image(path: str) -> None:
    if not os.path.isfile(BASE_IMAGE):
        raise FileNotFoundError(f"missing {BASE_IMAGE}: run make x86-disk")
    src = os.path.abspath(BASE_IMAGE)
    dst = os.path.abspath(path)
    if src == dst:
        return
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", default=DEFAULT_IMAGE)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio"])
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    try:
        make_image(args.image)
    except FileNotFoundError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2

    m = Machine(args.image, args.disk, args.timeout, args.verbose)
    try:
        m.open()
        print("==> boot ok")

        # Test 1: bigmap 150
        print("==> bigmap 150")
        out = m.run("bigmap 150", timeout=120.0)
        print(out)
        if "150 MiB touched in" not in out or ", ok" not in out:
            print("FAIL: bigmap 150 did not succeed", file=sys.stderr)
            return 1
        print("==> bigmap 150 ok")

        # Test 2: bigmap 1000 (should fail gracefully)
        print("==> bigmap 1000")
        out2 = m.run("bigmap 1000", timeout=60.0)
        print(out2)
        if "failed" not in out2.lower() and "error" not in out2.lower() and "enomem" not in out2.lower():
            # Check for "mmap ... failed" message from our program
            if "bigmap: mmap" not in out2 or "failed" not in out2:
                print("FAIL: bigmap 1000 did not fail clearly", file=sys.stderr)
                return 1
        print("==> bigmap 1000 refused ok")

        # Test 3: machine still alive
        print("==> echo alive")
        out3 = m.run("echo alive", timeout=30.0)
        if "alive" not in out3:
            print("FAIL: machine not responsive after bigmap 1000", file=sys.stderr)
            return 1

        print("==> all arena smoke checks passed")
        return 0
    except TimeoutError as e:
        print(f"TIMEOUT: {e}", file=sys.stderr)
        return 1
    except MachineGone as e:
        print(f"GONE: {e}", file=sys.stderr)
        return 1
    finally:
        m.close()


if __name__ == "__main__":
    sys.exit(main())
