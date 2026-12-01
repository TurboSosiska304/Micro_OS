#!/usr/bin/env python3
"""Micro OS — G6 frame parity gate: device frame byte-for-byte equals software.

The gate boots the x86-64 machine, runs `fbtest --parity` which presents the
same pattern through the device contract (k_fb_ops/present) and through a pure
software copy to memory, then compares the two results byte for byte.

Two patterns: a row gradient (catches pitch errors) and an 8x8 checkerboard
(catches RGB565 byte-order errors).

If the device path is unavailable (no Intel slot / no device present), the gate
reports an honest SKIP with reason, not PASS.

    tools/x86_fb_parity_smoke.py [--timeout SECONDS] [--image PATH] [--verbose]

Exit 0 on pass or honest skip, 1 on failure, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import re
import socket
import subprocess
import sys
import tempfile
import time

PROMPT = "microos> "
VBE_WIDTH = 1280
VBE_HEIGHT = 800

PARITY_SKIP_RE = re.compile(r"fbparity: SKIP (.+)")
PARITY_RESULT_RE = re.compile(r"fbparity: RESULT (PASS|FAIL)")
PARITY_DIFF_RE = re.compile(r"fbparity: (\S+) compared=(\d+) diffs=(\d+) (\S+)")
PARITY_TOTAL_RE = re.compile(r"fbparity: total compared=(\d+) diffs=(\d+)")
PARITY_FAIL_RE = re.compile(r"fbparity: FAIL (.+)")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86")


class Picture:
    """A binary PPM (P6) screendump."""

    def __init__(self, width: int, height: int, pixels: bytes) -> None:
        self.width = width
        self.height = height
        self.pixels = pixels

    def pixel(self, x: int, y: int) -> tuple[int, int, int]:
        i = (y * self.width + x) * 3
        p = self.pixels
        return (p[i], p[i + 1], p[i + 2])


def compare_ppm(a: Picture, b: Picture) -> tuple[int, int | None, int | None, tuple | None, tuple | None]:
    """Byte-for-byte PPM comparison. Returns (diffs, first_idx, first_row, got, want)."""
    if a.width != b.width or a.height != b.height:
        return -1, None, None, None, None
    total = a.width * a.height
    diffs = 0
    first_idx = None
    first_row = None
    got = None
    want = None
    pa = a.pixels
    pb = b.pixels
    for y in range(a.height):
        row_off = y * a.width * 3
        for x in range(a.width):
            i = row_off + x * 3
            pa_pix = (pa[i], pa[i + 1], pa[i + 2])
            pb_pix = (pb[i], pb[i + 1], pb[i + 2])
            if pa_pix != pb_pix:
                diffs += 1
                if first_idx is None:
                    first_idx = y * a.width + x
                    first_row = y
                    got = pa_pix
                    want = pb_pix
    return diffs, first_idx, first_row, got, want


class Machine:
    """QEMU with serial and monitor sockets."""

    def __init__(self, loader: str, kernel: str, workdir: str, image: str) -> None:
        for _ in range(40):
            probe = subprocess.run(
                ["pgrep", "-x", "qemu-system-x86"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )
            if probe.returncode != 0:
                break
            time.sleep(30)
        else:
            raise RuntimeError("QEMU host stayed busy for 20 minutes")

        self.serial_path = os.path.join(workdir, "serial.sock")
        self.monitor_path = os.path.join(workdir, "monitor.sock")
        self.transcript = b""

        command = [
            "qemu-system-x86_64",
            "-kernel", loader,
            "-initrd", kernel,
            "-m", "256",
            "-no-reboot",
            "-append", "shell=kshell",
            "-display", "none",
            "-vga", "std",
            "-serial", f"unix:{self.serial_path},server=on,wait=off",
            "-monitor", f"unix:{self.monitor_path},server=on,wait=off",
            "-drive", f"file={image},format=raw,if=ide,index=0,cache=writeback",
        ]
        self.process = subprocess.Popen(
            command,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        self.serial = self._connect(self.serial_path)
        self.monitor = self._connect(self.monitor_path)
        self._drain_monitor()

    @staticmethod
    def _connect(path: str, timeout: float = 30.0) -> socket.socket:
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
        raise RuntimeError(f"no socket at {path}: QEMU did not start")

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

    def run_line(self, line: str, timeout: float) -> bool:
        count = self.read_serial().count(PROMPT)
        self.serial.sendall((line + "\n").encode("ascii"))
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.read_serial().count(PROMPT) > count:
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

    def picture(self, directory: str, name: str) -> Picture | None:
        path = os.path.join(directory, name)
        if os.path.exists(path):
            os.unlink(path)
        self.monitor_command(f'screendump "{path}"')
        deadline = time.monotonic() + 5.0
        size = -1
        while time.monotonic() < deadline:
            if os.path.exists(path):
                current = os.path.getsize(path)
                if current > 0 and current == size:
                    break
                size = current
            time.sleep(0.05)
        try:
            with open(path, "rb") as f:
                data = f.read()
        except FileNotFoundError:
            return None
        lines = data.split(b"\n", 3)
        try:
            width, height = (int(v) for v in lines[1].split())
        except (IndexError, ValueError):
            return None
        return Picture(width, height, lines[3] if len(lines) > 3 else b"")

    def close(self) -> None:
        for sock in (self.serial, self.monitor):
            try:
                sock.close()
            except OSError:
                pass
        self.process.terminate()
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        if self.process.stdout is not None:
            self.process.stdout.close()


def run_parity_gate(loader: str, kernel: str, image: str, timeout: float, verbose: bool):
    checks: list[tuple[str, bool, str]] = []
    skip_reason: str | None = None

    with tempfile.TemporaryDirectory(prefix="mos-fbparity-") as workdir:
        machine = Machine(loader, kernel, workdir, image)
        try:
            ok = machine.wait_serial(PROMPT, timeout)
            checks.append(("shell prompt", ok, "" if ok else machine.read_serial()[-300:]))
            if not ok:
                return checks, None

            machine.serial.sendall(b"/bin/fbtest --parity\n")

            deadline = time.monotonic() + max(timeout, 60.0)
            parity_result = None
            skip_match = None
            while time.monotonic() < deadline:
                serial = machine.read_serial()
                m = PARITY_SKIP_RE.search(serial)
                if m:
                    skip_match = m.group(1).strip()
                r = PARITY_RESULT_RE.search(serial)
                if r:
                    parity_result = r.group(1)
                if (parity_result is not None or skip_match is not None) and PROMPT in serial:
                    break
                # Also break on skip even without prompt in some cases
                if skip_match is not None and ("RESULT" in serial or PROMPT in serial):
                    break
                time.sleep(0.05)

            serial = machine.read_serial()
            if verbose:
                print(serial, file=sys.stderr)

            if skip_match is not None:
                skip_reason = skip_match
                checks.append(("device present available", False, f"SKIP: {skip_reason}"))
                return checks, skip_reason

            if parity_result is None:
                # Try to detect skip in case prompt timing was odd
                m = PARITY_SKIP_RE.search(serial)
                if m:
                    skip_reason = m.group(1).strip()
                    checks.append(("device present available", False, f"SKIP: {skip_reason}"))
                    return checks, skip_reason
                checks.append(("fbparity reported result", False, serial[-400:]))
                return checks, None

            # Device path was available - collect parity checks
            diff_lines = PARITY_DIFF_RE.findall(serial)
            total_m = PARITY_TOTAL_RE.search(serial)
            fail_m = PARITY_FAIL_RE.search(serial)

            for name, compared, diffs, status in diff_lines:
                ok_line = status == "OK" and int(diffs) == 0
                detail = f"compared={compared} diffs={diffs}"
                checks.append((f"{name} parity", ok_line, detail))

            if total_m:
                total_compared = int(total_m.group(1))
                total_diffs = int(total_m.group(2))
                checks.append((
                    "byte-for-byte parity",
                    total_diffs == 0 and parity_result == "PASS",
                    f"compared={total_compared} diffs={total_diffs}",
                ))
                if total_diffs > 0 and fail_m:
                    checks.append(("first difference", False, fail_m.group(1).strip()))
            else:
                checks.append((
                    "byte-for-byte parity",
                    parity_result == "PASS",
                    "no total line",
                ))

            checks.append((
                "fbparity RESULT PASS",
                parity_result == "PASS",
                f"RESULT {parity_result}",
            ))

        finally:
            machine.close()

    return checks, skip_reason


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="x86-64 framebuffer device/software parity gate (G6)")
    parser.add_argument("--timeout", type=float, default=60.0)
    parser.add_argument("--image", default=os.path.join(BUILD, "programs.img"))
    parser.add_argument("--loader", default=os.path.join(BUILD, "loader32.elf"))
    parser.add_argument("--kernel", default=os.path.join(BUILD, "microos64.bin"))
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    for p in (args.loader, args.kernel, args.image):
        if not os.path.isfile(p):
            print(f"missing {p}", file=sys.stderr)
            return 2

    try:
        checks, skip_reason = run_parity_gate(args.loader, args.kernel, args.image, args.timeout, args.verbose)
    except FileNotFoundError:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2
    except RuntimeError as e:
        print(str(e), file=sys.stderr)
        return 2

    print("Micro OS — the x86-64 framebuffer parity gate (G6)")
    print("=" * 60)
    for name, ok, detail in checks:
        status = "SKIP" if (not ok and detail.startswith("SKIP:")) else (" ok " if ok else "FAIL")
        print(f"  {status:4s}  {name}")
        if detail and (not ok or args.verbose or "compared=" in detail):
            print(f"          {detail}")
    print("=" * 60)

    if skip_reason is not None:
        print(f"SKIP: {skip_reason}")
        print("RESULT: SKIP")
        return 0

    failed = [c for c in checks if not c[1]]
    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s) did not pass")
        return 1
    print(f"OK: {len(checks)} check(s) passed")
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
