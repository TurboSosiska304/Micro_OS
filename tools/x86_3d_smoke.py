#!/usr/bin/env python3
"""Micro OS — the 3D demo gate of the x86-64 port (G5).

Boots the machine with a framebuffer (-vga std, 1280x800 RGB565), runs
/bin/demo3d which renders a rotating textured cube through gfx3d and presents
it via FBIO_PRESENT, captures screendumps during the run, and checks:

  - demo3d reports "N frames in M ms" and returns to the shell prompt;
  - at least 2 screendumps captured during the run differ (animation);
  - screendumps are not empty/blank;
  - the deterministic frame 0 (captured at "demo3d: ready") matches the
    golden reference in tests/corpus/gfx3d/demo3d_frame0.ppm by the first
    K sampled pixels, when the reference exists.

    tools/x86_3d_smoke.py [--timeout SECONDS] [--image PATH] [--verbose]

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
DEMO_DONE_RE = re.compile(r"demo3d: (?:(\d+) triangles, (\d+)x(\d+), )?(\d+) frames in (\d+) ms")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86")
GOLDEN = os.path.join(ROOT, "tests", "corpus", "gfx3d", "demo3d_frame0.ppm")


def rgb565(r5: int, g6: int, b5: int) -> tuple[int, int, int]:
    return ((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2))


class Picture:
    def __init__(self, width: int, height: int, pixels: bytes) -> None:
        self.width = width
        self.height = height
        self.pixels = pixels

    def pixel(self, x: int, y: int) -> tuple[int, int, int]:
        i = (y * self.width + x) * 3
        p = self.pixels
        return (p[i], p[i + 1], p[i + 2])

    def sample_hash(self, step: int = 17) -> int:
        h = 2166136261
        p = self.pixels
        for i in range(0, len(p), step * 3):
            for b in p[i:i + 3]:
                h ^= b
                h = (h * 16777619) & 0xFFFFFFFF
        return h

    def is_blank(self) -> bool:
        # Consider blank if almost all pixels are identical (background/console).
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
            if p[off:off + 3] == first:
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


class Machine:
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


def load_ppm(path: str) -> Picture | None:
    try:
        with open(path, "rb") as f:
            data = f.read()
    except FileNotFoundError:
        return None
    if not data.startswith(b"P6"):
        return None
    # Skip header: magic, comments, width height, maxval
    i = 2
    def skip_ws_and_comments(buf, j):
        while j < len(buf):
            c = buf[j:j+1]
            if c in b" \t\r\n":
                j += 1
            elif c == b"#":
                while j < len(buf) and buf[j:j+1] != b"\n":
                    j += 1
            else:
                break
        return j
    i = skip_ws_and_comments(data, i)
    # read width height
    j = i
    while j < len(data) and data[j:j+1] not in b" \t\r\n#":
        j += 1
    try:
        width = int(data[i:j])
    except ValueError:
        return None
    i = skip_ws_and_comments(data, j)
    j = i
    while j < len(data) and data[j:j+1] not in b" \t\r\n#":
        j += 1
    try:
        height = int(data[i:j])
    except ValueError:
        return None
    i = skip_ws_and_comments(data, j)
    j = i
    while j < len(data) and data[j:j+1] not in b" \t\r\n#":
        j += 1
    # maxval
    i = j
    # skip single whitespace after maxval
    if i < len(data) and data[i:i+1] in b" \t\r\n":
        i += 1
    return Picture(width, height, data[i:])


def compare_crop(got: Picture, ref: Picture) -> tuple[bool, str]:
    """Compare the top-left ref-sized crop of got against ref."""
    if got.width < ref.width or got.height < ref.height:
        return False, f"screen {got.width}x{got.height} smaller than ref {ref.width}x{ref.height}"
    mismatches = 0
    first = None
    total = ref.width * ref.height
    for y in range(ref.height):
        goff = y * got.width * 3
        roff = y * ref.width * 3
        for x in range(ref.width):
            g = tuple(got.pixels[goff + x * 3:goff + x * 3 + 3])
            r = tuple(ref.pixels[roff + x * 3:roff + x * 3 + 3])
            if g != r:
                mismatches += 1
                if first is None:
                    first = (x, y, g, r)
    if mismatches == 0:
        return True, f"{ref.width}x{ref.height} crop matches ({total} px)"
    x, y, g, r = first
    return False, f"{mismatches}/{total} differ, first at ({x},{y}) got {g} ref {r}"


def run_gate(loader: str, kernel: str, image: str, timeout: float, verbose: bool) -> list[tuple[str, bool, str]]:
    checks: list[tuple[str, bool, str]] = []
    with tempfile.TemporaryDirectory(prefix="mos-3d-") as workdir:
        machine = Machine(loader, kernel, workdir, image, timeout)
        try:
            ok = machine.wait_serial(PROMPT, timeout)
            checks.append(("shell prompt", ok, "" if ok else machine.read_serial()[-300:]))
            if not ok:
                return checks

            machine.serial.sendall(b"exec /bin/wm --empty\n")
            ok = machine.wait_serial("wm: the desktop is up", timeout)
            checks.append(("wm desktop", ok, "" if ok else machine.read_serial()[-300:]))
            if not ok:
                return checks
            time.sleep(1.5)
            machine.monitor_command("sendkey alt-t")
            machine.wait_serial("wm: window term", 20.0)
            time.sleep(1.0)
            machine.type_text("/bin/demo3d")
            machine.sendkey("ret")

            ready_pic = None
            shots: list[Picture] = []
            done_frames = None
            done_ms = None
            done_tri = None
            done_size = None
            deadline = time.monotonic() + max(timeout, 90.0)
            last_dump = 0.0
            ready_seen = False

            while time.monotonic() < deadline:
                serial = machine.read_serial()
                if (not ready_seen) and "demo3d: ready" in serial:
                    ready_seen = True
                    time.sleep(0.05)
                    ready_pic = machine.picture(workdir, "ready.ppm")
                    if ready_pic is not None:
                        shots.append(ready_pic)

                m = DEMO_DONE_RE.search(serial)
                if m:
                    if m.group(1) is not None:
                        done_tri = int(m.group(1))
                        done_size = f"{m.group(2)}x{m.group(3)}"
                    done_frames = int(m.group(4))
                    done_ms = int(m.group(5))

                now = time.monotonic()
                if len(shots) < 16 and now - last_dump >= 6.0:
                    pic = machine.picture(workdir, f"shot-{len(shots)}.ppm")
                    if pic is not None and pic.width == VBE_WIDTH and pic.height == VBE_HEIGHT:
                        shots.append(pic)
                    last_dump = now

                if done_frames is not None:
                    break
                time.sleep(0.05)

            if verbose:
                print(machine.read_serial(), file=sys.stderr)

            detail = ""
            if done_frames is not None:
                detail = f"{done_tri} triangles, {done_size}, {done_frames} frames in {done_ms} ms"
            else:
                detail = machine.read_serial()[-400:]
            checks.append(("demo3d reported frames", done_frames is not None, detail))
            if done_frames is None:
                return checks

            fps = (done_frames * 1000.0 / done_ms) if done_ms and done_ms > 0 else 0.0
            checks.append(("frame count > 0", done_frames > 0, f"{done_frames} frames, {fps:.2f} fps"))
            checks.append(("triangles reported", done_tri is not None and done_tri > 0, f"{done_tri} triangles, {done_size}"))

            # Deduplicate by sample hash for change detection.
            unique = []
            seen_hashes = set()
            for p in shots:
                h = p.sample_hash()
                if h not in seen_hashes:
                    seen_hashes.add(h)
                    unique.append(p)

            checks.append((
                "screendumps captured",
                len(shots) >= 2,
                f"{len(shots)} shots, {len(unique)} unique",
            ))

            not_blank = [p for p in shots if not p.is_blank() and p.mean_luma() > 5.0]
            checks.append((
                "frames not blank",
                len(not_blank) >= 2,
                f"{len(not_blank)} non-blank of {len(shots)}",
            ))

            checks.append((
                "animation changes",
                len(unique) >= 2,
                f"{len(unique)} distinct frames",
            ))

            # Deterministic frame 0 reference check. In window mode the render is
            # cropped to the desk (panel at bottom), so compare the window region
            # against the top of the golden.
            ref = load_ppm(GOLDEN)
            if ref is not None and ready_pic is not None:
                win_h = ready_pic.height - 24
                crop_h = min(ref.height, win_h)
                ref_crop = Picture(ref.width, crop_h, ref.pixels[: ref.width * crop_h * 3])
                got_crop = Picture(ready_pic.width, crop_h, ready_pic.pixels[: ready_pic.width * crop_h * 3])
                ok_ref, detail = compare_crop(got_crop, ref_crop)
                checks.append((f"frame 0 matches reference ({ref.width}x{crop_h} crop)", ok_ref, detail))
            else:
                reason = "no reference" if ref is None else "no ready frame"
                checks.append(("frame 0 reference", ready_pic is not None, reason))

            fps1280 = fps
            tri1280 = done_tri
            frames1280 = done_frames
            ms1280 = done_ms
        finally:
            machine.close()

        # Second run: 640x400 render surface for honest G5 numbers.
        machine2 = Machine(loader, kernel, workdir, image, timeout)
        try:
            ok2 = machine2.wait_serial(PROMPT, timeout)
            checks.append(("640x400 shell prompt", ok2, ""))
            if ok2:
                machine2.serial.sendall(b"exec /bin/wm --empty\n")
                ok_wm2 = machine2.wait_serial("wm: the desktop is up", timeout)
                if ok_wm2:
                    time.sleep(1.5)
                    machine2.monitor_command("sendkey alt-t")
                    machine2.wait_serial("wm: window term", 20.0)
                    time.sleep(1.0)
                    machine2.type_text("/bin/demo3d --size 640x400")
                    machine2.sendkey("ret")
                else:
                    checks.append(("640x400 wm", False, "wm not up"))
                    machine2.close()
                    return checks
                done2_frames = None
                done2_ms = None
                done2_tri = None
                done2_size = None
                deadline2 = time.monotonic() + max(timeout, 90.0)
                while time.monotonic() < deadline2:
                    serial2 = machine2.read_serial()
                    m2 = DEMO_DONE_RE.search(serial2)
                    if m2:
                        if m2.group(1) is not None:
                            done2_tri = int(m2.group(1))
                            done2_size = f"{m2.group(2)}x{m2.group(3)}"
                        done2_frames = int(m2.group(4))
                        done2_ms = int(m2.group(5))
                    if done2_frames is not None:
                        break
                    time.sleep(0.05)
                if verbose:
                    print(machine2.read_serial(), file=sys.stderr)
                fps640 = (done2_frames * 1000.0 / done2_ms) if done2_frames and done2_ms and done2_ms > 0 else 0.0
                checks.append(("640x400 reported", done2_frames is not None,
                               f"{done2_tri} triangles, {done2_size}, {done2_frames} frames in {done2_ms} ms = {fps640:.2f} fps"))
                checks.append(("fps report", True,
                               f"1280x800: {tri1280} tri, {frames1280} frames in {ms1280} ms = {fps1280:.2f} fps; "
                               f"640x400: {done2_tri} tri, {done2_frames} frames in {done2_ms} ms = {fps640:.2f} fps"))
            else:
                checks.append(("640x400 reported", False, machine2.read_serial()[-300:]))
        finally:
            machine2.close()
    return checks


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="x86-64 3D demo gate")
    parser.add_argument("--timeout", type=float, default=180.0)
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
        checks = run_gate(args.loader, args.kernel, args.image, args.timeout, args.verbose)
    except FileNotFoundError:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2
    except RuntimeError as e:
        print(str(e), file=sys.stderr)
        return 2

    failed = [c for c in checks if not c[1]]
    print("Micro OS — the x86-64 3D demo gate (G5)")
    print("=" * 60)
    for name, ok, detail in checks:
        print(f"  {' ok ' if ok else 'FAIL'}  {name}")
        if detail and (not ok or args.verbose or "fps" in name or "frame count" in name):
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
