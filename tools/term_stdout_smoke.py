#!/usr/bin/env python3
"""Smoke: kernel commands produce stdout when run through /bin/sh.

This catches the /proc/cmd bug where command output was printed to the
kernel console instead of the calling process's stdout, so output vanished
inside the wm terminal (pty) and in redirections.

The commands are run via /bin/sh with stdout redirected to a file, then the
file is read back. If output leaked to the kernel console the file is empty.

Usage:
  python3 tools/term_stdout_smoke.py [--build DIR] [--image PATH]
"""
from __future__ import annotations

import argparse
import os
import sys

from qemu_session import Machine

PROMPT = "$ "


def sh_run(m: Machine, cmd: str, timeout: float = 30.0) -> str:
    before = len(m.transcript)
    m.send_line(cmd)
    if not m.wait_for(PROMPT, timeout=timeout):
        return m.transcript[before:].decode(errors="replace") + "\n<TIMEOUT>"
    return m.transcript[before:].decode(errors="replace")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default="build-x86")
    ap.add_argument("--image", default=None)
    args = ap.parse_args()

    image = args.image or os.path.join(args.build, "programs.img")
    m = Machine(args.build, image)
    m.open(timeout=60)
    m.send_line("/bin/sh")
    if not m.wait_for(PROMPT, timeout=20):
        print("FAIL: could not enter /bin/sh")
        m.close()
        return 1

    # (name, command, expected_substrings_any)
    checks = [
        ("id", "id", ["uid="]),
        ("whoami", "whoami", ["root", "user"]),
        ("df", "df", ["block", "free", "mount"]),
        ("wifi info", "wifi info", ["wifi:"]),
        ("gpu", "gpu", ["gpu:"]),
        ("echo HELLO", "echo HELLO", ["HELLO"]),
        ("ls /bin", "ls /bin", ["sh", "kcmd"]),
        ("memtest 1", "memtest 1", ["memtest", "pass", "ok"]),
    ]

    passed = 0
    failures = []
    for name, cmd, needles in checks:
        # Redirect stdout to a file so we only see output that really went
        # to the process's stdout (not leaked to the kernel console).
        out = sh_run(m, f"{cmd} > /tmp/_o.txt", timeout=30)
        if "<TIMEOUT>" in out:
            failures.append((name, "timeout"))
            print(f"BAD  {name}: timeout")
            continue
        cat = sh_run(m, "cat /tmp/_o.txt", timeout=15)
        if "<TIMEOUT>" in cat:
            failures.append((name, "cat timeout"))
            print(f"BAD  {name}: cat timeout")
            continue
        low = cat.lower()
        if not any(n.lower() in low for n in needles):
            failures.append((name, f"missing {needles} in captured stdout"))
            print(f"BAD  {name}: missing any of {needles}")
            print(f"     captured: {cat.strip()[:200]!r}")
            continue
        passed += 1
        print(f"OK   {name}")

    # Also verify a non-redirected run produces text (the console/serial case).
    out = sh_run(m, "echo HELLO", timeout=10)
    if "HELLO" not in out:
        failures.append(("echo direct", "missing HELLO"))
        print("BAD  echo direct: missing HELLO")
    else:
        passed += 1
        print("OK   echo direct")

    total = len(checks) + 1
    m.close()
    print(f"\nTERM_STDOUT: {passed} of {total} OK")
    if failures:
        print("FAILURES:")
        for name, reason in failures:
            print(f"  - {name}: {reason}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
