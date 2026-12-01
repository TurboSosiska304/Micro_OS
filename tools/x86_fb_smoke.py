#!/usr/bin/env python3
"""Micro OS — the frame present gate of the x86-64 port (G1).

The gate boots the machine with a framebuffer (-vga std, 1280x800 RGB565),
runs /bin/fbtest which draws a full frame N times with a per-row, per-frame
pattern and presents it through FBIO_PRESENT, then screendumps the screen and
checks that every row is homogeneous (no torn row: half from frame k, half
from k+1) and corresponds to its row number. The gate counts N frames and
prints the number.

    tools/x86_fb_smoke.py [--timeout SECONDS] [--image PATH] [--verbose]

Exit 0 on pass, 1 on failure, 2 when the image or QEMU is missing.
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
FBTEST_FRAMES = 30
FBTEST_DONE_RE = re.compile(r"fbtest: done (\d+) frames")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86")


def rgb565(r5: int, g6: int, b5: int) -> tuple[int, int, int]:
    """RGB565 widened to 8-bit RGB the way QEMU screendump reports it."""
    return ((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2))


def expected_pixel(frame: int, y: int) -> tuple[int, int, int]:
    """The pixel every column of row y has in frame `frame`.

    Pattern: R5 = y & 0x1F, G6 = frame & 0x3F, B5 = (y >> 5) & 0x1F.
    Every pixel in a row is identical, so a torn row is immediately visible.
    """
    return rgb565(y & 0x1F, frame & 0x3F, (y >> 5) & 0x1F)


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

    def row_uniform(self, y: int) -> tuple[bool, tuple[int, int, int], tuple[int, int, int] | None, int | None]:
        """Check if row y has one color. Returns (ok, first, bad, bad_x)."""
        first = self.pixel(0, y)
        for x in range(1, self.width):
            px = self.pixel(x, y)
            if px != first:
                return False, first, px, x
        return True, first, None, None


class Machine:
    """QEMU with serial and monitor sockets."""

    def __init__(self, loader: str, kernel: str, workdir: str, image: str, timeout: float) -> None:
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
            # The gate drives the kernel shell: the session program of a boot
            # without this word is /bin/sh, and its prompt is not `microos> `.
            # The shell that is a program has its own gate.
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

    def prompts(self) -> int:
        return self.read_serial().count(PROMPT)

    def run_line(self, line: str, timeout: float) -> bool:
        count = self.prompts()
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

    def picture(self, directory: str, name: str = "screen.ppm") -> Picture | None:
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


def classify_frame(picture: Picture) -> tuple[str, str, int | None]:
    """Decide what a screendump is: an fbtest frame, a tear, or the console.

    Returns (kind, detail, frame_number) where kind is "frame" (complete),
    "torn" (a frame with a row from another frame or a half-row) or
    "console" (the screen after fbtest gave the framebuffer back).

    A console shot is not a defect: the gate always takes one after the
    program returned. It must not be read as a frame, and the old check did
    exactly that whenever row 0 happened to be black - which is the color of
    frame 0 - and then reported a tear in row 1, a console text row.
    """
    if picture.width != VBE_WIDTH or picture.height != VBE_HEIGHT:
        return "other", f"unexpected size {picture.width}x{picture.height}", None

    rows = []
    matching = 0
    frames: set[int] = set()
    for y in range(VBE_HEIGHT):
        uniform, px, bad, bad_x = picture.row_uniform(y)
        rows.append((uniform, px, bad, bad_x))
        if not uniform:
            continue
        # A row of a frame carries its own y and frame: R5 = y & 0x1F,
        # G6 = frame, B5 = (y >> 5) & 0x1F.
        r = (px[0] >> 3) & 0x1F
        g6 = (px[1] >> 2) & 0x3F
        b = (px[2] >> 3) & 0x1F
        if r == (y & 0x1F) and b == ((y >> 5) & 0x1F) and px == expected_pixel(g6, y):
            matching += 1
            frames.add(g6)

    # Half the screen is the line between "a frame, torn" and "not a frame".
    # A torn frame keeps every other row; console text breaks most of them,
    # and text-free console rows are black, which only row 0 of frame 0 is.
    if matching * 2 < VBE_HEIGHT:
        return "console", f"{matching} of {VBE_HEIGHT} row(s) look like an fbtest frame", None

    frame = min(frames) if frames else None
    for y, (uniform, px, bad, bad_x) in enumerate(rows):
        if not uniform:
            return "torn", f"torn row {y} at x={bad_x}: {px} vs {bad} (frame {frame})", frame
        expect = expected_pixel(frame, y)
        if px != expect:
            rg = (px[1] >> 2) & 0x3F
            if px == expected_pixel(rg, y) and rg != frame:
                return (
                    "torn",
                    f"row {y} from frame {rg}, expected frame {frame} (tear between frames)",
                    frame,
                )
            return (
                "torn",
                f"row {y} does not match fbtest pattern: got {px} expected {expect} (frame {frame})",
                None,
            )

    return "frame", f"frame {frame} ok", frame


def run_fb_gate(loader: str, kernel: str, image: str, timeout: float, verbose: bool) -> list[tuple[str, bool, str]]:
    checks: list[tuple[str, bool, str]] = []
    with tempfile.TemporaryDirectory(prefix="mos-fb-") as workdir:
        machine = Machine(loader, kernel, workdir, image, timeout)
        try:
            ok = machine.wait_serial(PROMPT, timeout)
            checks.append(("shell prompt", ok, "" if ok else machine.read_serial()[-300:]))
            if not ok:
                return checks

            # Start fbtest. It takes FBIO_TAKE, presents N frames with 100ms
            # delays, prints "fbtest: done N frames", gives back and exits.
            before = time.monotonic()
            machine.serial.sendall(b"/bin/fbtest\n")

            screendumps: list[Picture] = []
            done_count = None
            deadline = time.monotonic() + max(timeout, 60.0)
            last_dump = 0.0
            while time.monotonic() < deadline:
                serial = machine.read_serial()
                m = FBTEST_DONE_RE.search(serial)
                if m:
                    done_count = int(m.group(1))
                # Take screendumps while fbtest runs (after it has taken fb).
                now = time.monotonic()
                if now - last_dump >= 0.15:
                    pic = machine.picture(workdir, f"shot-{len(screendumps)}.ppm")
                    if pic is not None and pic.width == VBE_WIDTH and pic.height == VBE_HEIGHT:
                        screendumps.append(pic)
                    last_dump = now
                if done_count is not None and PROMPT in serial:
                    break
                time.sleep(0.05)
            elapsed = time.monotonic() - before

            if verbose:
                print(machine.read_serial(), file=sys.stderr)

            checks.append((
                "fbtest reported done",
                done_count is not None,
                f"done {done_count} frames" if done_count is not None else machine.read_serial()[-400:],
            ))
            if done_count is None:
                return checks

            checks.append((
                f"fbtest presented {FBTEST_FRAMES} frames",
                done_count == FBTEST_FRAMES,
                f"got {done_count}",
            ))

            # Always take a final screendump after the program returned.
            final_pic = machine.picture(workdir, "final.ppm")
            if final_pic is not None:
                screendumps.append(final_pic)

            # Check screendumps: every row homogeneous, matching its row number.
            # Screendumps taken while fbtest owns fb should show a fbtest frame.
            fb_frames: list[tuple[int, int]] = []  # (shot_index, frame_number)
            torn: list[str] = []
            checked = 0
            for idx, pic in enumerate(screendumps):
                kind, detail, frame = classify_frame(pic)
                if kind not in ("frame", "torn"):
                    # The console before fbtest took the screen or after it
                    # gave it back: not a frame, and not a tear either.
                    continue
                checked += 1
                if kind == "frame":
                    fb_frames.append((idx, frame if frame is not None else -1))
                else:
                    torn.append(f"shot {idx}: {detail}")

            checks.append((
                f"screendumps checked ({checked})",
                checked > 0,
                f"{checked} fbtest frame(s) captured" if checked > 0 else "no fbtest frames captured",
            ))

            if torn:
                for t in torn:
                    checks.append(("no torn row", False, t))
            else:
                checks.append(("no torn row", True, f"{checked} screendump(s) clean"))

            # The last captured fbtest frame must be complete.
            if fb_frames:
                last_idx, last_frame = fb_frames[-1]
                lkind, ldetail, _ = classify_frame(screendumps[last_idx])
                checks.append(("last captured frame complete", lkind == "frame", ldetail))
            else:
                checks.append(("last captured frame complete", False, "no fbtest frames captured"))

            # The screenshot after the program must be the console again, not
            # a frame left on the screen: that is the give-back, and it is the
            # console classifier above doing its own job.
            if final_pic is not None:
                fkind, fdetail, _ = classify_frame(final_pic)
                checks.append(("the console came back after fbtest", fkind != "frame", fdetail))
            else:
                checks.append(("the console came back after fbtest", False, "no final screendump"))

            fps = done_count / elapsed if elapsed > 0 else 0.0
            checks.append((
                "frame count",
                done_count == FBTEST_FRAMES and checked > 0,
                f"{done_count} frames, {checked} checks, {fps:.1f} fps",
            ))
        finally:
            machine.close()
    return checks


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="x86-64 framebuffer present gate")
    parser.add_argument("--timeout", type=float, default=30.0)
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
        checks = run_fb_gate(args.loader, args.kernel, args.image, args.timeout, args.verbose)
    except FileNotFoundError:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2
    except RuntimeError as e:
        print(str(e), file=sys.stderr)
        return 2

    failed = [c for c in checks if not c[1]]
    print("Micro OS — the x86-64 framebuffer present gate (G1)")
    print("=" * 60)
    for name, ok, detail in checks:
        print(f"  {' ok ' if ok else 'FAIL'}  {name}")
        if detail and (not ok or args.verbose or name == "frame count"):
            print(f"          {detail}")
    print("=" * 60)
    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s) did not pass")
        return 1
    print(f"OK: {len(checks)} check(s) passed")
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
