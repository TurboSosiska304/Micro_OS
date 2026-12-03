#!/usr/bin/env python3
"""Micro OS — gate: the shell of the person is /bin/sh.

Boots the machine into /bin/sh (no shell=kshell), checks that every program-
class command exists in /bin and answers, and checks that no kernel-debug
command appears in /bin.

    tools/x86_sh_only_smoke.py [--build DIR] [--image PATH] [--disk BUS]
                               [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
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

# Commands a person needs: they must exist as /bin/<name>.
# acpi, gpuring, suspend are program-class but in work by other lanes; the
# gate records them separately and does not fail on their absence.
PROGRAM_CMDS = [
    "uname",
    "uptime",
    "ps",
    "echo",
    "sleep",
    "kill",
    "dmesg",
    "free",
    "ulimit",
    "clear",
    "shutdown",
    "poweroff",
    "halt",
    "reboot",
    "pwd",
    "ls",
    "tree",
    "cat",
    "mkdir",
    "rm",
    "df",
    "lsblk",
    "mount",
    "umount",
    "fsck",
    "chmod",
    "chown",
    "chgrp",
    "stat",
    "mfetch",
    "time",
    "sync",
    "wifi",
    "gpu",
]

# Program-class commands intentionally deferred to other lanes.
DEFERRED_PROGRAM_CMDS = ["acpi", "gpuring", "suspend"]

# Kernel-debug/kshell-internal commands: they must NOT appear in /bin.
KERNEL_DEBUG_CMDS = [
    "memtest",
    "bt",
    "abi",
    "modules",
    "panic",
    # "crash" is a debug/test program used by smoke gates; kept in /bin.
    "smp",
    "path",
    "jobs",
    "fg",
    "bg",
    "help",
]


def sh_run(machine: Machine, command: str, timeout: float = 30.0) -> str:
    return machine.run(command, timeout=timeout)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="/bin/sh-only smoke gate")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    parser.add_argument("--image", default=None)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    build = os.path.abspath(args.build)
    image = os.path.abspath(args.image) if args.image else os.path.join(build, "programs.img")
    loader = os.path.join(build, "loader32.elf")
    kernel_bin = os.path.join(build, "microos64.bin")
    for path in (loader, kernel_bin, image):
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
            print(detail[-400:])

    try:
        # Boot directly into /bin/sh getty session (no shell=kshell).
        with Machine(build, image, disk=args.disk, append=None, prompt="$ ") as machine:
            startup = machine.open(timeout=min(90.0, args.timeout))
            full = machine.transcript.decode("utf-8", errors="replace")
            expect("boots to $ prompt (no shell=kshell)", True, startup)
            expect(
                "session runs /bin/sh",
                "session: the console session runs /bin/sh" in startup
                or "session: the console session program is /bin/sh" in startup
                or "session: the console session runs /bin/sh" in full
                or "session: the console session program is /bin/sh" in full,
                startup[-400:],
            )
            expect("shell prompt is ring 3", "SH: cpl 3" in startup, startup[-400:])
            expect("kernel shell prompt not shown", "microos> " not in startup, startup[-400:])

            # Every program-class command must exist in /bin.
            for cmd in PROGRAM_CMDS:
                block = sh_run(machine, f"ls /bin/{cmd}", timeout=20.0)
                present = f"/bin/{cmd}" in block or cmd in block.splitlines()[-1:] or (
                    "no such file" not in block.lower() and "not found" not in block.lower()
                )
                # ls prints the name on success; on failure it reports error.
                present = present and "no such file" not in block.lower() and "not found" not in block.lower()
                expect(f"program exists: /bin/{cmd}", present, block)

            # Every program-class command should answer to --help or run.
            # Some commands treat --help as a path; for those we only check existence above.
            safe_help = {
                "uname", "uptime", "ps", "echo", "sleep", "kill", "dmesg", "free",
                "ulimit", "clear", "shutdown", "poweroff", "halt", "reboot", "pwd",
                "ls", "cat", "df", "lsblk", "mount", "umount", "fsck", "chmod",
                "chown", "chgrp", "stat", "mfetch", "time", "sync", "wifi", "gpu",
                "tree",
            }
            for cmd in PROGRAM_CMDS:
                if cmd not in safe_help:
                    continue
                block = sh_run(machine, f"/bin/{cmd} --help", timeout=20.0)
                not_found = "not found" in block.lower() or "no such file" in block.lower()
                answered = (not not_found) and len(block.strip()) > 0
                expect(f"program answers: {cmd} --help", answered, block)

            # Deferred program commands: report, don't fail.
            for cmd in DEFERRED_PROGRAM_CMDS:
                block = sh_run(machine, f"ls /bin/{cmd}", timeout=20.0)
                present = "no such file" not in block.lower() and "not found" not in block.lower()
                status = "present" if present else "deferred/missing"
                print(f"INFO: deferred program {cmd}: {status}")

            # No kernel-debug command in /bin.
            for cmd in KERNEL_DEBUG_CMDS:
                block = sh_run(machine, f"ls /bin/{cmd}", timeout=20.0)
                absent = "no such file" in block.lower() or "not found" in block.lower() or (
                    f"/bin/{cmd}" not in block and cmd not in [l.strip() for l in block.splitlines()]
                )
                # be strict: if ls exits showing the file, it's present
                lines = [l.strip() for l in block.replace("\r", "").splitlines() if l.strip()]
                # Ignore the echoed command itself; ls reports the path on success.
                present = any(
                    (l == f"/bin/{cmd}" or l == cmd) and not l.startswith("ls ")
                    for l in lines
                ) or any(
                    l.endswith(f"/bin/{cmd}") and not l.startswith("ls ")
                    for l in lines
                )
                expect(f"kernel-debug absent from /bin: {cmd}", not present, block)

    except (MachineError, RuntimeError, OSError) as err:
        expect("smoke execution", False, str(err))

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
