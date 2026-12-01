#!/usr/bin/env python3
"""Micro OS — the stick carries a file a person asked for, and the machine sees it.

A file given to `uefi_stick.py --file` must be visible on the stick no matter
which partition the machine mounted as root: the writable volume when the USB
storage is brought up, or the read-only boot image when it is not. This gate
boots the real stick under OVMF as a USB disk, checks that `ls /etc` names the
file and that `photo` presents it (screendump, four quadrants in tolerance).

The negative half proves the gate can go red: a stick built without the file
must not show it.

    python3 tools/uefi_stick_file_smoke.py [--build DIR] [--mkfs PATH]
                                           [--ports DIR] [--timeout SECONDS]
                                           [--verbose]

Exit 0 when every check passed, 2 when a tool or a file is missing, 1 on fail.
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
DEFAULT_BUILD = os.path.join(ROOT, "build-x86")
DEFAULT_MKFS = os.path.join(ROOT, "build-host", "tools", "microos_mkfs")
DEFAULT_PORTS = os.path.join(ROOT, "build-ports", "programs")
STICK_TOOL = os.path.join(ROOT, "tools", "uefi_stick.py")
PROMPT = "$ "
PHOTO_PATH = "/etc/photo.jpg"

FIRMWARE = [
    ("/usr/share/edk2/x64/OVMF_CODE.4m.fd", "/usr/share/edk2/x64/OVMF_VARS.4m.fd"),
    ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"),
    ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
    ("/usr/share/qemu/OVMF_CODE.fd", "/usr/share/qemu/OVMF_VARS.fd"),
    ("/usr/share/edk2-ovmf/x64/OVMF_CODE.fd", "/usr/share/edk2-ovmf/x64/OVMF_VARS.fd"),
]


class Picture:
    def __init__(self, width: int, height: int, pixels: bytes) -> None:
        self.width = width
        self.height = height
        self.pixels = pixels

    def pixel(self, x: int, y: int):
        i = (y * self.width + x) * 3
        p = self.pixels
        return (p[i], p[i + 1], p[i + 2])

    def avg(self, x0, y0, x1, y1):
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


def read_ppm(path: str):
    try:
        data = open(path, "rb").read()
    except FileNotFoundError:
        return None
    if not data.startswith(b"P6"):
        return None
    i = 2

    def skip(buf, j):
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

    i = skip(data, i)
    j = i
    while j < len(data) and data[j : j + 1] not in b" \t\r\n#":
        j += 1
    width = int(data[i:j])
    i = skip(data, j)
    j = i
    while j < len(data) and data[j : j + 1] not in b" \t\r\n#":
        j += 1
    height = int(data[i:j])
    i = skip(data, j)
    j = i
    while j < len(data) and data[j : j + 1] not in b" \t\r\n#":
        j += 1
    i = j
    if i < len(data) and data[i : i + 1] in b" \t\r\n":
        i += 1
    return Picture(width, height, data[i:])


class MachineError(RuntimeError):
    pass


class Machine:
    """One QEMU boot of the stick as a USB disk, with a monitor for screendumps."""

    def __init__(self, stick, code, variables, workdir):
        self.stick = stick
        self.code = code
        self.variables = variables
        self.workdir = workdir
        self.monitor_path = os.path.join(workdir, "monitor.sock")
        self.process = None
        self.transcript = ""
        self.pending = ""
        self.monitor = None

    def open(self, timeout):
        vars_copy = os.path.join(self.workdir, "vars.fd")
        shutil.copyfile(self.variables, vars_copy)
        cmd = [
            "qemu-system-x86_64", "-machine", "q35", "-smp", "2", "-m", "512",
            "-drive", f"if=pflash,format=raw,readonly=on,file={self.code}",
            "-drive", f"if=pflash,format=raw,file={vars_copy}",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=usbdisk,file={self.stick},format=raw",
            "-device", f"usb-storage,drive=usbdisk,bus=xhci.0",
            "-nographic", "-no-reboot", "-boot", "c",
            "-monitor", f"unix:{self.monitor_path},server=on,wait=off",
        ]
        self.process = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT)
        self._connect_monitor()
        return self._read_until(PROMPT, timeout)

    def close(self):
        if self.monitor:
            try:
                self.monitor.close()
            except OSError:
                pass
            self.monitor = None
        if not self.process:
            return
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        for f in (self.process.stdout, self.process.stdin):
            if f:
                try:
                    f.close()
                except OSError:
                    pass
        self.process = None

    def _connect_monitor(self, timeout=10.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                m = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                m.connect(self.monitor_path)
                m.settimeout(0.2)
                self.monitor = m
                self._drain_monitor()
                return
            except OSError:
                time.sleep(0.05)
        raise MachineError("no monitor")

    def _drain_monitor(self, window=0.3):
        deadline = time.monotonic() + window
        while time.monotonic() < deadline:
            try:
                c = self.monitor.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                break
            if not c:
                break

    def _read(self):
        if self.process is None or self.process.stdout is None:
            raise MachineError("not running")
        fd = self.process.stdout.fileno()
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

    def _read_until(self, marker, timeout):
        deadline = time.monotonic() + timeout
        while marker not in self.pending:
            if time.monotonic() >= deadline:
                raise MachineError(f"timeout for {marker!r}; tail:\n{self.transcript[-2000:]}")
            self._read()
        idx = self.pending.index(marker)
        block = self.pending[:idx]
        self.pending = self.pending[idx + len(marker):]
        return block

    def send(self, cmd):
        self.process.stdin.write(cmd.encode("ascii") + b"\n")
        self.process.stdin.flush()

    def wait_for(self, pattern, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if pattern in self.transcript:
                return True
            self._read()
        return pattern in self.transcript

    def screenshot(self, name):
        path = os.path.join(self.workdir, name)
        if os.path.exists(path):
            os.unlink(path)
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


def make_test_jpeg(path, width, height):
    ppm = os.path.join(os.path.dirname(path), "photo.ppm")
    colors = {"tl": (220, 40, 40), "tr": (40, 200, 40), "bl": (40, 60, 220), "br": (230, 230, 230)}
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
                row[i:i + 3] = bytes(c)
            f.write(row)
    subprocess.run(["cjpeg", "-quality", "95", "-outfile", path, ppm], check=True)
    os.unlink(ppm)
    m = max(20, min(width, height) // 20)
    mx, my = width // 2, height // 2
    return [
        ((m, m, mx - m, my - m), colors["tl"]),
        ((mx + m, m, width - m, my - m), colors["tr"]),
        ((m, my + m, mx - m, height - m), colors["bl"]),
        ((mx + m, my + m, width - m, height - m), colors["br"]),
    ]


def build_stick(image, build, mkfs, ports, jpeg_path, verbose):
    cmd = [sys.executable, STICK_TOOL,
           "--image", image, "--build", build, "--mkfs", mkfs,
           "--volume-mb", "64", "--session", "sh"]
    if ports and os.path.isdir(ports):
        cmd += ["--ports", ports]
    if jpeg_path is not None:
        cmd += ["--file", f"{PHOTO_PATH}={jpeg_path}"]
    if verbose:
        print("+ " + " ".join(cmd), file=sys.stderr)
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"uefi_stick failed:\n{r.stdout}")
    return image


def boot_and_check(stick, code, variables, workdir, timeout, samples, expect_photo, verbose):
    machine = Machine(stick, code, variables, workdir)
    try:
        banner = machine.open(timeout)
    except MachineError as e:
        machine.close()
        return None, f"boot failed: {e}", machine

    if verbose:
        print(banner[-2000:], file=sys.stderr)

    # ls /etc
    machine.send("ls /etc")
    try:
        ls_out = machine._read_until(PROMPT, 60.0)
    except MachineError as e:
        machine.close()
        return None, f"ls /etc failed: {e}", None

    has_name = "photo.jpg" in ls_out

    if not expect_photo:
        machine.close()
        return {"ls_has_photo": has_name, "ls_out": ls_out}, "", None

    # photo
    machine.send(f"photo {PHOTO_PATH}")
    photo_ok = machine.wait_for("photo: ", 120.0)
    time.sleep(1.0)
    pic = machine.screenshot("photo.ppm")
    machine.send("q")
    try:
        machine._read_until(PROMPT, 30.0)
    except MachineError:
        pass
    transcript = machine.transcript
    machine.close()

    timing = ""
    for line in transcript.splitlines():
        if line.startswith("photo: "):
            timing = line.strip()
    return {"ls_has_photo": has_name, "ls_out": ls_out, "photo_ok": photo_ok,
            "timing": timing, "pic": pic, "transcript": transcript}, "", None


def main(argv: list) -> int:
    parser = argparse.ArgumentParser(description="the stick carries the file a person asked for")
    parser.add_argument("--build", default=DEFAULT_BUILD)
    parser.add_argument("--mkfs", default=DEFAULT_MKFS)
    parser.add_argument("--ports", default=DEFAULT_PORTS)
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    ports = os.path.abspath(args.ports)

    for p in (os.path.join(build, "BOOTX64.EFI"), os.path.join(build, "microos64.bin"), mkfs):
        if not os.path.exists(p):
            print(f"uefi-stick-file-smoke: missing {p}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None or shutil.which("cjpeg") is None:
        print("uefi-stick-file-smoke: qemu-system-x86_64 or cjpeg missing", file=sys.stderr)
        return 2
    code, variables = find_firmware()
    if code is None:
        print("uefi-stick-file-smoke: no OVMF", file=sys.stderr)
        return 2

    failures = 0
    checks = []

    def expect(name, cond, detail=""):
        nonlocal failures
        checks.append(name)
        if cond:
            print(f"  ok   {name}" + (f"  {detail}" if detail else ""))
        else:
            failures += 1
            print(f"  FAIL {name}" + (f"  {detail}" if detail else ""))

    with tempfile.TemporaryDirectory(prefix="uefi-stick-file-", dir="/tmp/opencode") as workdir:
        # Negative / probe: a stick without the file must not show it. This also
        # proves the gate can go red, and gives us the screen size.
        stick_no = os.path.join(workdir, "no-file.img")
        try:
            build_stick(stick_no, build, mkfs, ports, None, args.verbose)
        except RuntimeError as e:
            print(f"uefi-stick-file-smoke: {e}", file=sys.stderr)
            return 2

        wd0 = os.path.join(workdir, "boot0")
        os.makedirs(wd0)
        machine0 = Machine(stick_no, code, variables, wd0)
        try:
            banner0 = machine0.open(args.timeout)
        except MachineError as e:
            print(f"uefi-stick-file-smoke: {e}", file=sys.stderr)
            machine0.close()
            return 1
        m = re.search(r"uefi: the picture is (\d+)x(\d+)", banner0)
        if m:
            screen_w, screen_h = int(m.group(1)), int(m.group(2))
        else:
            pic0 = machine0.screenshot("probe.ppm")
            screen_w, screen_h = (pic0.width, pic0.height) if pic0 else (1280, 800)
        machine0.send("ls /etc")
        try:
            ls0 = machine0._read_until(PROMPT, 60.0)
        except MachineError:
            ls0 = ""
        machine0.close()

        expect("without --file ls /etc has no photo.jpg (gate can go red)",
               "photo.jpg" not in ls0, "absent" if "photo.jpg" not in ls0 else "present")

        # Positive: stick with the file.
        jpeg_path = os.path.join(workdir, "photo.jpg")
        samples = make_test_jpeg(jpeg_path, screen_w, screen_h)
        stick_yes = os.path.join(workdir, "with-file.img")
        try:
            build_stick(stick_yes, build, mkfs, ports, jpeg_path, args.verbose)
        except RuntimeError as e:
            print(f"uefi-stick-file-smoke: {e}", file=sys.stderr)
            return 2

        wd1 = os.path.join(workdir, "boot1")
        os.makedirs(wd1)
        info, err, _ = boot_and_check(stick_yes, code, variables, wd1, args.timeout, samples, True, args.verbose)
        if info is None:
            expect("stick with --file boots", False, err)
        else:
            expect("ls /etc shows photo.jpg", info["ls_has_photo"],
                   "photo.jpg" if info["ls_has_photo"] else info["ls_out"][-200:])
            expect("photo /etc/photo.jpg prints a timing line", info["photo_ok"], info["timing"])
            pic = info["pic"]
            expect("screendump captured", pic is not None)
            if pic is not None:
                expect("screen size matches", pic.width == screen_w and pic.height == screen_h,
                       f"{pic.width}x{pic.height}")
                first = pic.pixel(0, 0)
                all_same = all(pic.pixel(x, y) == first
                               for y in range(0, pic.height, 17) for x in range(0, pic.width, 17))
                expect("frame not blank", not all_same, f"uniform {first}" if all_same else "")
                for (x0, y0, x1, y1), expected in samples:
                    avg = pic.avg(x0, y0, x1, y1)
                    diff = max(abs(avg[i] - expected[i]) for i in range(3))
                    ok = diff <= 40.0
                    expect(f"quadrant avg near {expected}", ok,
                           f"avg={tuple(round(v,1) for v in avg)} maxdiff={diff:.1f}")
            if info["timing"]:
                print(f"  info {info['timing']}")

    print(f"uefi-stick-file-smoke: {len(checks) - failures} of {len(checks)} checks held")
    if failures == 0:
        print("RESULT: PASS")
        return 0
    print("RESULT: FAIL")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
