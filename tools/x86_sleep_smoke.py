#!/usr/bin/env python3
"""Micro OS — the S3 wake gate of the x86-64 port.

QEMU suspends a guest when it writes SLP_TYP=S3 to PM1a_CNT and wakes it on
the QMP command `system_wakeup`. This gate proves the machine comes back:

  1. boot, write a file, `suspend 5`;
  2. QMP `query-status` becomes `suspended` (with a timeout and an honest
     FAIL, never a hang);
  3. `system_wakeup`, then `query-status` becomes `running`;
  4. the shell answers (`echo after-wake`), the file written before sleep
     is intact, and the machine clock did not go backwards.

The kernel prints S3 resume lines on the way back; the report includes them.

    python3 tools/x86_sleep_smoke.py [--image PATH] [--disk BUS]
                                     [--timeout SECONDS] [--verbose]
"""

from __future__ import annotations

import argparse
import json
import os
import select
import shutil
import socket
import subprocess
import sys
import time

from qemu_session import DISKS, drive_args, machine_args

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86")
BASE_IMAGE = os.path.join(BUILD, "programs.img")
DEFAULT_IMAGE = os.path.join(BUILD, "sleep-smoke.img")

PROMPT = b"microos> "
MESSAGE = "before the sleep"
FILE = "/tmp/before-sleep.txt"


class MachineGone(RuntimeError):
    """QEMU ended while the test was waiting for something else."""


class QMP:
    """A tiny QMP client over a unix socket."""

    def __init__(self, path: str) -> None:
        self.path = path
        self.sock: socket.socket | None = None
        self.buf = b""

    def connect(self, timeout: float = 10.0) -> None:
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            try:
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                sock.connect(self.path)
                sock.setblocking(False)
                self.sock = sock
                self._read_greeting(deadline)
                self.command("qmp_capabilities")
                return
            except Exception as exc:
                last = exc
                try:
                    if self.sock is not None:
                        self.sock.close()
                except Exception:
                    pass
                self.sock = None
                time.sleep(0.1)
        raise TimeoutError(f"QMP did not answer at {self.path}: {last}")

    def close(self) -> None:
        if self.sock is not None:
            try:
                self.sock.close()
            finally:
                self.sock = None

    def _recv(self, deadline: float) -> dict | None:
        if self.sock is None:
            return None
        while b"\n" in self.buf:
            line, self.buf = self.buf.split(b"\n", 1)
            line = line.strip()
            if not line:
                continue
            try:
                obj = json.loads(line.decode("utf-8", errors="replace"))
            except Exception:
                continue
            return obj
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return None
        ready, _, _ = select.select([self.sock.fileno()], [], [], min(remaining, 0.2))
        if not ready:
            return None
        try:
            chunk = os.read(self.sock.fileno(), 4096)
        except BlockingIOError:
            return None
        except OSError:
            return None
        if not chunk:
            return None
        self.buf += chunk
        return self._recv(deadline)

    def _read_greeting(self, deadline: float) -> None:
        while time.monotonic() < deadline:
            obj = self._recv(deadline)
            if obj is None:
                continue
            if "QMP" in obj:
                return
            # Some QEMU builds send events before greeting; keep going.
        raise TimeoutError("QMP greeting did not arrive")

    def command(self, execute: str, arguments: dict | None = None) -> dict:
        if self.sock is None:
            raise RuntimeError("QMP is not connected")
        payload = {"execute": execute}
        if arguments:
            payload["arguments"] = arguments
        data = (json.dumps(payload) + "\n").encode("utf-8")
        self.sock.sendall(data)
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            obj = self._recv(deadline)
            if obj is None:
                continue
            if "return" in obj or "error" in obj:
                return obj
            # event, ignore
        raise TimeoutError(f"QMP command {execute} timed out")

    def query_status(self) -> str:
        obj = self.command("query-status")
        if "error" in obj:
            raise RuntimeError(f"QMP query-status error: {obj['error']}")
        return str(obj.get("return", {}).get("status", ""))

    def system_wakeup(self) -> dict:
        return self.command("system_wakeup")


