#!/usr/bin/env python3
"""Micro OS — the photo present gate of the x86-64 port.

Boots the machine, puts a JPEG in the image, runs /bin/photo, takes a
screendump, checks the frame is not empty, has the real screen size, and
compares sampled regions against the source image. Prints the decode/present
time reported by the program.

    tools/x86_photo_smoke.py --build DIR --mkfs PATH [--ports DIR]

Exit 0 on pass, 1 on failure, 2 when a tool/image is missing.
"""

from __future__ import annotations

import argparse
import os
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

PHOTO_LINE = "photo: "


class Picture:
    def __init__(self, width: int, height: int, pixels: bytes) -> None:
        self.width = width
        self.height = height
        self.pixels = pixels

    def pixel(self, x: int, y: int) -> tuple[int, int, int]:
        i = (y * self.width + x) * 3
        p = self.pixels
        return (p[i], p[i + 1], p[i + 2])

    def avg(self, x0: int, y0: int, x1: int, y1: int) -> tuple[float, float, float]:
        r = g = b = n = 0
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
        self.serial_path = None
        self.monitor_path = None
        self.transcript = b""
        self.workdir = tempfile.mkdtemp(prefix="microos-photo-")
        self.serial_path = os.path.join(self.workdir, "serial.sock")
        self.monitor_path = os.path.join(self.workdir, "monitor.sock")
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
    """Create a JPEG with four solid color quadrants; return sample regions."""
    ppm = os.path.join(os.path.dirname(path), "photo.ppm")
    # Quadrants: TL red, TR green, BL blue, BR white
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
    # Sample regions well inside quadrants to avoid JPEG edge artifacts.
    m = 60
    mx = width // 2
    my = height // 2
    return [
        ((m, m, mx - m, my - m), colors["tl"]),
        ((mx + m, m, width - m, my - m), colors["tr"]),
        ((m, my + m, mx - m, height - m), colors["bl"]),
        ((mx + m, my + m, width - m, height - m), colors["br"]),
    ]


def main() -> int:
    parser = argparse.ArgumentParser(description="Micro OS x86 photo smoke")
    parser.add_argument("--build", default=DEFAULT_BUILD)
    parser.add_argument("--mkfs", default=DEFAULT_MKFS)
    parser.add_argument("--ports", default=os.path.join(ROOT, "build-ports", "programs"))
    parser.add_argument("--timeout", type=float, default=180.0)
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

    workdir = tempfile.mkdtemp(prefix="microos-photo-smoke-")
    image = os.path.join(workdir, "photo.img")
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

    machine = None
    ok = True
    try:
        machine = Machine(loader, kernel, image)
        if not machine.wait_serial(PROMPT, args.timeout):
            print("FAIL: no prompt", file=sys.stderr)
            if args.verbose:
                print(machine.read_serial())
            return 1

        machine.serial.sendall(b"exec /bin/wm --empty\n")
        if not machine.wait_serial("wm: the desktop is up", args.timeout):
            print("FAIL: wm not up", file=sys.stderr)
            return 1
        time.sleep(1.5)
        machine.monitor_command("sendkey alt-t")
        if not machine.wait_serial("wm: window term", 20.0):
            print("FAIL: no terminal", file=sys.stderr)
            return 1
        time.sleep(1.0)

        machine.type_text("photo /etc/photo.jpg")
        machine.sendkey("ret")
        if not machine.wait_serial("photo: ", 120.0):
            print("FAIL: no photo timing line", file=sys.stderr)
            print(machine.read_serial()[-2000:], file=sys.stderr)
            return 1
        time.sleep(1.0)
        pic = machine.picture("photo.ppm")
        if pic is None:
            print("FAIL: no screendump", file=sys.stderr)
            return 1

        serial = machine.read_serial()
        if args.verbose:
            print(serial)

        machine.sendkey("q")
        time.sleep(1.0)

        print(f"screen: {pic.width}x{pic.height}")
        if pic.width != screen_w or pic.height != screen_h:
            print(f"FAIL: expected {screen_w}x{screen_h}, got {pic.width}x{pic.height}", file=sys.stderr)
            ok = False

        # Frame not empty
        all_same = True
        first = pic.pixel(0, 0)
        for y in range(0, pic.height, 17):
            for x in range(0, pic.width, 17):
                if pic.pixel(x, y) != first:
                    all_same = False
                    break
            if not all_same:
                break
        if all_same:
            print(f"FAIL: frame is empty/uniform color {first}", file=sys.stderr)
            ok = False

        # Compare sampled quadrants inside the photo window (desk-sized, 0,0).
        win_h = pic.height - 24
        src_w, src_h = screen_w, screen_h
        out_w, out_h = src_w, src_h
        if out_w > pic.width or out_h > win_h:
            sw = pic.width
            sh = out_h * sw // out_w
            if sh > win_h:
                sh = win_h
                sw = out_w * sh // out_h
            out_w, out_h = sw, sh
        off_x = (pic.width - out_w) // 2
        off_y = (win_h - out_h) // 2
        for (x0, y0, x1, y1), expected in samples:
            sx0 = off_x + x0 * out_w // src_w
            sx1 = off_x + x1 * out_w // src_w
            sy0 = off_y + y0 * out_h // src_h
            sy1 = off_y + y1 * out_h // src_h
            avg = pic.avg(sx0, sy0, sx1, sy1)
            diff = max(abs(avg[i] - expected[i]) for i in range(3))
            print(f"region ({sx0},{sy0})-({sx1},{sy1}) avg={tuple(round(v,1) for v in avg)} expected={expected} maxdiff={diff:.1f}")
            if diff > 40.0:
                print(f"FAIL: region color too far from expected", file=sys.stderr)
                ok = False

        # Timing line
        for line in serial.splitlines():
            if line.startswith("photo: "):
                print(line)

        if ok:
            print("photo smoke: PASS")
            return 0
        print("photo smoke: FAIL", file=sys.stderr)
        return 1
    finally:
        if machine is not None:
            machine.close()


if __name__ == "__main__":
    raise SystemExit(main())
