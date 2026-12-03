#!/usr/bin/env python3
"""Smoke gate: a C compiler runs on Micro OS itself.

Boots x86-64 image into /bin/sh, compiles /etc/hello.c with cc, runs the
resulting program, checks output and exit code.
"""
from __future__ import annotations

import argparse
import os
import shutil
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402

SH_PROMPT = b"$ "


def wait_sh(machine: Machine, timeout: float = 60.0) -> str:
    if not machine.wait_for("$ ", timeout=timeout):
        raise MachineError("sh prompt not seen")
    idx = machine.pending.find(SH_PROMPT)
    block = machine.pending[:idx]
    machine.pending = machine.pending[idx + len(SH_PROMPT):]
    return block.decode("utf-8", errors="replace")


def sh_run(machine: Machine, cmd: str, timeout: float = 120.0) -> str:
    machine.send_line(cmd)
    return wait_sh(machine, timeout=timeout)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    ap.add_argument("--image", default=None)
    ap.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    ap.add_argument("--timeout", type=float, default=300.0)
    args = ap.parse_args(argv)

    build = os.path.abspath(args.build)
    image = os.path.abspath(args.image) if args.image else os.path.join(build, "programs.img")
    for p in (os.path.join(build, "loader32.elf"), os.path.join(build, "microos64.bin"), image):
        if not os.path.isfile(p):
            print(f"missing {p}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 not found", file=sys.stderr)
        return 2

    checks: list[tuple[str, bool, str]] = []

    def ok(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        print(("OK" if cond else "FAIL") + ": " + name)
        if detail and not cond:
            print(detail[-600:])

    with Machine(build, image, disk=args.disk) as m:
        m.open(timeout=min(90.0, args.timeout))
        # Get to /bin/sh
        m.send_line("exec /bin/sh")
        startup = wait_sh(m, timeout=min(90.0, args.timeout))
        ok("reached $ prompt", True, startup)

        # Compile
        blk = sh_run(m, "cc /etc/hello.c -o /tmp/hello", timeout=240.0)
        ok("cc command returned to prompt", True, blk)

        # File exists and is executable MOX/ELF-ish? just check it runs
        blk = sh_run(m, "ls /tmp/hello", timeout=30.0)
        ok("output file exists", "hello" in blk and "not found" not in blk.lower() and "no such" not in blk.lower(), blk)

        # Run it
        blk = sh_run(m, "/tmp/hello", timeout=60.0)
        ok("hello prints Hello, world", "Hello, world" in blk, blk)

        # exit code 0 - use shell: /tmp/hello; echo RC:$?
        blk = sh_run(m, "/tmp/hello; echo RC:$?", timeout=60.0)
        ok("hello exit code 0", "RC:0" in blk, blk)

    failed = [n for n, c, _ in checks if not c]
    if failed:
        print(f"FAILED {len(failed)}/{len(checks)}: {', '.join(failed)}")
        return 1
    print(f"PASS {len(checks)}/{len(checks)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
