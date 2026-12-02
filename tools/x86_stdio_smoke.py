#!/usr/bin/env python3
"""Micro OS — stdio/dup2/exec gate (three streams survive exec).

Boots the x86 image into /bin/sh (live, no shell=kshell) and proves:
  - fd table survives exec (redirections applied by the shell reach the
    program through fork+exec);
  - > and < work through open+dup2 in the shell;
  - a program can dup2 its own fds and write to 1/2;
  - stdin can be fed through a file redirect when the shell has no pipes.

    tools/x86_stdio_smoke.py [--build DIR] [--image PATH] [--disk BUS]
                             [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import select
import shutil
import subprocess
import sys
import time

from qemu_session import drive_args, machine_args

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86")
BASE_IMAGE = os.path.join(BUILD, "programs.img")
DEFAULT_IMAGE = os.path.join(BUILD, "stdio-smoke.img")
SH_PROMPT = b"$ "
KLOG_NOISE = "x86-64: the map of a program is W^X"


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

    def command(self) -> list:
        return [
            "qemu-system-x86_64",
            "-kernel",
            os.path.join(BUILD, "loader32.elf"),
            "-initrd",
            os.path.join(BUILD, "microos64.bin"),
            "-m",
            "256",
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
                block = self.buffer[: idx + len(SH_PROMPT)]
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
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    shutil.copyfile(BASE_IMAGE, path)


def first40(text: str) -> str:
    data = text.encode("utf-8", errors="replace")[:40]
    return repr(data)


def strip_noise(text: str) -> str:
    lines = []
    for line in text.splitlines():
        if line.strip() == KLOG_NOISE:
            continue
        lines.append(line)
    return "\n".join(lines)


def file_content(machine: Machine, path: str) -> str:
    out = machine.run(f"cat {path}", timeout=20.0)
    lines = strip_noise(out).splitlines()
    body: list[str] = []
    for line in lines:
        if line.startswith(f"cat {path}"):
            continue
        if line.strip() == "$":
            continue
        body.append(line)
    return "\n".join(body).strip("\n")


def console_without_cmd(out: str, cmd: str) -> str:
    text = strip_noise(out)
    return text.replace(cmd, "", 1)


def main(argv: list[str]) -> int:
    global BUILD, BASE_IMAGE

    parser = argparse.ArgumentParser(description="stdio/dup2/exec smoke gate")
    parser.add_argument("--build", default=BUILD)
    parser.add_argument("--image", default=None)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    BUILD = os.path.abspath(args.build)
    BASE_IMAGE = os.path.join(BUILD, "programs.img")
    image = os.path.abspath(args.image) if args.image else os.path.join(BUILD, "stdio-smoke.img")

    loader = os.path.join(BUILD, "loader32.elf")
    kernel_bin = os.path.join(BUILD, "microos64.bin")
    for path in (loader, kernel_bin, BASE_IMAGE):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2

    checks: list[tuple[str, bool, str]] = []
    file_reports: list[tuple[str, str]] = []

    def expect(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        status = "OK" if cond else "FAIL"
        print(f"{status}: {name}")
        if detail and not cond:
            print(detail[-500:])

    def report_file(name: str, content: str) -> None:
        file_reports.append((name, content))
        print(f"FILE {name} first40={first40(content)} repr={content!r}")

    make_image(image)
    m = Machine(image, args.disk, args.timeout, args.verbose)
    try:
        boot = m.open()
        expect("boot reaches /bin/sh ($ prompt)", "$ " in boot, boot[-200:])

        # 1) echo hi > /tmp/a  -> file has hi, console has no hi from that command
        cmd = "echo hi > /tmp/a"
        out = m.run(cmd, timeout=20.0)
        console = console_without_cmd(out, cmd)
        expect("echo hi > /tmp/a: console has no hi", "hi" not in console, out)
        a_content = file_content(m, "/tmp/a")
        report_file("/tmp/a", a_content)
        expect("echo hi > /tmp/a: file has hi", a_content.strip() == "hi", a_content)

        # 2) cat < /tmp/a -> prints hi
        out = m.run("cat < /tmp/a", timeout=20.0)
        expect("cat < /tmp/a prints hi", "hi" in strip_noise(out), out)

        # 2b) no-space forms: >file and <file
        cmd = "echo ns>/tmp/ns"
        out = m.run(cmd, timeout=20.0)
        console = console_without_cmd(out, cmd)
        expect("echo ns>/tmp/ns: console clean", "ns" not in console, out)
        ns_content = file_content(m, "/tmp/ns")
        report_file("/tmp/ns", ns_content)
        expect("echo ns>/tmp/ns: file has ns", ns_content.strip() == "ns", ns_content)
        out = m.run("cat </tmp/ns", timeout=20.0)
        expect("cat </tmp/ns prints ns", "ns" in strip_noise(out), out)

        # 3) stdio --to/--err (sh has no 2>) -> out has only 1, err only 2, console clean
        cmd = "stdio --to /tmp/out --err /tmp/err"
        out = m.run(cmd, timeout=20.0)
        console = console_without_cmd(out, cmd)
        console_clean3 = ("OUT:stdio1" not in console) and ("ERR:stdio2" not in console)
        expect("stdio --to/--err: console clean", console_clean3, out)
        out_content = file_content(m, "/tmp/out")
        err_content = file_content(m, "/tmp/err")
        report_file("/tmp/out", out_content)
        report_file("/tmp/err", err_content)
        expect("/tmp/out has only OUT marker", out_content.strip() == "OUT:stdio1", out_content)
        expect("/tmp/err has only ERR marker", err_content.strip() == "ERR:stdio2", err_content)

        # 4) no pipes in sh -> feed via < /tmp/in
        m.run("echo data > /tmp/in", timeout=20.0)
        cmd = "stdio < /tmp/in > /tmp/pout"
        out = m.run(cmd, timeout=20.0)
        pout = file_content(m, "/tmp/pout")
        report_file("/tmp/pout", pout)
        expect("stdio < /tmp/in > /tmp/pout has OUT marker", "OUT:stdio1" in pout, pout)
        expect("stdio < /tmp/in > /tmp/pout has data", "data" in pout, pout)

        # 5) stdio --dup prints to file, not console
        cmd = "stdio --dup /tmp/dup.out"
        out = m.run(cmd, timeout=20.0)
        console = console_without_cmd(out, cmd)
        expect("stdio --dup: console clean", "DUP:stdio1" not in console, out)
        dup_content = file_content(m, "/tmp/dup.out")
        report_file("/tmp/dup.out", dup_content)
        expect("stdio --dup: file has DUP marker", "DUP:stdio1" in dup_content, dup_content)

        # 6) semicolon: two commands on one line, in order
        out = m.run("echo one ; echo two", timeout=20.0)
        clean = strip_noise(out)
        lines = [l.strip() for l in clean.splitlines()]
        try:
            i_one = lines.index("one")
        except ValueError:
            i_one = -1
        try:
            i_two = lines.index("two", i_one + 1 if i_one >= 0 else 0)
        except ValueError:
            i_two = -1
        expect(
            "echo one ; echo two prints two lines in order",
            i_one >= 0 and i_two > i_one,
            out,
        )

        # 7) semicolon after a redirecting command (metal case)
        out = m.run("stdio --to /tmp/o --err /tmp/e ; cat /tmp/e", timeout=20.0)
        expect(
            "stdio --to /tmp/o --err /tmp/e ; cat /tmp/e prints ERR:stdio2",
            "ERR:stdio2" in strip_noise(out),
            out,
        )

    finally:
        m.close()
        if not args.keep:
            try:
                os.remove(image)
            except OSError:
                pass

    failed = [name for name, ok, _ in checks if not ok]
    print(f"\nstdio-smoke: {len(checks) - len(failed)}/{len(checks)} checks passed")
    for name, content in file_reports:
        print(f"REPORT {name}: {first40(content)}")
    if failed:
        for name in failed:
            print(f"  FAIL: {name}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
