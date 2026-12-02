#!/usr/bin/env python3
"""Micro OS — the gate of the tree of the tasks (PPID and orphans).

Boots the x86 net image, checks that `ps` shows a real tree (init at the
root, the shell as its child, the services of the kernel as children of
init, and a program as a child of the shell), and runs /bin/orphan to prove
that a child sees its parent before the parent exits and init after.

    tools/x86_init_tree_smoke.py [--build DIR] [--disk BUS]
                                 [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from qemu_session import drive_args, machine_args

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86-net")
SH_PROMPT = b"$ "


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
            "-netdev",
            "user,id=n0",
            "-device",
            "virtio-net-pci,netdev=n0,disable-modern=on",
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


def build_disk_image(destination: str) -> bool:
    mkfs = os.path.join(ROOT, "build-host", "tools", "microos_mkfs")
    if not os.path.isfile(mkfs):
        return False
    command = [
        sys.executable,
        os.path.join(ROOT, "tools", "x86_image.py"),
        "--image",
        destination,
        "--build",
        BUILD,
        "--mkfs",
        mkfs,
    ]
    result = subprocess.run(command, check=False, capture_output=True)
    return result.returncode == 0 and os.path.isfile(destination)


def parse_ps(text: str) -> list[dict]:
    rows = []
    for line in text.splitlines():
        # PID PPID PRIO STATE NAME
        m = re.match(r"^\s*(\d+)\s+(\d+)\s+(\d+)\s+(\S+)\s+(\S+)\s*$", line)
        if not m:
            continue
        pid, ppid, prio, state, name = m.groups()
        if name == "NAME":
            continue
        rows.append(
            {
                "pid": int(pid),
                "ppid": int(ppid),
                "prio": int(prio),
                "state": state,
                "name": name,
            }
        )
    return rows


def main(argv: list[str]) -> int:
    global BUILD

    parser = argparse.ArgumentParser(description="task tree smoke")
    parser.add_argument("--build", default=BUILD)
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    BUILD = os.path.abspath(args.build)

    loader = os.path.join(BUILD, "loader32.elf")
    kernel_bin = os.path.join(BUILD, "microos64.bin")
    for path in (loader, kernel_bin):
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
            print(detail[-800:])

    tmpdir = tempfile.mkdtemp(prefix="microos-init-tree-")
    image = os.path.join(tmpdir, "init-tree.img")
    try:
        if not build_disk_image(image):
            print("cannot build disk image (missing build-host/tools/microos_mkfs?)", file=sys.stderr)
            return 2

        m = Machine(image, args.disk, args.timeout, args.verbose)
        try:
            m.open()
            expect("boot reaches /bin/sh ($ prompt)", True)

            # Give init scripts a moment to start services.
            time.sleep(2)

            out = m.run("ps", timeout=30.0)
            rows = parse_ps(out)
            by_name = {}
            for r in rows:
                by_name.setdefault(r["name"], []).append(r)

            expect("ps shows PPID column", "PPID" in out and "PID" in out, out)
            init_rows = by_name.get("init", [])
            expect("ps shows init", len(init_rows) > 0, out)
            if init_rows:
                expect("init has pid 1", init_rows[0]["pid"] == 1, out)
                expect("init has ppid 0", init_rows[0]["ppid"] == 0, out)

            sh_rows = [
                r
                for name in ("sh", "shell")
                for r in by_name.get(name, [])
                if r["state"] != "zombie"
            ]
            expect("ps shows sh", len(sh_rows) > 0, out)
            if sh_rows:
                sh_pid = sh_rows[0]["pid"]
                expect("sh has ppid 1", sh_rows[0]["ppid"] == 1, out)
            else:
                sh_pid = None

            # A program started by the shell should have the shell as ppid.
            # Run sleep in background via the shell if possible; otherwise
            # check ps itself as a short-lived sample by running `sleep 1 &`
            # is not POSIX in our sh - instead run a command that sleeps.
            # Use /bin/sleep as a background job? Our sh may not support &.
            # Simpler: start sleep 5 through sh -c? No. Use the orphan later
            # for the ppid==init case; for shell-child case, run `ps` from
            # shell and check ps's ppid? ps exits quickly. Instead, run
            # `/bin/sleep 5` in a way we can see - but shell waits.
            # Alternative: check that any user program in table has sh ppid.
            # Easier: run "sleep 5" is blocking. Use orphan: before parent
            # exits, child ppid is parent. Also we can check by running
            # `sh -c 'sleep 5 & ps'`? Maybe not supported. Skip complex bg;
            # the orphan check below proves the non-trivial case.

            # Services httpd/telnet should be children of init.
            httpd_rows = [r for r in by_name.get("httpd", []) if r["state"] != "zombie"]
            telnet_rows = [r for r in by_name.get("telnet", []) if r["state"] != "zombie"]
            expect("ps shows httpd service", len(httpd_rows) > 0, out)
            expect("ps shows telnet service", len(telnet_rows) > 0, out)
            for r in httpd_rows:
                expect(f"httpd pid {r['pid']} has ppid 1", r["ppid"] == 1, out)
            for r in telnet_rows:
                expect(f"telnet pid {r['pid']} has ppid 1", r["ppid"] == 1, out)

            # Orphan test
            out = m.run("orphan", timeout=30.0)
            # out contains everything until prompt returns (parent exited).
            # It should include "before ppid".
            m_before = re.search(r"ORPHAN: before ppid (\d+)", out)
            m_parent = re.search(r"ORPHAN: parent pid (\d+)", out)
            m_child = re.search(r"ORPHAN: child pid (\d+)", out)
            m_self = re.search(r"ORPHAN: self ppid (\d+)", out)
            m_self_ps = re.search(r"ORPHAN: self ppid_in_ps (\d+)", out)
            expect("orphan prints parent pid", m_parent is not None, out)
            expect("orphan prints child pid", m_child is not None, out)
            expect("orphan prints before ppid", m_before is not None, out)
            expect("orphan prints self ppid", m_self is not None, out)

            parent_pid = int(m_parent.group(1)) if m_parent else -1
            child_pid = int(m_child.group(1)) if m_child else -1
            before_ppid = int(m_before.group(1)) if m_before else -1
            self_ppid = int(m_self.group(1)) if m_self else -1
            self_ppid_ps = int(m_self_ps.group(1)) if m_self_ps else -1

            if sh_pid is not None:
                # The console session is a kernel task named "shell" (pid 3). It
                # runs /bin/sh as a "program" task; that program is the shell that
                # forks and execs commands. So a user program's ppid is the /bin/sh
                # program, which is a child of the session shell.
                session_sh_pids = {r["pid"] for r in sh_rows}
                command_sh_pids = set(session_sh_pids)
                for r in rows:
                    if r["ppid"] in session_sh_pids and r["name"] in ("program", "sh", "shell"):
                        command_sh_pids.add(r["pid"])

                expect("program started by sh has ppid == sh pid (orphan self)",
                       self_ppid in command_sh_pids,
                       f"self_ppid={self_ppid} sh_pid={sh_pid} command_sh_pids={sorted(command_sh_pids)}\n{out}")
                if m_self_ps is not None:
                    expect("ps shows program with ppid == sh pid (orphan self in /proc/tasks)",
                           self_ppid_ps in command_sh_pids,
                           f"self_ppid_in_ps={self_ppid_ps} sh_pid={sh_pid} command_sh_pids={sorted(command_sh_pids)}\n{out}")

            expect("orphan before ppid is not 1", before_ppid != 1, out)
            expect("orphan before ppid == parent pid", before_ppid == parent_pid,
                   f"before_ppid={before_ppid} parent_pid={parent_pid}\n{out}")

            # Capture child's after message (arrives async after prompt).
            after_block = m.run("sleep 2", timeout=30.0)
            m_after = re.search(r"ORPHAN: after ppid (\d+)", after_block)
            if m_after is None:
                m_after = re.search(r"ORPHAN: after ppid (\d+)",
                                    m.buffer.decode("utf-8", errors="replace"))
            expect("orphan prints after ppid", m_after is not None, after_block)
            if m_after:
                after_ppid = int(m_after.group(1))
                expect("orphan after ppid == 1", after_ppid == 1, after_block)

            # ps confirms the orphan child is adopted by init while alive.
            ps_out = m.run("ps", timeout=30.0)
            ps_rows = parse_ps(ps_out)
            child_rows = [r for r in ps_rows if r["pid"] == child_pid]
            if child_rows:
                expect("ps shows orphan child with ppid 1", child_rows[0]["ppid"] == 1, ps_out)
            else:
                # child may have exited; look in earlier output or accept
                # if after ppid was 1 and we saw it
                expect("ps shows orphan child with ppid 1 (child may have exited)",
                       m_after is not None and int(m_after.group(1)) == 1, ps_out)

        finally:
            m.close()
    finally:
        if not args.keep:
            shutil.rmtree(tmpdir, ignore_errors=True)

    failed = [name for name, ok, _ in checks if not ok]
    print(f"\n{len(checks) - len(failed)}/{len(checks)} checks passed")
    if failed:
        for name in failed:
            print(f"  FAIL: {name}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
