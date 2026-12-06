#!/usr/bin/env python3
"""Smoke: /bin/sh pipelines (cmd1 | cmd2 | ...).

Runs real pipe cases through /bin/sh in QEMU and checks output and that a
broken side does not hang the shell. This is the 2.7 pipe gate.

Usage:
  python3 tools/sh_pipe_smoke.py [--build DIR] [--image PATH]
"""
from __future__ import annotations

import argparse
import os
import re
import sys

from qemu_session import Machine

PROMPT = "$ "


def sh_run(m: Machine, cmd: str, timeout: float = 30.0) -> str:
    before = len(m.transcript)
    m.send_line(cmd)
    if not m.wait_for(PROMPT, timeout=timeout):
        return m.transcript[before:].decode(errors="replace") + "\n<TIMEOUT>"
    return m.transcript[before:].decode(errors="replace")


def last_number(text: str) -> int | None:
    # Skip the echoed command line; take the last line that is just a number.
    for line in text.replace("\r", "").split("\n"):
        line = line.strip()
        if line.isdigit():
            # keep scanning; we want the output number, which appears after echo
            pass
    nums = [int(l.strip()) for l in text.replace("\r", "").split("\n") if l.strip().isdigit()]
    # first number may be from echo in some cases? no, echo prints the command.
    # The command echo is "echo a|wc -l" - not a number. So any pure-number line is output.
    return nums[-1] if nums else None


def has_line(text: str, value: str) -> bool:
    for line in text.replace("\r", "").split("\n"):
        if line.strip() == value:
            return True
    return False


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

    failures: list[tuple[str, str]] = []
    passed = 0

    def ok(name: str) -> None:
        nonlocal passed
        passed += 1
        print(f"OK   {name}")

    def bad(name: str, reason: str, out: str = "") -> None:
        failures.append((name, reason))
        print(f"BAD  {name}: {reason}")
        if out:
            print(f"     out: {out.strip()[:200]!r}")

    # 1. echo a|cat
    out = sh_run(m, "echo a|cat")
    if "<TIMEOUT>" in out:
        bad("echo a|cat", "timeout", out)
    elif not has_line(out, "a"):
        bad("echo a|cat", "missing 'a'", out)
    else:
        ok("echo a|cat")

    # 2. echo a|wc -l -> 1
    out = sh_run(m, "echo a|wc -l")
    n = last_number(out)
    if "<TIMEOUT>" in out:
        bad("echo a|wc -l", "timeout", out)
    elif n != 1:
        bad("echo a|wc -l", f"expected 1, got {n}", out)
    else:
        ok("echo a|wc -l")

    # 3. ls /bin|wc -l -> positive number
    out = sh_run(m, "ls /bin|wc -l")
    n = last_number(out)
    if "<TIMEOUT>" in out:
        bad("ls /bin|wc -l", "timeout", out)
    elif n is None or n < 1:
        bad("ls /bin|wc -l", f"expected positive count, got {n}", out)
    else:
        ok(f"ls /bin|wc -l ({n})")

    # 4. grep root /etc/passwd|wc -l -> 1
    out = sh_run(m, "grep root /etc/passwd|wc -l")
    n = last_number(out)
    if "<TIMEOUT>" in out:
        bad("grep root /etc/passwd|wc -l", "timeout", out)
    elif n != 1:
        bad("grep root /etc/passwd|wc -l", f"expected 1, got {n}", out)
    else:
        ok("grep root /etc/passwd|wc -l")

    # 5. echo x|cat|cat -> x (3 stages)
    out = sh_run(m, "echo x|cat|cat")
    if "<TIMEOUT>" in out:
        bad("echo x|cat|cat", "timeout", out)
    elif not has_line(out, "x"):
        bad("echo x|cat|cat", "missing 'x'", out)
    else:
        ok("echo x|cat|cat")

    # 6. error on one side must not hang: left side produces, right side exits
    out = sh_run(m, "echo hello|true")
    if "<TIMEOUT>" in out:
        bad("echo hello|true", "timeout (hung)", out)
    else:
        ok("echo hello|true (no hang)")

    # 7. error on one side must not hang: left side fails, right side reads EOF
    out = sh_run(m, "false|cat")
    if "<TIMEOUT>" in out:
        bad("false|cat", "timeout (hung)", out)
    else:
        ok("false|cat (no hang)")

    # 8. shell still alive after pipes
    out = sh_run(m, "echo STILLALIVE")
    if "<TIMEOUT>" in out or not has_line(out, "STILLALIVE"):
        bad("shell alive after pipes", "no response", out)
    else:
        ok("shell alive after pipes")

    total = passed + len(failures)
    m.close()
    print(f"\nSH_PIPE: {passed} of {total} OK")
    if failures:
        print("FAILURES:")
        for name, reason in failures:
            print(f"  - {name}: {reason}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
