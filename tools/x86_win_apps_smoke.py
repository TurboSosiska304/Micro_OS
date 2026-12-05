#!/usr/bin/env python3
"""Micro OS — x86 win-apps gate: photo and demo3d run as DE windows.

Boots the desktop, runs /bin/photo and /bin/demo3d from a terminal window,
and checks that the picture stays inside its window while the desktop around
it (panel, desk) remains intact. The gate fails on the old fullscreen
(FBIO_TAKE) behaviour where the console overwrites the picture.

    tools/x86_win_apps_smoke.py --build DIR --mkfs PATH --ports DIR

Exit 0 on pass, 1 on failure, 2 when a tool/image is missing.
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

from x86_image import build_image

PROMPT = "microos> "
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_BUILD = os.path.join(ROOT, "build-x86")
DEFAULT_MKFS = os.path.join(ROOT, "build-host", "tools", "microos_mkfs")


class Picture:
    def __init__(self, width: int, height: int, pixels: bytes) -> None:
        self.width = width
        self.height = height
        self.pixels = pixels

    def pixel(self, x: int, y: int) -> tuple[int, int, int]:
        i = (y * self.width + x) * 3
        p = self.pixels
        if i + 2 >= len(p):
            return (0, 0, 0)
        return (p[i], p[i + 1], p[i + 2])

    def avg(self, x0: int, y0: int, x1: int, y1: int) -> tuple[float, float, float]:
        r = g = b = n = 0
        x0 = max(0, x0)
        y0 = max(0, y0)
        x1 = min(self.width, x1)
        y1 = min(self.height, y1)
        for y in range(y0, y1):
            for x in range(x0, x1):
                pr, pg, pb = self.pixel(x, y)
                r += pr
                g += pg
                b += pb
                n += 1
        if n == 0:
            return (0.0, 0.0, 0.0)
        return (r / n, g / n, b / n)


class Machine:
    def __init__(self, loader: str, kernel: str, image: str) -> None:
        self.workdir = tempfile.mkdtemp(prefix="microos-winapps-")
        self.serial_path = os.path.join(self.workdir, "serial.sock")
        self.monitor_path = os.path.join(self.workdir, "monitor.sock")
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
            command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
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

    def type_line(self, line: str) -> None:
        self.serial.sendall((line + "\n").encode("ascii"))

    def monitor_command(self, command: str, window: float = 2.0) -> str:
        self.monitor.sendall((command + "\n").encode("ascii"))
        text = b""
        deadline = time.monotonic() + window
        while time.monotonic() < deadline:
            text += self._read(self.monitor, 0.05)
            if b"(qemu)" in text:
                break
        return text.decode("utf-8", errors="replace")

    def sendkey(self, key: str) -> None:
        self.monitor_command(f"sendkey {key}")

    def type_text(self, text: str) -> None:
        mapping = {
            " ": "spc",
            "/": "slash",
            "-": "minus",
            ".": "dot",
            "_": "shift-minus",
            ":": "shift-semicolon",
        }
        for ch in text:
            key = mapping.get(ch, ch)
            self.sendkey(key)
            time.sleep(0.03)

    def picture(self, name: str = "screen.ppm") -> Picture | None:
        path = os.path.join(self.workdir, name)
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
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        for sock in (self.serial, self.monitor):
            try:
                sock.close()
            except Exception:
                pass


def make_test_jpeg(path: str, width: int, height: int) -> list[tuple[tuple[int, int, int, int], tuple[int, int, int]]]:
    ppm = os.path.join(os.path.dirname(path), "photo.ppm")
    colors = {
        "tl": (220, 40, 40),
        "tr": (40, 200, 40),
        "bl": (40, 60, 220),
        "br": (230, 230, 230),
    }
    with open(ppm, "wb") as f:
        f.write(f"P6\n{width} {height}\n255\n".encode("ascii"))
        row = bytearray(width * 3)
        for y in range(height):
            for x in range(width):
                if y < height // 2:
                    c = colors["tl"] if x < width // 2 else colors["tr"]
                else:
                    c = colors["bl"] if x < width // 2 else colors["br"]
                i = x * 3
                row[i : i + 3] = bytes(c)
            f.write(row)
    subprocess.run(["cjpeg", "-quality", "95", "-outfile", path, ppm], check=True)
    os.unlink(ppm)
    m = 60
    mx = width // 2
    my = height // 2
    return [
        ((m, m, mx - m, my - m), colors["tl"]),
        ((mx + m, m, width - m, my - m), colors["tr"]),
        ((m, my + m, mx - m, height - m), colors["bl"]),
        ((mx + m, my + m, width - m, height - m), colors["br"]),
    ]


def differ_region(a: Picture, b: Picture, x: int, y: int, w: int, h: int) -> int:
    diff = 0
    for yy in range(max(0, y), min(a.height, b.height, y + h)):
        for xx in range(max(0, x), min(a.width, b.width, x + w)):
            if a.pixel(xx, yy) != b.pixel(xx, yy):
                diff += 1
    return diff


def main() -> int:
    parser = argparse.ArgumentParser(description="Micro OS x86 win-apps smoke")
    parser.add_argument("--build", default=DEFAULT_BUILD)
    parser.add_argument("--mkfs", default=DEFAULT_MKFS)
    parser.add_argument("--ports", default=os.path.join(ROOT, "build-ports", "programs"))
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    ports = os.path.abspath(args.ports)
    loader = os.path.join(build, "loader32.elf")
    kernel = os.path.join(build, "microos64.bin")
    for path in (loader, kernel, mkfs):
        if not os.path.exists(path):
            print(f"missing: {path}", file=sys.stderr)
            return 2

    workdir = tempfile.mkdtemp(prefix="microos-winapps-smoke-")
    image = os.path.join(workdir, "winapps.img")
    jpeg_path = os.path.join(workdir, "photo.jpg")
    screen_w, screen_h = 1280, 800
    samples = make_test_jpeg(jpeg_path, screen_w, screen_h)

    rc = build_image(
        image, build, mkfs, 16, fs="mfs", data_mb=0,
        extra=["--file", f"/etc/photo.jpg={jpeg_path}"],
        ports=ports if os.path.isdir(ports) else None,
    )
    if rc != 0:
        print("image build failed", file=sys.stderr)
        return 2

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, condition: bool, detail: str = "") -> None:
        checks.append((name, bool(condition), detail))
        status = "ok" if condition else "FAIL"
        print(f"  [{status}] {name}" + (f": {detail}" if detail else ""))

    machine = None
    try:
        machine = Machine(loader, kernel, image)
        booted = machine.wait_serial(PROMPT, args.timeout)
        expect("shell prompt", booted)
        if not booted:
            return 1

        machine.type_line("exec /bin/wm --empty")
        expect("wm takes screen", machine.wait_serial("fb: the console is taken", args.timeout))
        expect("desktop up", machine.wait_serial("wm: the desktop is up", args.timeout))
        time.sleep(1.5)

        # Open terminal. --empty keeps fd table room for photo/demo3d windows.
        machine.monitor_command("sendkey alt-t")
        expect("terminal spawned", machine.wait_serial("wm: window term", 20.0))
        time.sleep(1.5)

        # --- Photo in window ---
        machine.type_text("photo /etc/photo.jpg")
        machine.sendkey("ret")
        got_photo = machine.wait_serial("photo: ", 120.0)
        expect("photo reports timing", got_photo, machine.read_serial()[-300:] if not got_photo else "")
        time.sleep(1.0)
        pic = machine.picture("photo.ppm")
        expect("photo screendump", pic is not None)
        if pic is not None:
            # Panel must be visible at bottom (desktop around picture).
            panel_y = pic.height - 12
            panel_avg = pic.avg(10, panel_y, pic.width - 10, pic.height - 2)
            # Panel is a dark bar; just check it's not the same as photo quadrants and not all-white.
            expect("panel visible below photo", panel_avg[0] < 200 or panel_avg[1] < 200 or panel_avg[2] < 200,
                   f"panel avg={tuple(round(v,1) for v in panel_avg)}")

            # Picture content inside window (quadrants). Photo window is desk-sized
            # (0,0,screen_w,win_h) and the image is aspect-fit centered inside it.
            win_h = screen_h - 24
            src_w, src_h = screen_w, screen_h
            out_w, out_h = src_w, src_h
            if out_w > screen_w or out_h > win_h:
                sw = screen_w
                sh = out_h * sw // out_w
                if sh > win_h:
                    sh = win_h
                    sw = out_w * sh // out_h
                out_w, out_h = sw, sh
            off_x = (screen_w - out_w) // 2
            off_y = (win_h - out_h) // 2
            for (x0, y0, x1, y1), expected in samples:
                sx0 = off_x + x0 * out_w // src_w
                sx1 = off_x + x1 * out_w // src_w
                sy0 = off_y + y0 * out_h // src_h
                sy1 = off_y + y1 * out_h // src_h
                avg = pic.avg(sx0, sy0, sx1, sy1)
                diff = max(abs(avg[i] - expected[i]) for i in range(3))
                ok = diff <= 60.0
                expect(f"photo quadrant near {expected}", ok,
                       f"avg={tuple(round(v,1) for v in avg)} maxdiff={diff:.1f}")

        # Exit photo
        machine.sendkey("q")
        time.sleep(1.0)

        # --- Demo3d in window ---
        machine.type_text("demo3d")
        machine.sendkey("ret")
        got_demo = machine.wait_serial("demo3d: ready", 120.0)
        expect("demo3d ready", got_demo, machine.read_serial()[-300:] if not got_demo else "")
        time.sleep(0.3)
        d1 = machine.picture("demo3d-1.ppm")
        time.sleep(1.5)
        d2 = machine.picture("demo3d-2.ppm")
        expect("demo3d frame 1", d1 is not None)
        expect("demo3d frame 2", d2 is not None)
        if d1 is not None and d2 is not None:
            # Frame changes inside window area (top part), panel stays same.
            win_h = screen_h - 24
            inside_diff = differ_region(d1, d2, 20, 40, screen_w - 40, win_h - 60)
            panel_diff = differ_region(d1, d2, 0, win_h, screen_w, 24)
            expect("demo3d animates inside window", inside_diff > 100,
                   f"{inside_diff} px changed inside window")
            expect("panel unchanged during demo3d", panel_diff < 2000,
                   f"{panel_diff} px changed in panel")

        # Stop demo3d
        machine.sendkey("esc")
        machine.wait_serial("demo3d: ", 60.0)

    finally:
        if machine is not None:
            if args.verbose:
                print(machine.read_serial()[-4000:])
            machine.close()

    failed = [c for c in checks if not c[1]]
    print("=" * 60)
    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s)")
        return 1
    print(f"OK: {len(checks)} check(s) passed")
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
