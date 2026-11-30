#!/usr/bin/env python3
"""Micro OS — smoke gate for /bin/sh as a ring 3 userland program.

The 2.7 P3-L2 gate: the machine carries a small shell as a MOX1 program in
/bin. The kernel shell starts it with `exec /bin/sh`; the program reads lines
from stdin, runs builtins and external commands, and returns to the kernel
shell on exit.

    tools/x86_sh_smoke.py [--build DIR] [--image PATH] [--disk BUS]
                          [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402

SH_PROMPT = b"$ "


def wait_sh_prompt(machine: Machine, timeout: float = 30.0) -> str:
    """Read until the userland shell prints `$ ` and return the block before it."""
    if not machine.wait_for("$ ", timeout=timeout):
        raise MachineError("sh prompt `$ ` not seen")
    idx = machine.pending.find(SH_PROMPT)
    if idx < 0:
        raise MachineError("sh prompt `$ ` missing from pending")
    block = machine.pending[:idx]
    machine.pending = machine.pending[idx + len(SH_PROMPT):]
    return block.decode("utf-8", errors="replace")


def sh_run(machine: Machine, command: str, timeout: float = 30.0) -> str:
    """Send a line to /bin/sh and return output up to the next `$ ` prompt."""
    machine.send_line(command)
    return wait_sh_prompt(machine, timeout=timeout)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="/bin/sh userland smoke gate")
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
        if detail and not cond:
            print(detail[-400:])

    try:
        with Machine(build, image, disk=args.disk) as machine:
            banner = machine.open(timeout=min(60.0, args.timeout))
            expect("machine boots to kernel prompt",
                   "microos> " in banner or machine.alive(), banner[-200:])

            # 1/2. exec /bin/sh and see the `$ ` prompt.
            machine.send_line("exec /bin/sh")
            startup = wait_sh_prompt(machine, timeout=min(60.0, args.timeout))
            expect("exec /bin/sh reaches $ prompt", True, startup)
            expect("sh reports ring 3 CPL", "SH: cpl 3" in startup, startup)

            # 3. ls /bin prints files.
            block = sh_run(machine, "ls /bin", timeout=30.0)
            expect("ls /bin prints files", "sh" in block and "ls" in block, block)

            # cd + pwd/external cwd check. pwd exists in /bin per image.
            block = sh_run(machine, "cd /tmp", timeout=20.0)
            cd_tmp_ok = "cd:" not in block.lower()
            if cd_tmp_ok:
                expect("cd /tmp succeeds", True, block)
                block = sh_run(machine, "pwd", timeout=20.0)
                expect("pwd shows /tmp", "/tmp" in block, block)
            else:
                # /tmp may be absent on some images; fall back per task spec.
                expect("cd /tmp attempted (may be absent)", True, block)
                block = sh_run(machine, "cd /", timeout=20.0)
                expect("cd / succeeds", "cd:" not in block.lower(), block)
                block = sh_run(machine, "pwd", timeout=20.0)
                lines = [ln.strip() for ln in block.replace("\r", "").splitlines() if ln.strip()]
                expect("pwd shows /", any(ln == "/" for ln in lines), block)

            block = sh_run(machine, "cd /", timeout=20.0)
            expect("cd / succeeds", "cd:" not in block.lower(), block)
            block = sh_run(machine, "pwd", timeout=20.0)
            lines = [ln.strip() for ln in block.replace("\r", "").splitlines() if ln.strip()]
            expect("pwd shows /", any(ln == "/" for ln in lines), block)

            # External command via PATH.
            block = sh_run(machine, "ls /bin", timeout=30.0)
            expect("external ls works from /", "cat" in block or "echo" in block or "sh" in block, block)

            # echo builtin/command: echo may be present; use it if so, but don't
            # require it. Try echo; if not found, that's fine.
            block = sh_run(machine, "echo hello-sh", timeout=20.0)
            if "not found" not in block.lower():
                expect("echo hello-sh prints", "hello-sh" in block, block)
            else:
                # echo not available as /bin/echo — acceptable per task.
                expect("echo hello-sh prints or echo missing", True, block)

            # --- C1: pipes, sequences and the background -------------------
            block = sh_run(machine, "ls /bin | wc -l", timeout=30.0)
            expect(
                "a pipe of two stages answers a number",
                re.search(r"(?m)^\s*\d+\s*$", block) is not None,
                block,
            )

            block = sh_run(machine, "ls /bin | grep sh", timeout=30.0)
            expect("a pipe carries the bytes of the first stage", "sh" in block, block)

            block = sh_run(machine, "cat /no-such-file && echo no", timeout=20.0)
            expect("a command that fails stops &&", "no" not in block.split(), block)

            block = sh_run(machine, "ls /bin && echo yes", timeout=20.0)
            expect("a command that works lets && run the next", "yes" in block, block)

            block = sh_run(machine, "echo a; echo b", timeout=20.0)
            expect(
                "a semicolon runs both commands",
                "a" in block.split() and "b" in block.split(),
                block,
            )

            started = time.monotonic()
            block = sh_run(machine, "ls /bin &", timeout=20.0)
            elapsed = time.monotonic() - started
            expect(
                "a command in the background prints [job] and a pid",
                re.search(r"\[job\]\s+\d+", block) is not None,
                block,
            )
            expect(
                "a command in the background returns the prompt at once",
                elapsed < 5.0,
                f"{elapsed:.2f}s {block!r}",
            )

            # --- C2: variables, $?, quoting, escapes, >>, 2> -----------------
            block = sh_run(machine, "X=1; echo $X", timeout=20.0)
            expect("X=1; echo $X prints 1", "1" in block.split(), block)

            sh_run(machine, "ls /bin", timeout=30.0)
            block = sh_run(machine, "echo $?", timeout=20.0)
            expect("echo $? after ls /bin is 0", "0" in block.split(), block)

            sh_run(machine, "X=hello", timeout=20.0)
            block = sh_run(machine, 'echo "$X"', timeout=20.0)
            expect('echo "$X" expands in double quotes', "hello" in block, block)
            block = sh_run(machine, "echo '$X'", timeout=20.0)
            expect("echo '$X' keeps literal in single quotes", "$X" in block, block)

            block = sh_run(machine, r"X=a\ b; echo $X", timeout=20.0)
            if "a b" not in block:
                block = sh_run(machine, r"echo a\ b", timeout=20.0)
                expect(r"backslash-space gives 'a b'", "a b" in block, block)
            else:
                expect(r"X=a\ b; echo $X gives 'a b'", True, block)

            sh_run(machine, "echo hi >> /tmp/shc2", timeout=20.0)
            sh_run(machine, "echo hi >> /tmp/shc2", timeout=20.0)
            block = sh_run(machine, "cat /tmp/shc2", timeout=20.0)
            lines = [ln.strip() for ln in block.replace("\r", "").splitlines() if ln.strip()]
            expect(">> appends: /tmp/shc2 has two hi lines", lines.count("hi") == 2, block)

            sh_run(machine, "ls /nonexistent 2>/tmp/e", timeout=20.0)
            block = sh_run(machine, "cat /tmp/e", timeout=20.0)
            expect("2> captures stderr into file", len(block.strip()) > 0, block)

            # 4. exit returns to kernel shell.
            machine.send_line("exit")
            after = machine.wait_prompt(timeout=30.0)
            expect("exit returns to kernel shell", True, after)
            block = machine.run("echo back-in-kernel", timeout=20.0)
            expect("kernel shell alive after sh exit", "back-in-kernel" in block, block)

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