class Machine:
    """One QEMU process with a serial console and a QMP socket."""

    def __init__(self, image: str, disk: str, timeout: float, verbose: bool) -> None:
        self.image = image
        self.disk = disk
        self.timeout = timeout
        self.verbose = verbose
        self.buffer = b""
        self.process: subprocess.Popen | None = None
        self.qmp_path = image + ".qmp"
        self.qmp = QMP(self.qmp_path)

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
            "-qmp",
            f"unix:{self.qmp_path},server,nowait",
            "-append",
            "shell=kshell",
            *machine_args(self.disk),
            *drive_args(self.image, self.disk),
        ]

    def open(self) -> str:
        try:
            os.unlink(self.qmp_path)
        except FileNotFoundError:
            pass
        self.process = subprocess.Popen(
            self.command(),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        self.buffer = b""
        self.qmp.connect(timeout=15.0)
        return self.wait_prompt(self.timeout)

    def _read(self, timeout: float) -> None:
        process = self.process
        if process is None or process.stdout is None:
            raise MachineGone("the machine is not running")
        ready, _, _ = select.select([process.stdout.fileno()], [], [], timeout)
        if not ready:
            return
        chunk = os.read(process.stdout.fileno(), 4096)
        if not chunk:
            raise MachineGone("QEMU ended")
        self.buffer += chunk
        if self.verbose:
            sys.stdout.write(chunk.decode("utf-8", errors="replace"))
            sys.stdout.flush()

    def wait_prompt(self, timeout: float) -> str:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            index = self.buffer.find(PROMPT)
            if index >= 0:
                block = self.buffer[:index]
                self.buffer = self.buffer[index + len(PROMPT) :]
                return block.decode("utf-8", errors="replace")
            self._read(0.1)
        raise TimeoutError(f"the shell answered nothing in {timeout:.0f} s")

    def run(self, command: str, timeout: float | None = None) -> str:
        process = self.process
        if process is None or process.stdin is None:
            raise MachineGone("the machine is not running")
        process.stdin.write((command + "\n").encode("ascii"))
        process.stdin.flush()
        return self.wait_prompt(timeout or self.timeout)

    def send(self, command: str) -> None:
        process = self.process
        if process is None or process.stdin is None:
            raise MachineGone("the machine is not running")
        process.stdin.write((command + "\n").encode("ascii"))
        process.stdin.flush()

    def transcript(self) -> str:
        return self.buffer.decode("utf-8", errors="replace")

    def close(self) -> None:
        self.qmp.close()
        process = self.process
        if process is None:
            return
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        if process.stdout is not None:
            process.stdout.close()
        if process.stdin is not None:
            process.stdin.close()
        self.process = None
        try:
            os.unlink(self.qmp_path)
        except FileNotFoundError:
            pass


def make_image(path: str) -> None:
    if not os.path.isfile(BASE_IMAGE):
        raise FileNotFoundError(f"missing {BASE_IMAGE}: run make x86-disk")
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    shutil.copyfile(BASE_IMAGE, path)


def uptime_seconds(text: str) -> float | None:
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split()
        # "up 0 s, 341 ticks" or "0.12 0.00"
        for i, part in enumerate(parts):
            token = part.rstrip(",s")
            try:
                value = float(token)
            except Exception:
                continue
            if part == "up" or token == "up":
                continue
            # Prefer the number right after "up".
            if i > 0 and parts[i - 1] == "up":
                return value
        # Fallback: first float in the line.
        for part in parts:
            try:
                return float(part.rstrip(",s"))
            except Exception:
                continue
    return None


def rtc_reads(text: str) -> list[int]:
    values: list[int] = []
    for line in text.splitlines():
        if "RTC read" not in line or "since the epoch" not in line:
            continue
        for part in line.replace(",", " ").split():
            try:
                value = int(part)
            except Exception:
                continue
            if value > 1_000_000_000:
                values.append(value)
                break
    return values


def run(args) -> list:
    checks: list = []

    def expect(name: str, ok: bool, detail: str = "") -> None:
        checks.append((name, bool(ok), detail))

    make_image(args.image)

    machine = Machine(args.image, args.disk, args.timeout, args.verbose)
    try:
        banner = machine.open()
        expect("the machine reaches the shell", len(banner) > 0)

        block = machine.run(f"echo {MESSAGE} > {FILE}")
        expect("the file before sleep is written", "No such file" not in block and "error" not in block.lower(), block[:200])

        block = machine.run(f"cat {FILE}")
        expect("the file before sleep reads back", MESSAGE in block, block[:200])

        block = machine.run("cat /proc/uptime")
        up_before = uptime_seconds(block)
        expect("uptime before sleep is readable", up_before is not None, block[:200])

        # Ask the shell to suspend. The suspend program prints, then the
        # kernel enters S3 and QEMU suspends the VM. We must not wait for a
        # prompt here - it comes after wake.
        machine.send("suspend 5")

        suspended = False
        deadline = time.monotonic() + 30.0
        last_status = ""
        while time.monotonic() < deadline:
            try:
                machine._read(0.1)
            except MachineGone:
                break
            try:
                last_status = machine.qmp.query_status()
            except Exception:
                last_status = last_status
            if last_status == "suspended":
                suspended = True
                break
        expect("QMP reports suspended after suspend 5", suspended,
               f"last QMP status: {last_status!r}")

        if not suspended:
            # Give a bit more transcript for diagnosis.
            try:
                machine._read(1.0)
            except Exception:
                pass
            expect("the machine woke up (skipped, never suspended)", False,
                   machine.transcript()[-800:])
            return checks

        wake_obj = machine.qmp.system_wakeup()
        expect("system_wakeup is accepted", "error" not in wake_obj,
               json.dumps(wake_obj, ensure_ascii=False)[:200])

        running = False
        deadline = time.monotonic() + 30.0
        last_status = ""
        while time.monotonic() < deadline:
            try:
                last_status = machine.qmp.query_status()
            except Exception:
                pass
            if last_status == "running":
                running = True
                break
            time.sleep(0.1)
        expect("QMP reports running after system_wakeup", running,
               f"last QMP status: {last_status!r}")

        try:
            wake_block = machine.wait_prompt(timeout=60.0)
        except Exception as exc:
            expect("the shell answers after wake", False, f"{exc}; tail={machine.transcript()[-800:]}")
            return checks

        all_text = wake_block + "\n" + machine.transcript()
        s3_lines = [ln for ln in all_text.splitlines() if "S3" in ln]
        expect("the kernel printed S3 resume lines", len(s3_lines) > 0,
               "no S3 line in transcript")

        expect("the suspend command reported awake", "suspend: awake" in wake_block or "awake" in wake_block,
               wake_block[:400])

        block = machine.run("echo after-wake", timeout=30.0)
        expect("the shell responds after wake", "after-wake" in block, block[:200])

        block = machine.run(f"cat {FILE}", timeout=30.0)
        expect("the file written before sleep is intact", MESSAGE in block, block[:200])

        block = machine.run("cat /proc/uptime", timeout=30.0)
        up_after = uptime_seconds(block)
        expect("uptime after wake is readable", up_after is not None, block[:200])
        if up_before is not None and up_after is not None:
            expect("uptime did not go backwards across S3", up_after + 1.0 >= up_before,
                   f"before={up_before} after={up_after}")

        # The RTC reseed should not move wall clock backwards in a silly way.
        block = machine.run("date", timeout=30.0)
        expect("date answers after wake", len(block.strip()) > 0, block[:200])

        rtcs = rtc_reads(banner + "\n" + all_text)
        expect("the RTC was read after wake", len(rtcs) >= 2,
               f"RTC reads: {rtcs}")
        if len(rtcs) >= 2:
            expect("the RTC did not go backwards across S3", rtcs[-1] >= rtcs[0],
                   f"before={rtcs[0]} after={rtcs[-1]}")

        if args.verbose or True:
            print("--- S3 lines ---")
            for ln in s3_lines[-30:]:
                print(ln)
            print("--- end S3 lines ---")

    finally:
        machine.close()

    return checks


def report(checks: list) -> int:
    failed = [item for item in checks if not item[1]]

    print("Micro OS — the S3 wake gate of the x86-64 port")
    print("=" * 60)
    for name, ok, detail in checks:
        print(f"  {' ok ' if ok else 'FAIL'}  {name}")
        if detail and not ok:
            print(f"          {detail}")

    print("=" * 60)

    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s)")
        print("RESULT: FAIL")
        return 1

    print(f"OK: {len(checks)} check(s) passed")
    print("RESULT: PASS")
    return 0


def main(argv: list) -> int:
    parser = argparse.ArgumentParser(description="the S3 wake gate of the x86-64 port")
    parser.add_argument("--image", default=DEFAULT_IMAGE, help="the image of the disk")
    parser.add_argument("--timeout", type=float, default=60.0, help="seconds a boot gets")
    parser.add_argument("--disk", choices=DISKS, default="ide", help="the bus of the disk")
    parser.add_argument("--keep", action="store_true", help="keep the image after the run")
    parser.add_argument("--verbose", action="store_true", help="print the console as it comes")
    args = parser.parse_args(argv)

    if not os.path.isfile(os.path.join(BUILD, "loader32.elf")):
        print(f"missing {BUILD}/loader32.elf: run make x86-build", file=sys.stderr)
        return 2

    try:
        checks = run(args)
    finally:
        if not args.keep and os.path.exists(args.image):
            os.remove(args.image)

    return report(checks)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
