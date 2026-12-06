#!/usr/bin/env python3
"""GUI smoke: commands typed in the wm terminal produce visible text.

This is the owner-facing gate: it boots the same UEFI stick image, starts
/bin/wm, opens the terminal window (Alt+T) and types commands into it. A
screendump is taken after each command and compared to a baseline; the
command is considered visible only when the terminal area actually changed
(text was drawn).

This catches the /proc/cmd bug where output went to the kernel console
instead of the calling process's stdout, so the wm terminal stayed silent.

Usage:
  python3 tools/term_gui_smoke.py [--stick build-uefi/stick.img]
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
DEFAULT_STICK = os.path.join(ROOT, "build-uefi", "stick.img")

PROMPT = "$ "
OVMF_DIRS = ["/usr/share/edk2/x64", "/usr/share/OVMF", "/usr/share/edk2/ovmf"]
OVMF_CODE = ["OVMF_CODE.4m.fd", "OVMF_CODE.fd", "OVMF_CODE_4M.fd"]
OVMF_VARS = ["OVMF_VARS.4m.fd", "OVMF_VARS.fd", "OVMF_VARS_4M.fd"]


def find_ovmf(names: list, explicit: str | None, env: str) -> str | None:
    override = explicit or os.environ.get(env)
    if override:
        return override if os.path.isfile(override) else None
    for directory in OVMF_DIRS:
        for name in names:
            path = os.path.join(directory, name)
            if os.path.isfile(path):
                return path
    return None


class PPM:
    def __init__(self, width: int, height: int, pixels: bytes):
        self.width = width
        self.height = height
        self.pixels = pixels

    @classmethod
    def load(cls, path: str) -> "PPM | None":
        try:
            data = open(path, "rb").read()
        except FileNotFoundError:
            return None
        lines = data.split(b"\n", 3)
        if len(lines) < 4 or lines[0] != b"P6":
            return None
        try:
            w, h = (int(v) for v in lines[1].split())
        except ValueError:
            return None
        return cls(w, h, lines[3])

    def pixel(self, x: int, y: int) -> tuple[int, int, int]:
        i = (y * self.width + x) * 3
        p = self.pixels
        if i + 2 >= len(p):
            return (0, 0, 0)
        return (p[i], p[i + 1], p[i + 2])


def changed_pixels(a: PPM, b: PPM, x0: int, y0: int, x1: int, y1: int) -> int:
    """Count pixels that differ between two screenshots in a region."""
    n = 0
    x0 = max(0, x0)
    y0 = max(0, y0)
    x1 = min(min(a.width, b.width), x1)
    y1 = min(min(a.height, b.height), y1)
    pa, pb = a.pixels, b.pixels
    wa, wb = a.width, b.width
    for y in range(y0, y1):
        row_a = (y * wa + x0) * 3
        row_b = (y * wb + x0) * 3
        count = (x1 - x0) * 3
        # compare per-pixel to avoid counting identical bytes out of sync
        for i in range(0, count, 3):
            ia = row_a + i
            ib = row_b + i
            if ia + 2 >= len(pa) or ib + 2 >= len(pb):
                continue
            if pa[ia] != pb[ib] or pa[ia + 1] != pb[ib + 1] or pa[ia + 2] != pb[ib + 2]:
                n += 1
    return n


def nonbg_pixels(pic: PPM, x0: int, y0: int, x1: int, y1: int, bg: tuple[int, int, int]) -> int:
    """Count pixels different from a background color in a region."""
    n = 0
    x0 = max(0, x0)
    y0 = max(0, y0)
    x1 = min(pic.width, x1)
    y1 = min(pic.height, y1)
    p = pic.pixels
    w = pic.width
    br, bgc, bb = bg
    for y in range(y0, y1):
        row = (y * w + x0) * 3
        for i in range(0, (x1 - x0) * 3, 3):
            j = row + i
            if j + 2 >= len(p):
                continue
            if p[j] != br or p[j + 1] != bgc or p[j + 2] != bb:
                n += 1
    return n


class Machine:
    def __init__(self, stick: str, code: str, variables: str) -> None:
        self.stick = stick
        self.code = code
        self.variables = variables
        self.process: subprocess.Popen | None = None
        self.serial = None
        self.monitor = None
        self.transcript = b""
        self.work = tempfile.mkdtemp(prefix="term-gui-")
        self.serial_path = os.path.join(self.work, "serial.sock")
        self.monitor_path = os.path.join(self.work, "monitor.sock")

    def _connect(self, path: str, timeout: float = 30.0) -> socket.socket:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if os.path.exists(path):
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                try:
                    sock.connect(path)
                except OSError:
                    sock.close()
                else:
                    sock.settimeout(0.2)
                    return sock
            time.sleep(0.05)
        raise RuntimeError(f"no socket at {path}")

    def _read(self, sock: socket.socket, window: float) -> bytes:
        chunk = b""
        sock.settimeout(max(window, 0.01))
        try:
            part = sock.recv(4096)
            while part:
                chunk += part
                if len(chunk) > 65536:
                    break
                part = sock.recv(4096)
        except (socket.timeout, BlockingIOError):
            pass
        return chunk

    def _drain_monitor(self, window: float = 0.2) -> str:
        text = b""
        deadline = time.monotonic() + window
        while time.monotonic() < deadline:
            text += self._read(self.monitor, 0.05)
            if b"(qemu)" in text:
                break
        return text.decode("utf-8", errors="replace")

    def open(self, timeout: float) -> bool:
        variables = os.path.join(self.work, "vars.fd")
        shutil.copyfile(self.variables, variables)
        command = [
            "qemu-system-x86_64",
            "-drive", f"if=pflash,format=raw,readonly=on,file={self.code}",
            "-drive", f"if=pflash,format=raw,file={variables}",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=usbdisk,file={self.stick},format=raw",
            "-device", "usb-storage,drive=usbdisk,bus=xhci.0",
            "-m", "512",
            "-vga", "std",
            "-display", "none",
            "-no-reboot",
            "-serial", f"unix:{self.serial_path},server=on,wait=off",
            "-monitor", f"unix:{self.monitor_path},server=on,wait=off",
        ]
        self.process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
        )
        self.serial = self._connect(self.serial_path)
        self.monitor = self._connect(self.monitor_path)
        self._drain_monitor()
        return self.wait_serial(PROMPT, timeout)

    def read_serial(self) -> str:
        self.transcript += self._read(self.serial, 0.01)
        return self.transcript.decode("utf-8", errors="replace")

    def wait_serial(self, needle: str, timeout: float) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if needle in self.read_serial():
                return True
            time.sleep(0.05)
        return False

    def monitor_command(self, command: str, window: float = 2.0) -> str:
        self.monitor.sendall((command + "\n").encode("ascii"))
        text = b""
        deadline = time.monotonic() + window
        while time.monotonic() < deadline:
            text += self._read(self.monitor, 0.05)
            if b"(qemu)" in text:
                break
        return text.decode("utf-8", errors="replace")

    def screendump(self, path: str) -> bool:
        if os.path.exists(path):
            os.unlink(path)
        self.monitor_command(f'screendump "{path}"')
        deadline = time.monotonic() + 5.0
        size = -1
        while time.monotonic() < deadline:
            if os.path.exists(path):
                current = os.path.getsize(path)
                if current > 0 and current == size:
                    return True
                size = current
            time.sleep(0.05)
        return os.path.exists(path) and os.path.getsize(path) > 0

    def sendkey(self, key: str) -> None:
        self.monitor_command(f"sendkey {key}")
        time.sleep(0.05)

    def type_text(self, text: str) -> None:
        mapping = {
            " ": "spc",
            "/": "slash",
            "-": "minus",
            ".": "dot",
            "_": "shift-minus",
            ":": "shift-semicolon",
            "=": "equal",
        }
        for ch in text:
            if ch.isupper():
                self.sendkey("shift-" + ch.lower())
            elif ch.isdigit():
                self.sendkey(ch)
            else:
                self.sendkey(mapping.get(ch, ch))

    def run_line(self, line: str, timeout: float) -> bool:
        count = self.read_serial().count(PROMPT)
        self.serial.sendall((line + "\n").encode("ascii"))
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.read_serial().count(PROMPT) > count:
                return True
            time.sleep(0.05)
        return False

    def close(self) -> None:
        for sock in (self.serial, self.monitor):
            if sock is not None:
                try:
                    sock.close()
                except OSError:
                    pass
        if self.process is not None:
            self.process.terminate()
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        shutil.rmtree(self.work, ignore_errors=True)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stick", default=DEFAULT_STICK)
    ap.add_argument("--ovmf-code")
    ap.add_argument("--ovmf-vars")
    ap.add_argument("--artifacts", default=os.path.join(ROOT, "build-host", "term-gui-smoke"))
    ap.add_argument("--timeout", type=float, default=180.0)
    args = ap.parse_args()

    stick = os.path.abspath(args.stick)
    code = find_ovmf(OVMF_CODE, args.ovmf_code, "MICRO_OS_OVMF_CODE")
    variables = find_ovmf(OVMF_VARS, args.ovmf_vars, "MICRO_OS_OVMF_VARS")
    for name, path in (("stick image", stick), ("OVMF code", code), ("OVMF vars", variables)):
        if path is None or not os.path.isfile(path):
            print(f"SKIP: missing {name}", flush=True)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("SKIP: missing qemu-system-x86_64", flush=True)
        return 2

    artifacts = os.path.abspath(args.artifacts)
    os.makedirs(artifacts, exist_ok=True)

    m = Machine(stick, code, variables)
    checks: list[tuple[str, bool, str]] = []
    failures: list[str] = []

    def ok(name: str, cond: bool, detail: str = "") -> bool:
        checks.append((name, cond, detail))
        print(("OK" if cond else "FAIL") + f": {name}" + (f" ({detail})" if detail else ""), flush=True)
        if not cond:
            failures.append(name)
        return cond

    try:
        ok("boot to prompt", m.open(args.timeout))
        if not checks[-1][1]:
            m.screendump(os.path.join(artifacts, "00-boot-fail.ppm"))
            return 1

        # Start the desktop like the owner does.
        m.serial.sendall(b"exec /bin/wm\n")
        ok("desktop is up", m.wait_serial("wm: the desktop is up", timeout=60))
        time.sleep(2.0)
        m.screendump(os.path.join(artifacts, "01-desktop.ppm"))

        # Open terminal window.
        saw_term = False
        for _ in range(8):
            m.sendkey("alt-t")
            if m.wait_serial("wm: window term", timeout=15):
                saw_term = True
                break
        ok("term window opened", saw_term or "wm: window term" in m.read_serial())
        ok("term window up", m.wait_serial("term: the window of the terminal is up", timeout=60)
           or "term: the window of the terminal is up" in m.read_serial())
        time.sleep(3.0)
        m.screendump(os.path.join(artifacts, "02-term-open.ppm"))

        baseline = PPM.load(os.path.join(artifacts, "02-term-open.ppm"))
        if baseline is None:
            ok("baseline screendump", False, "no ppm")
            return 1

        # Terminal content area heuristic: generous central region.
        W, H = baseline.width, baseline.height
        rx0, ry0, rx1, ry1 = int(W * 0.05), int(H * 0.10), int(W * 0.98), int(H * 0.95)

        # Commands to type into the terminal. Each must produce visible text.
        # min_diff is the minimum number of changed pixels in the terminal
        # area AFTER pressing Enter (beyond the echo of the typed command).
        commands = [
            ("echo HELLO", 3.0, 120),
            ("id", 3.0, 120),
            ("whoami", 3.0, 80),
            ("df", 3.0, 120),
            ("wifi info", 4.0, 120),
            ("gpu", 3.0, 120),
            ("ls /bin", 3.0, 200),
            ("memtest 1", 8.0, 120),
        ]

        for idx, (cmd, wait_s, min_diff) in enumerate(commands, start=3):
            safe = cmd.replace(' ', '_').replace('/', '_')
            # Clear any leftover input, then type the command.
            m.sendkey("ctrl-u")
            time.sleep(0.2)
            m.type_text(cmd)
            time.sleep(0.8)
            before_shot = os.path.join(artifacts, f"{idx:02d}-{safe}-before.ppm")
            m.screendump(before_shot)
            before = PPM.load(before_shot)

            # Run the command.
            m.sendkey("ret")
            time.sleep(wait_s)

            after_shot = os.path.join(artifacts, f"{idx:02d}-{safe}-after.ppm")
            if not m.screendump(after_shot):
                ok(f"cmd:{cmd} screendump", False, "no screendump")
                continue
            after = PPM.load(after_shot)
            if before is None or after is None:
                ok(f"cmd:{cmd} ppm", False, "bad ppm")
                continue

            diff = changed_pixels(before, after, rx0, ry0, rx1, ry1)
            # The diff must include command output, not just the prompt line.
            # On the broken base the output went to the kernel console, so the
            # terminal only gained a new prompt (small diff).
            visible = diff > min_diff
            ok(f"cmd:{cmd} visible text", visible, f"changed_pixels={diff} min={min_diff}")

        # Save final full transcript for debugging.
        with open(os.path.join(artifacts, "serial.txt"), "wb") as f:
            f.write(m.transcript)

    finally:
        m.close()

    passed = sum(1 for _, c, _ in checks if c)
    total = len(checks)
    print(f"\nTERM_GUI: {passed} of {total} OK", flush=True)
    print(f"artifacts: {artifacts}", flush=True)
    if failures:
        print("FAILURES:", ", ".join(failures), flush=True)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
