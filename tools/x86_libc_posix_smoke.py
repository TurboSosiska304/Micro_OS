#!/usr/bin/env python3
"""Micro OS — the POSIX libc behaviour gate (3.1 #1).

Boots the x86-64 image, runs /bin/posixtest for each group, and checks
behaviour (not symbol presence). Groups: stat/fstat, utime/futimens,
opendir/readdir/closedir, glob, mmap/msync, printf formats, strerror.

    python3 tools/x86_libc_posix_smoke.py [--image PATH] [--build DIR] [--timeout SECONDS] [--verbose]
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import tempfile

from qemu_session import Machine, MachineError
from x86_image import build_image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_BUILD = os.path.join(ROOT, "build-x86")
DEFAULT_IMAGE = os.path.join(DEFAULT_BUILD, "programs.img")
DEFAULT_MKFS = os.path.join(ROOT, "build-host", "tools", "microos_mkfs")

GROUPS = [
    ("stat", "exec /bin/posixtest stat"),
    ("utime", "exec /bin/posixtest utime"),
    ("dir", "exec /bin/posixtest dir"),
    ("glob", "exec /bin/posixtest glob"),
    ("mmap", "exec /bin/posixtest mmap"),
    ("printf", "exec /bin/posixtest printf"),
    ("strerror", "exec /bin/posixtest strerror"),
]


def parse(text: str):
    passes = []
    fails = []
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("PASS "):
            passes.append(s[5:].strip())
        elif s.startswith("FAIL "):
            fails.append(s[5:].strip())
    return passes, fails


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", default=DEFAULT_IMAGE)
    parser.add_argument("--build", default=DEFAULT_BUILD)
    parser.add_argument("--mkfs", default=DEFAULT_MKFS)
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    image = os.path.abspath(args.image)
    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    if not os.path.exists(image):
        print(f"x86-libc-posix-smoke: missing image: {image}", file=sys.stderr)
        return 2
    if not os.path.exists(os.path.join(build, "loader32.elf")):
        print(f"x86-libc-posix-smoke: missing build: {build}", file=sys.stderr)
        return 2
    if not os.path.exists(mkfs):
        print(f"x86-libc-posix-smoke: missing mkfs: {mkfs}", file=sys.stderr)
        return 2
    posixtest = os.path.join(build, "posixtest.mox")
    if not os.path.exists(posixtest):
        print(f"x86-libc-posix-smoke: missing {posixtest}: build posixtest.mox", file=sys.stderr)
        return 2

    # Build a temp image with posixtest injected (test program, not in release image).
    tmpdir = tempfile.mkdtemp(prefix="mos-posix-")
    test_image = os.path.join(tmpdir, "posix.img")
    try:
        rc = build_image(
            test_image,
            build,
            mkfs,
            24,
            extra=["--program", f"/bin/posixtest={posixtest}"],
        )
        if rc != 0:
            print("x86-libc-posix-smoke: image build failed", file=sys.stderr)
            return 2

        total_pass = 0
        total_fail = 0
        results = []

        try:
            with Machine(build, test_image) as machine:
                machine.open(timeout=args.timeout)
                for name, cmd in GROUPS:
                    try:
                        out = machine.run(cmd, timeout=60.0)
                    except MachineError as e:
                        results.append((name, [], [f"machine error: {e}"], ""))
                        continue
                    p, f = parse(out)
                    if not p and not f:
                        f = [f"no PASS/FAIL output (rc?)"]
                    results.append((name, p, f, out))
        except MachineError as e:
            print(f"x86-libc-posix-smoke: machine error: {e}", file=sys.stderr)
            return 1
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)

    print("x86-libc-posix-smoke:")
    for name, p, f, out in results:
        total_pass += len(p)
        total_fail += len(f)
        status = "OK" if not f else "FAIL"
        print(f"  [{status}] {name}: {len(p)} pass, {len(f)} fail")
        if args.verbose or f:
            for item in f:
                print(f"    FAIL {item}")
        if args.verbose:
            for line in out.splitlines():
                print(f"    | {line}")

    print(f"  total: {total_pass} pass, {total_fail} fail, {len(results)} groups")

    if total_fail > 0:
        print(f"x86-libc-posix-smoke: FAIL ({total_fail} failures)")
        return 1
    if total_pass < 20:
        print(f"x86-libc-posix-smoke: FAIL (too few passes: {total_pass})")
        return 1
    print("x86-libc-posix-smoke: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
