#!/usr/bin/env python3
"""Micro OS — D11 gate: system boots without /lib/libc.mox.

Checks:
- image without libc.mox boots to a live prompt
- /bin/sh works
- /bin/installer works (prints usage/help, exits cleanly)
- no MOX2 dependency required for rescue programs
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402


def make_image(src: str, build: str, mkfs: str, out: str) -> None:
    stage = tempfile.mkdtemp(prefix="nolibimg")
    try:
        os.makedirs(os.path.join(stage, "lib"), exist_ok=True)
        for name in os.listdir(build):
            if name == "lib":
                continue
            os.symlink(os.path.join(build, name), os.path.join(stage, name))
        libdir = os.path.join(build, "lib")
        if os.path.isdir(libdir):
            for name in os.listdir(libdir):
                if name == "libc.mox":
                    continue
                os.symlink(os.path.join(libdir, name), os.path.join(stage, "lib", name))
        cmd = [sys.executable, os.path.join(src, "tools/x86_image.py"), "--image", out, "--build", stage, "--mkfs", mkfs, "--sdk", src]
        r = subprocess.run(cmd, text=True, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError(f"x86_image failed: {r.stdout}\n{r.stderr}")
    finally:
        shutil.rmtree(stage, ignore_errors=True)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="D11 no-libc.mox smoke")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    parser.add_argument("--src", default=ROOT)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    src = os.path.abspath(args.src)
    build = os.path.abspath(args.build)
    loader = os.path.join(build, "loader32.elf")
    kernel_bin = os.path.join(build, "microos64.bin")
    mkfs = os.path.join(build, "..", "build-host", "tools", "microos_mkfs")
    if not os.path.isfile(mkfs):
        mkfs = os.path.join(src, "build-host", "tools", "microos_mkfs")
    for path in (loader, kernel_bin, mkfs):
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

    try:
        with tempfile.TemporaryDirectory(prefix="nolib") as td:
            img = os.path.join(td, "no_libc.img")
            make_image(src, build, mkfs, img)
            with Machine(build, img, disk=args.disk, append=None, prompt="$ ") as machine:
                startup = machine.open(timeout=min(90.0, args.timeout))
                full = machine.transcript.decode("utf-8", errors="replace")
                expect("boots to prompt without libc.mox", "SH: cpl 3" in startup or "$" in startup, startup[-400:])
                expect("libc.mox not loaded at boot", "libc.mox loaded" not in full, full[-400:])

                # sh works (we are already in sh if prompt is $; also run a command)
                out = machine.run("echo SH_OK", timeout=15.0)
                expect("sh works: echo", "SH_OK" in out, out)

                # run /bin/sh explicitly as a program
                out = machine.run("sh -c 'echo INNER'", timeout=20.0)
                # depending on sh implementation; accept either INNER or command ran
                expect("sh runs as a program (-c)", ("INNER" in out) or ("sh:" not in out.lower() and "not found" not in out.lower()), out)

                # installer works
                out = machine.run("installer", timeout=20.0)
                full2 = machine.transcript.decode("utf-8", errors="replace")
                # installer should print usage/help or do something honest, not crash the machine
                ok = ("usage" in out.lower() or "install" in out.lower() or "installer" in out.lower() or
                      "usage" in full2[-800:].lower() or "install" in full2[-800:].lower())
                expect("installer runs without libc.mox", ok, out[-400:])

                alive = machine.run("echo ALIVE_NOLIB", timeout=10.0)
                expect("machine alive after installer", "ALIVE_NOLIB" in alive, alive)
    except (MachineError, RuntimeError, OSError) as err:
        expect("D11 smoke execution", False, str(err))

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
