#!/usr/bin/env python3
"""Smoke: the console session starts the desktop, and the shell is the fallback.

The 3.0 gate: a person's image boots to /bin/wm (from /etc/session), the
terminal is available from the desk, and a missing or broken wm falls back to
/bin/sh with one line in the log. Gates that need the prompt boot with
session=shell or shell=kshell.
"""

from __future__ import annotations

import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.dirname(os.path.abspath(__file__))


class Machine:
    def __init__(self, loader: str, kernel: str, disk: str, append: str | None = None):
        self.loader = loader
        self.kernel = kernel
        self.disk = disk
        self.append = append
        self.proc: subprocess.Popen | None = None
        self.serial: socket.socket | None = None
        self.monitor: socket.socket | None = None
        self.serial_path = ""
        self.monitor_path = ""
        self.work = ""
        self.text = ""

    def open(self, timeout: float) -> bool:
        self.work = tempfile.mkdtemp(prefix="wm-session-", dir="/tmp/opencode")
        self.serial_path = os.path.join(self.work, "serial.sock")
        self.monitor_path = os.path.join(self.work, "monitor.sock")
        cmd = [
            "qemu-system-x86_64", "-m", "256M", "-smp", "2",
            "-kernel", self.loader, "-initrd", self.kernel,
            "-drive", f"file={self.disk},format=raw,if=ide,index=0,cache=writeback",
            "-display", "none", "-no-reboot",
            "-chardev", f"socket,id=ser0,path={self.serial_path},server=on,wait=off",
            "-serial", "chardev:ser0",
            "-monitor", f"unix:{self.monitor_path},server,nowait",
        ]
        if self.append:
            cmd += ["-append", self.append]
        self.proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.serial = self._connect(self.serial_path, 30.0)
        self.monitor = self._connect(self.monitor_path, 30.0)
        return self.wait("microos>", timeout) or self.wait("$ ", timeout) or self.wait("wm:", timeout)

    def _connect(self, path: str, timeout: float) -> socket.socket:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if os.path.exists(path):
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                try:
                    s.connect(path)
                except OSError:
                    s.close()
                else:
                    s.settimeout(0.2)
                    return s
            time.sleep(0.05)
        raise RuntimeError(f"no socket {path}")

    def read(self) -> str:
        if self.serial is None:
            return ""
        while True:
            try:
                data = self.serial.recv(4096)
            except socket.timeout:
                break
            except OSError:
                break
            if not data:
                break
            self.text += data.decode("utf-8", errors="replace")
        return self.text

    def wait(self, needle: str, timeout: float) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.read()
            if needle in self.text:
                return True
            if self.proc and self.proc.poll() is not None:
                self.read()
                return needle in self.text
            time.sleep(0.05)
        self.read()
        return needle in self.text

    def sendline(self, line: str) -> None:
        if self.serial is None:
            return
        self.serial.sendall((line + "\n").encode("ascii"))

    def sendkey(self, key: str) -> None:
        if self.monitor is None:
            return
        try:
            self.monitor.sendall(f"sendkey {key}\n".encode("ascii"))
            time.sleep(0.1)
            self.monitor.recv(4096)
        except OSError:
            pass

    def screendump(self, path: str) -> bool:
        if self.monitor is None:
            return False
        try:
            self.monitor.sendall(f"screendump {path}\n".encode("ascii"))
            time.sleep(0.5)
            self.monitor.recv(4096)
        except OSError:
            return False
        return os.path.exists(path) and os.path.getsize(path) > 0

    def close(self) -> None:
        for s in (self.serial, self.monitor):
            if s is not None:
                try:
                    s.close()
                except OSError:
                    pass
        if self.proc is not None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        if self.work:
            shutil.rmtree(self.work, ignore_errors=True)


def build_image(x86_image: str, image: str, build: str, mkfs: str, session: str, extra: list[str] | None = None) -> None:
    cmd = [sys.executable, x86_image, "--image", image, "--build", build, "--mkfs", mkfs, "--session", session]
    cmd += extra or []
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(r.stdout + r.stderr)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    ap.add_argument("--mkfs", default=os.path.join(ROOT, "build-host", "tools", "microos_mkfs"))
    ap.add_argument("--timeout", type=float, default=180.0)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    build = os.path.abspath(args.build)
    loader = os.path.join(build, "loader32.elf")
    kernel = os.path.join(build, "microos64.bin")
    x86_image = os.path.join(TOOLS, "x86_image.py")
    mkfs = os.path.abspath(args.mkfs)
    for p in (loader, kernel, x86_image, mkfs):
        if not os.path.exists(p):
            print(f"SKIP: missing {p}")
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("SKIP: missing qemu-system-x86_64")
        return 2

    checks: list[tuple[str, bool, str]] = []
    def ok(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        print(("OK" if cond else "FAIL") + f": {name}")
        if detail and (args.verbose or not cond):
            print(detail[-400:])

    work = tempfile.mkdtemp(prefix="wm-smoke-", dir="/tmp/opencode")
    try:
        # Positive: session=wm boots to desktop.
        img = os.path.join(work, "wm.img")
        build_image(x86_image, img, build, mkfs, "wm")
        m = Machine(loader, kernel, img)
        try:
            m.open(args.timeout)
            up = m.wait("wm: the desktop is up", args.timeout)
            ok("session=wm boots to desktop", up, m.text[-600:])
            ok("wm desktop log line present", "wm: the desktop is up" in m.text, m.text[-400:])
            # Ctrl+Alt+F1 opens a terminal.
            for _ in range(6):
                m.sendkey("ctrl-alt-f1")
                if m.wait("wm: window term", 20.0):
                    break
            ok("Ctrl+Alt+F1 opens terminal window", "wm: window term" in m.text, m.text[-500:])
            term_up = m.wait("term: the window of the terminal is up", 60.0)
            ok("terminal window is up", term_up or "term: the window of the terminal is up" in m.text, m.text[-400:])
        finally:
            m.close()

        # Positive control: session=shell override keeps prompt.
        m2 = Machine(loader, kernel, img, append="session=shell")
        try:
            m2.open(args.timeout)
            got = m2.wait("$ ", args.timeout)
            ok("session=shell override gives $ prompt", got, m2.text[-400:])
            ok("session=shell does not auto-start wm", "wm: the desktop is up" not in m2.text, m2.text[-400:])
        finally:
            m2.close()

        # Negative: wm missing/fails -> fallback to /bin/sh with log line.
        img_bad = os.path.join(work, "bad.img")
        build_image(x86_image, img_bad, build, mkfs, "sh",
                    extra=["--text", "/etc/session=exec /bin/nonexistent\n"])
        m3 = Machine(loader, kernel, img_bad)
        try:
            m3.open(args.timeout)
            got = m3.wait("$ ", args.timeout)
            ok("missing wm falls back to $ prompt", got, m3.text[-500:])
            ok("fallback log line present", "session: the desk gave the shell back" in m3.text, m3.text[-600:])
            ok("machine alive after wm failure", got, m3.text[-200:])
        finally:
            m3.close()
    finally:
        shutil.rmtree(work, ignore_errors=True)

    total = len(checks)
    passed = sum(1 for _, c, _ in checks if c)
    print(f"\n{passed}/{total} checks passed")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
