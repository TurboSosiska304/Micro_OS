#!/usr/bin/env python3
"""Micro OS — smoke gate for the console session that runs /bin/sh.

The 2.7 P3-L3 gate: the console session launches the userland shell as a
program out of /bin/sh, not the kernel shell loop. The machine greets with
the `$ ` prompt of the program, the shell is a ring 3 process, `exit`
restarts it as a getty, and a second `exit` proves the getty is alive.

    tools/x86_getty_smoke.py [--build DIR] [--image PATH] [--disk BUS]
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

from qemu_session import Machine, MachineClosed, MachineError, MachineTimeout  # noqa: E402

def sh_run(machine: Machine, command: str, timeout: float = 30.0) -> str:
    """Send a line to /bin/sh and return output up to the next `$ ` prompt."""
    return machine.run(command, timeout=timeout)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="/bin/sh console session smoke gate")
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
            print(detail[-500:])

    try:
        with Machine(build, image, disk=args.disk, append=None, prompt="$ ") as machine:
            startup = machine.open(timeout=min(90.0, args.timeout))
            expect("machine boots to $ prompt", True, startup)
            full = machine.transcript.decode("utf-8", errors="replace")
            expect(
                "log says session started /bin/sh",
                "session: the console session runs /bin/sh" in startup
                or "session: the console session program is /bin/sh" in startup
                or "session: the console session runs /bin/sh" in full
                or "session: the console session program is /bin/sh" in full,
                startup,
            )
            expect("shell prompt is $ (ring 3)", "SH: cpl 3" in startup, startup)
            expect("kernel shell prompt microos> not shown as session prompt",
                   "microos> " not in startup.split("SH: cpl 3")[-1], startup)

            block = sh_run(machine, "ls /bin", timeout=30.0)
            expect("ls /bin works in userland shell", "sh" in block and "ls" in block, block)

            machine.send_line("exit")
            restart = machine.wait_prompt(timeout=30.0)
            expect("exit restarts shell ($ prompt)", True, restart)
            full = machine.transcript.decode("utf-8", errors="replace")
            expect(
                "log/message reports shell restart",
                "starting a new one" in restart or "starting a new one" in full,
                restart,
            )
            expect("restarted shell is ring 3", "SH: cpl 3" in restart, restart)

            machine.send_line("exit")
            restart2 = machine.wait_prompt(timeout=30.0)
            expect("second exit restarts shell (getty alive)", True, restart2)
            expect("second restarted shell is ring 3", "SH: cpl 3" in restart2, restart2)

        # shell=none: no session program, console stays, machine alive.
        try:
            with Machine(build, image, disk=args.disk, append="shell=none", prompt="$ ") as m2:
                try:
                    m2.open(timeout=20.0)
                    expect("shell=none: no $ prompt appears", False, m2.transcript.decode("utf-8", errors="replace")[-300:])
                except MachineTimeout:
                    pass
                text = m2.transcript.decode("utf-8", errors="replace")
                expect(
                    "shell=none: log reports no session program",
                    "no session program (shell=none)" in text,
                    text[-400:],
                )
                expect("shell=none: machine still alive", m2.alive(), text[-200:])
                expect("shell=none: no microos> prompt", "microos> " not in text, text[-200:])
        except (MachineError, RuntimeError, OSError) as err:
            expect("shell=none check", False, str(err))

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
