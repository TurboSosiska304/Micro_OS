#!/usr/bin/env python3
"""Smoke: every kernel command is callable from /bin/sh (term).

Runs a representative set of kernel-registered commands through /bin/sh
and checks they reach the real kernel command (not "not found" and not a
lying stub). Prints OK: N of N.

Usage:
  python3 tools/term_commands_smoke.py [--build DIR] [--image PATH]
"""
from __future__ import annotations

import argparse
import os
import sys

from qemu_session import Machine

PROMPT = "$ "


def sh_run(m: Machine, cmd: str, timeout: float = 20.0) -> str:
    before = len(m.transcript)
    m.send_line(cmd)
    m.wait_for(PROMPT, timeout=timeout)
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
    ok = m.wait_for(PROMPT, timeout=20)
    if not ok:
        print("FAIL: could not enter /bin/sh")
        m.close()
        return 1

    # (command, must_contain_any, must_not_contain_any)
    # Commands that must reach the real kernel logic from /bin/sh.
    # Forbidden: shell "not found" (exit 127) or the old lying stubs.
    checks = [
        ("gpu", ["gpu:"], ["exit 127", "command not found. Type 'help'"]),
        ("acpi", ["acpi:", "FADT"], ["exit 127", "command not found. Type 'help'"]),
        ("smp", ["smp:", "cpu"], ["exit 127", "command not found. Type 'help'"]),
        ("ringtest", ["ring:"], ["exit 127", "command not found. Type 'help'"]),
        ("memtest 1", ["memtest", "memory test"], ["exit 127", "command not found. Type 'help'"]),
        ("wifi", ["wifi:"], ["exit 127", "command not found. Type 'help'"]),
        ("df", ["blocks:", "free"], ["exit 127", "no statfs/mount-list syscall"]),
        ("mount", [" on /", "type "], ["exit 127", "no mount syscall"]),
        ("umount /nope", ["umount:"], ["exit 127", "no umount syscall"]),
        ("fsck", ["fsck"], ["exit 127", "no fsck syscall in the ABI"]),
        ("date", ["202"], ["exit 127", "command not found. Type 'help'"]),
        ("uname", ["MicroOS"], ["exit 127"]),
        ("ps", ["PID"], ["exit 127"]),
        ("free", ["free"], ["exit 127"]),
        ("uptime", ["up", "tick", "second"], ["exit 127"]),
        ("dmesg", ["task", "x86-64", "microos"], ["exit 127"]),
        ("sleep 1", [], ["exit 127"]),
        ("poweroff -h", ["usage:", "poweroff"], ["exit 127"]),
        ("suspend -h", ["suspend"], ["exit 127"]),
        ("reboot -h", ["usage:", "reboot"], ["exit 127"]),
        ("halt -h", ["usage:", "halt"], ["exit 127"]),
        ("shutdown --help", ["usage:", "shutdown"], ["exit 127"]),
        ("sync", [], ["exit 127"]),
        ("abi", ["call(s)", "syscall"], ["exit 127", "command not found. Type 'help'"]),
        ("modules", ["module", "state"], ["exit 127", "command not found. Type 'help'"]),
        ("bt", ["bt"], ["exit 127", "command not found. Type 'help'"]),
        ("ls /bin", ["kcmd"], ["exit 127"]),
    ]

    passed = 0
    total = len(checks)
    failures = []
    for cmd, must, must_not in checks:
        try:
            out = sh_run(m, cmd, timeout=30)
        except Exception as e:
            failures.append((cmd, f"timeout/error: {e}"))
            print(f"BAD  {cmd}: timeout/error: {e}")
            continue

        low = out.lower()
        if must:
            if not any(needle.lower() in low for needle in must):
                failures.append((cmd, f"missing any of {must}"))
                print(f"BAD  {cmd}: missing any of {must}")
                continue
        bad = False
        for needle in must_not:
            if needle.lower() in low:
                bad = True
                failures.append((cmd, f"contains forbidden '{needle}'"))
                print(f"BAD  {cmd}: contains forbidden '{needle}'")
                break
        if bad:
            continue
        passed += 1
        print(f"OK   {cmd}")

    m.close()
    print(f"\nTERM_COMMANDS: {passed} of {total} OK")
    if failures:
        print("FAILURES:")
        for cmd, reason in failures:
            print(f"  - {cmd}: {reason}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
