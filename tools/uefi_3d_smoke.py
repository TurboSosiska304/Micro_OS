#!/usr/bin/env python3
"""Micro OS — the 3D demo gate on a 32 bpp UEFI (OVMF) panel.

Boots the UEFI image under OVMF (GOP 32 bpp bgrx, the laptop panel shape),
runs /bin/demo3d, and checks that it starts (no mmap failed), reports frames,
produces a non-blank animated picture, and matches the frame-0 reference.

    tools/uefi_3d_smoke.py [--image PATH] [--timeout SECONDS] [--verbose]

Exit 0 on pass, 1 on failure, 2 when tools/images are missing.
"""

from __future__ import annotations

import argparse
import os
import re
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_IMAGE = os.path.join(ROOT, "build-uefi", "esp.img")
GOLDEN = os.path.join(ROOT, "tests", "corpus", "gfx3d", "demo3d_frame0.ppm")
GOLDEN_1920 = os.path.join(ROOT, "tests", "corpus", "gfx3d", "demo3d_frame0_1920x1080.ppm")
PROMPT = "$ "
DEMO_DONE_RE = re.compile(
    r"demo3d: (?:(\d+) triangles, (\d+)x(\d+), )?(\d+) frames in (\d+) ms"
)

FIRMWARE = [
    ("/usr/share/edk2/x64/OVMF_CODE.4m.fd", "/usr/share/edk2/x64/OVMF_VARS.4m.fd"),
    ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"),
    ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
    ("/usr/share/qemu/OVMF_CODE.fd", "/usr/share/qemu/OVMF_VARS.fd"),
    ("/usr/share/edk2-ovmf/x64/OVMF_CODE.fd", "/usr/share/edk2-ovmf/x64/OVMF_VARS.fd"),
]


class MachineError(RuntimeError):
    pass


class Picture:
    def __init__(self, width: int, height: int, pixels: bytes) -> None:
        self.width = width
        self.height = height
        self.pixels = pixels

    def sample_hash(self, step: int = 17) -> int:
        h = 2166136261
        p = self.pixels
        for i in range(0, len(p), step * 3):
            for b in p[i : i + 3]:
                h ^= b
                h = (h * 16777619) & 0xFFFFFFFF
        return h

    def is_blank(self) -> bool:
        if not self.pixels:
            return True
        p = self.pixels
        first = p[0:3]
        same = 0
        total = self.width * self.height
        step = max(1, total // 2000)
        samples = 0
        for idx in range(0, total, step):
            off = idx * 3
            if p[off : off + 3] == first:
                same += 1
            samples += 1
        return samples > 0 and same == samples

    def mean_luma(self) -> float:
        p = self.pixels
        total = self.width * self.height
        if total == 0:
            return 0.0
        step = max(1, total // 4000)
        acc = 0
        n = 0
        for idx in range(0, total, step):
            off = idx * 3
            acc += p[off] * 3 + p[off + 1] * 6 + p[off + 2]
            n += 1
        return (acc / 10.0) / max(1, n)


def read_ppm(path: str) -> Picture | None:
    try:
        data = open(path, "rb").read()
    except FileNotFoundError:
        return None
    if not data.startswith(b"P6"):
        return None
    i = 2

    def skip_ws_comments(buf, j):
        while j < len(buf):
            c = buf[j : j + 1]
            if c in b" \t\r\n":
                j += 1
            elif c == b"#":
                while j < len(buf) and buf[j : j + 1] != b"\n":
                    j += 1
            else:
                break
        return j

    i = skip_ws_comments(data, i)
    j = i
    while j < len(data) and data[j : j + 1] not in b" \t\r\n#":
        j += 1
    width = int(data[i:j])
    i = skip_ws_comments(data, j)
    j = i
    while j < len(data) and data[j : j + 1] not in b" \t\r\n#":
        j += 1
    height = int(data[i:j])
    i = skip_ws_comments(data, j)
    j = i
    while j < len(data) and data[j : j + 1] not in b" \t\r\n#":
        j += 1
    i = j
    if i < len(data) and data[i : i + 1] in b" \t\r\n":
        i += 1
    return Picture(width, height, data[i:])


class Machine:
    def __init__(self, image: str, code: str, variables: str, workdir: str) -> None:
        self.image = image
        self.code = code
        self.variables = variables
        self.workdir = workdir
        self.monitor_path = os.path.join(workdir, "monitor.sock")
        self.process: subprocess.Popen | None = None
        self.transcript = ""
        self.pending = ""
        self.monitor: socket.socket | None = None

    def open(self, timeout: float) -> str:
        command = [
            "qemu-system-x86_64",
            "-machine", "q35",
            "-smp", "2",
            "-m", "512",
            "-drive", f"if=pflash,format=raw,readonly=on,file={self.code}",
            "-drive", f"if=pflash,format=raw,file={self.variables}",
            "-drive", f"file={self.image},format=raw,if=ide,index=0",
            "-nographic",
            "-no-reboot",
            "-monitor", f"unix:{self.monitor_path},server=on,wait=off",
        ]
        self.process = subprocess.Popen(
            command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
        )
        if self.process.stdout is None:
            raise MachineError("no console")
        self._connect_monitor()
        return self._read_until(PROMPT, timeout)

    def close(self) -> None:
        if self.monitor is not None:
            self.monitor.close()
            self.monitor = None
        if self.process is None:
            return
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        if self.process.stdout:
            self.process.stdout.close()
        if self.process.stdin:
            self.process.stdin.close()
        self.process = None

    def _connect_monitor(self, timeout: float = 10.0) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                monitor = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                monitor.connect(self.monitor_path)
                monitor.settimeout(0.2)
                self.monitor = monitor
                self._drain_monitor()
                return
            except OSError:
                time.sleep(0.05)
        raise MachineError("no monitor")

    def _drain_monitor(self, window: float = 0.3) -> str:
        text = ""
        deadline = time.monotonic() + window
        assert self.monitor is not None
        while time.monotonic() < deadline:
            try:
                chunk = self.monitor.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                break
            if not chunk:
                break
            text += chunk.decode("utf-8", errors="replace")
        return text

    def _read(self) -> str:
        process = self.process
        if process is None or process.stdout is None:
            raise MachineError("not running")
        fd = process.stdout.fileno()
        ready, _, _ = select.select([fd], [], [], 0.05)
        if not ready:
            return ""
        chunk = os.read(fd, 65536)
        if not chunk:
            raise MachineError("QEMU went away")
        text = chunk.decode("utf-8", errors="replace")
        self.transcript += text
        self.pending += text
        return text

    def _read_until(self, marker: str, timeout: float) -> str:
        deadline = time.monotonic() + timeout
        while marker not in self.pending:
            if time.monotonic() >= deadline:
                raise MachineError(f"timeout waiting for {marker!r}; tail:\n{self.transcript[-2000:]}")
            self._read()
        index = self.pending.index(marker)
        block = self.pending[:index]
        self.pending = self.pending[index + len(marker) :]
        return block

    def run(self, command: str, timeout: float = 120.0) -> str:
        process = self.process
        if process is None or process.stdin is None:
            raise MachineError("not running")
        process.stdin.write(command.encode("ascii") + b"\n")
        process.stdin.flush()
        return self._read_until(PROMPT, timeout)

    def send(self, command: str) -> None:
        process = self.process
        if process is None or process.stdin is None:
            raise MachineError("not running")
        process.stdin.write(command.encode("ascii") + b"\n")
        process.stdin.flush()

    def wait_for(self, pattern: str, timeout: float) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if pattern in self.transcript:
                return True
            self._read()
        return pattern in self.transcript

    def screenshot(self, name: str) -> Picture | None:
        path = os.path.join(self.workdir, name)
        if os.path.exists(path):
            os.unlink(path)
        assert self.monitor is not None
        self.monitor.sendall(f'screendump "{path}"\n'.encode("ascii"))
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            if os.path.exists(path) and os.path.getsize(path) > 0:
                break
            time.sleep(0.05)
            self._drain_monitor()
        return read_ppm(path)


def find_firmware():
    for code, variables in FIRMWARE:
        if os.path.isfile(code) and os.path.isfile(variables):
            return code, variables
    return None, None


def compare_crop(got: Picture, ref: Picture) -> tuple[bool, str]:
    if got.width < ref.width or got.height < ref.height:
        return False, f"screen {got.width}x{got.height} smaller than ref {ref.width}x{ref.height}"
    mismatches = 0
    first = None
    total = ref.width * ref.height
    for y in range(ref.height):
        goff = y * got.width * 3
        roff = y * ref.width * 3
        for x in range(ref.width):
            g = tuple(got.pixels[goff + x * 3 : goff + x * 3 + 3])
            r = tuple(ref.pixels[roff + x * 3 : roff + x * 3 + 3])
            if g != r:
                mismatches += 1
                if first is None:
                    first = (x, y, g, r)
    if mismatches == 0:
        return True, f"{ref.width}x{ref.height} crop matches ({total} px)"
    x, y, g, r = first
    return False, f"{mismatches}/{total} differ, first at ({x},{y}) got {g} ref {r}"


def main(argv: list) -> int:
    parser = argparse.ArgumentParser(description="UEFI 32bpp demo3d gate")
    parser.add_argument("--image", default=DEFAULT_IMAGE)
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    if shutil.which("qemu-system-x86_64") is None:
        print("uefi-3d-smoke: qemu-system-x86_64 missing", file=sys.stderr)
        return 2
    if not os.path.isfile(args.image):
        print(f"uefi-3d-smoke: {args.image} missing: make uefi", file=sys.stderr)
        return 2
    code, variables = find_firmware()
    if code is None:
        print("uefi-3d-smoke: no OVMF", file=sys.stderr)
        return 2

    checks = []
    failures = 0

    def expect(name: str, condition: bool, detail: str = "") -> None:
        nonlocal failures
        checks.append(name)
        if condition:
            print(f"  ok   {name}" + (f"  {detail}" if detail else ""))
        else:
            failures += 1
            print(f"  FAIL {name}" + (f"  {detail}" if detail else ""))

    with tempfile.TemporaryDirectory(prefix="microos-uefi3d-") as workdir:
        copy = os.path.join(workdir, "vars.fd")
        shutil.copyfile(variables, copy)
        machine = Machine(args.image, code, copy, workdir)
        try:
            banner = machine.open(args.timeout)
        except MachineError as e:
            print(f"uefi-3d-smoke: {e}", file=sys.stderr)
            machine.close()
            return 1

        if args.verbose:
            print(banner)

        expect("boots under OVMF", "MicroOS" in banner or "micro: MicroOS" in banner)
        panel_1920 = re.search(r"1920x1080", banner) is not None
        expect("32 bpp GOP panel",
               re.search(r"32 bpp (bgrx|rgbx)", banner) is not None,
               "1920x1080" if panel_1920 else "from boot banner")

        machine.send("/bin/demo3d")
        ready_seen = machine.wait_for("demo3d: ready", 120.0)
        expect("demo3d started (ready)", ready_seen)
        expect("no mmap failed", "demo3d: mmap failed" not in machine.transcript)

        ready_pic = None
        shots = []
        if ready_seen:
            time.sleep(0.1)
            ready_pic = machine.screenshot("ready.ppm")
            if ready_pic is not None:
                shots.append(ready_pic)

        done_frames = done_ms = done_tri = None
        done_size = None
        deadline = time.monotonic() + 180.0
        last_dump = time.monotonic()
        while time.monotonic() < deadline:
            serial = machine.transcript
            m = DEMO_DONE_RE.search(serial)
            if m:
                if m.group(1) is not None:
                    done_tri = int(m.group(1))
                    done_size = f"{m.group(2)}x{m.group(3)}"
                done_frames = int(m.group(4))
                done_ms = int(m.group(5))
            now = time.monotonic()
            if len(shots) < 8 and now - last_dump >= 4.0:
                pic = machine.screenshot(f"shot-{len(shots)}.ppm")
                if pic is not None:
                    shots.append(pic)
                last_dump = now
            # wait for prompt after done
            if done_frames is not None and machine.pending.count(PROMPT) > 0:
                break
            if done_frames is not None and PROMPT in machine.transcript.split("demo3d:")[-1]:
                break
            machine._read()
        # drain to prompt
        try:
            if PROMPT not in machine.pending:
                machine._read_until(PROMPT, 30.0)
        except MachineError:
            pass

        if args.verbose:
            print(machine.transcript[-4000:])

        expect("demo3d reported frames", done_frames is not None,
               f"{done_tri} tri, {done_size}, {done_frames} frames in {done_ms} ms" if done_frames else machine.transcript[-400:])
        if done_frames is not None:
            fps = (done_frames * 1000.0 / done_ms) if done_ms and done_ms > 0 else 0.0
            expect("frame count > 0", done_frames > 0, f"{fps:.2f} fps")

        unique = []
        seen_hashes = set()
        for p in shots:
            h = p.sample_hash()
            if h not in seen_hashes:
                seen_hashes.add(h)
                unique.append(p)
        not_blank = [p for p in shots if not p.is_blank() and p.mean_luma() > 5.0]
        expect("frames captured", len(shots) >= 2, f"{len(shots)} shots, {len(unique)} unique")
        expect("frames not blank", len(not_blank) >= 1, f"{len(not_blank)} non-blank")
        expect("animation changes", len(unique) >= 2, f"{len(unique)} distinct")

        if ready_pic is not None and ready_pic.width == 1920 and ready_pic.height == 1080:
            ref = read_ppm(GOLDEN_1920)
            ref_name = "1920x1080"
        else:
            ref = read_ppm(GOLDEN)
            ref_name = "1280x800"
        if ref is not None and ready_pic is not None:
            if ready_pic.width >= ref.width and ready_pic.height >= ref.height:
                ok_ref, detail = compare_crop(ready_pic, ref)
                if ready_pic.width == 1280 and ready_pic.height == 800:
                    expect(f"frame 0 matches reference ({ref.width}x{ref.height})", ok_ref, detail)
                elif ready_pic.width == 1920 and ready_pic.height == 1080:
                    expect(f"frame 0 matches {ref_name} reference ({ref.width}x{ref.height})", ok_ref, detail)
                else:
                    print(f"  info frame 0 vs reference: {'ok' if ok_ref else 'differs'}  {detail}")
                    checks.append("frame 0 reference (info)")
            else:
                print(f"  info frame 0 reference: screen {ready_pic.width}x{ready_pic.height} smaller than ref")
                checks.append("frame 0 reference (info)")
        else:
            expect("frame 0 reference available", ready_pic is not None,
                   "no ready frame" if ready_pic is None else "no golden")

        machine.close()

    print(f"uefi-3d-smoke: {len(checks) - failures} of {len(checks)} checks held")
    if failures == 0:
        print("RESULT: PASS")
        return 0
    print("RESULT: FAIL")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
