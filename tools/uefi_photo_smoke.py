#!/usr/bin/env python3
"""Micro OS — the photo present gate on a 32 bpp UEFI (OVMF) panel.

Boots the UEFI image under OVMF (GOP 32 bpp bgrx), runs /bin/photo on a
test JPEG, captures a screendump and checks the frame is not empty and the
four quadrants match the source. This proves present works on 32 bpp.

    tools/uefi_photo_smoke.py [--build DIR] [--mkfs PATH] [--ports DIR]
                              [--timeout SECONDS] [--verbose]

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
DEFAULT_BUILD = os.path.join(ROOT, "build-x86")
DEFAULT_MKFS = os.path.join(ROOT, "build-host", "tools", "microos_mkfs")
PROMPT = "$ "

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
    def __init__(self, image, code, variables, workdir):
        self.image = image
        self.code = code
        self.variables = variables
        self.workdir = workdir
        self.monitor_path = os.path.join(workdir, "monitor.sock")
        self.process = None
        self.transcript = ""
        self.pending = ""
        self.monitor = None

    def open(self, timeout):
        cmd = [
            "qemu-system-x86_64", "-machine", "q35", "-smp", "2", "-m", "512",
            "-drive", f"if=pflash,format=raw,readonly=on,file={self.code}",
            "-drive", f"if=pflash,format=raw,file={self.variables}",
            "-drive", f"file={self.image},format=raw,if=ide,index=0",
            "-device", "bochs-display,xres=1920,yres=1080",
            "-nographic", "-no-reboot",
            "-monitor", f"unix:{self.monitor_path},server=on,wait=off",
        ]
        self.process = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT)
        self._connect_monitor()
        return self._read_until(PROMPT, timeout)

    def close(self):
        if self.monitor:
            self.monitor.close()
            self.monitor = None
        if not self.process:
            return
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        for f in (self.process.stdout, self.process.stdin):
            if f:
                f.close()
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

    def sendkey(self, key):
        self.monitor.sendall(f"sendkey {key}\n".encode("ascii"))
        self._drain_monitor(0.1)

    def type_text(self, text):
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


def build_uefi_with_photo(workdir, build, mkfs, ports, jpeg_path):
    from x86_image import build_image
    disk = os.path.join(workdir, "disk.img")
    esp = os.path.join(workdir, "esp.img")
    rc = build_image(disk, build, mkfs, 16, fs="mfs", data_mb=0,
                     extra=["--file", f"/etc/photo.jpg={jpeg_path}"],
                     ports=ports if os.path.isdir(ports) else None)
    if rc != 0:
        raise RuntimeError("disk image build failed")
    cmd = [sys.executable, os.path.join(ROOT, "tools", "uefi_esp.py"),
           "--image", esp, "--build", build, "--disk", disk]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"uefi_esp failed: {r.stdout}")
    return esp


def main(argv):
    parser = argparse.ArgumentParser(description="UEFI 32bpp photo gate")
    parser.add_argument("--build", default=DEFAULT_BUILD)
    parser.add_argument("--mkfs", default=DEFAULT_MKFS)
    parser.add_argument("--ports", default=os.path.join(ROOT, "build-ports", "programs"))
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    ports = os.path.abspath(args.ports)
    for p in (os.path.join(build, "BOOTX64.EFI"), os.path.join(build, "microos64.bin"), mkfs):
        if not os.path.exists(p):
            print(f"uefi-photo-smoke: missing {p}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None or shutil.which("cjpeg") is None:
        print("uefi-photo-smoke: qemu-system-x86_64 or cjpeg missing", file=sys.stderr)
        return 2
    code, variables = find_firmware()
    if code is None:
        print("uefi-photo-smoke: no OVMF", file=sys.stderr)
        return 2

    sys.path.insert(0, os.path.join(ROOT, "tools"))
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

    with tempfile.TemporaryDirectory(prefix="microos-uefiphoto-") as workdir:
        # First boot: detect screen size using a plain UEFI image.
        plain_esp = os.path.join(ROOT, "build-uefi", "esp.img")
        if not os.path.isfile(plain_esp):
            print("uefi-photo-smoke: build-uefi/esp.img missing: make uefi", file=sys.stderr)
            return 2
        copy = os.path.join(workdir, "vars1.fd")
        shutil.copyfile(variables, copy)
        machine = Machine(plain_esp, code, copy, workdir)
        try:
            banner = machine.open(args.timeout)
        except MachineError as e:
            print(f"uefi-photo-smoke: {e}", file=sys.stderr)
            machine.close()
            return 1
        m = re.search(r"uefi: the picture is (\d+)x(\d+)", banner)
        if not m:
            # fallback to screendump
            pic = machine.screenshot("probe.ppm")
            screen_w, screen_h = (pic.width, pic.height) if pic else (1280, 800)
        else:
            screen_w, screen_h = int(m.group(1)), int(m.group(2))
        bpp32 = re.search(r"32 bpp (bgrx|rgbx)", banner) is not None
        machine.close()

        expect("boots under OVMF 32 bpp", bpp32, f"{screen_w}x{screen_h}")

        jpeg_path = os.path.join(workdir, "photo.jpg")
        samples = make_test_jpeg(jpeg_path, screen_w, screen_h)
        esp = build_uefi_with_photo(workdir, build, mkfs, ports, jpeg_path)

        copy2 = os.path.join(workdir, "vars2.fd")
        shutil.copyfile(variables, copy2)
        machine = Machine(esp, code, copy2, workdir)
        try:
            banner2 = machine.open(args.timeout)
        except MachineError as e:
            print(f"uefi-photo-smoke: {e}", file=sys.stderr)
            machine.close()
            return 1
        if args.verbose:
            print(banner2)

        machine.send("exec /bin/wm --empty")
        if not machine.wait_for("wm: the desktop is up", args.timeout):
            expect("wm desktop up", False, machine.transcript[-400:])
            machine.close()
            print(f"uefi-photo-smoke: {len(checks)-failures} of {len(checks)} checks held")
            return 1
        time.sleep(1.5)
        machine.sendkey("alt-t")
        if not machine.wait_for("wm: window term", 20.0):
            expect("terminal spawned", False, machine.transcript[-400:])
            machine.close()
            print(f"uefi-photo-smoke: {len(checks)-failures} of {len(checks)} checks held")
            return 1
        time.sleep(1.0)
        machine.type_text("photo /etc/photo.jpg")
        machine.sendkey("ret")
        if not machine.wait_for("photo: frame presented", 120.0):
            expect("photo produced timing line", False, machine.transcript[-400:])
            machine.close()
            print(f"uefi-photo-smoke: {len(checks)-failures} of {len(checks)} checks held")
            return 1
        time.sleep(0.5)
        pic = machine.screenshot("photo.ppm")
        machine.sendkey("q")
        time.sleep(1.0)

        expect("screendump captured", pic is not None)
        if pic is not None:
            expect("screen size matches", pic.width == screen_w and pic.height == screen_h,
                   f"{pic.width}x{pic.height}")
            # not blank
            first = pic.pixel(0, 0)
            all_same = all(pic.pixel(x, y) == first
                           for y in range(0, pic.height, 17) for x in range(0, pic.width, 17))
            expect("frame not blank", not all_same, f"uniform {first}" if all_same else "")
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
                ok = diff <= 40.0
                expect(f"quadrant avg near {expected}", ok,
                       f"avg={tuple(round(v,1) for v in avg)} maxdiff={diff:.1f}")

        for line in machine.transcript.splitlines():
            if line.startswith("photo: "):
                print(f"  info {line.strip()}")
        machine.close()

        # The scaled gate: a picture larger than the screen (downscale) and one
        # smaller than the screen. Both must decode, present without EFAULT, and
        # fill the screen with the right quadrants. This catches the conversion
        # writing past the present buffer on 32 bpp panels (1920x1080 GOP).
        scaled = [
            ("big", min(screen_w * 2, 2560), min(screen_h * 2, 1600)),
            ("small", max(screen_w // 5, 256), max(screen_h // 5, 160)),
        ]
        for label, iw, ih in scaled:
            spath = os.path.join(workdir, f"{label}.jpg")
            make_test_jpeg(spath, iw, ih)
            m = max(8, min(iw, ih) // 20)
            mx, my = iw // 2, ih // 2
            colors = {"tl": (220, 40, 40), "tr": (40, 200, 40), "bl": (40, 60, 220), "br": (230, 230, 230)}
            ssamples = [
                ((m, m, mx - m, my - m), colors["tl"]),
                ((mx + m, m, iw - m, my - m), colors["tr"]),
                ((m, my + m, mx - m, ih - m), colors["bl"]),
                ((mx + m, my + m, iw - m, ih - m), colors["br"]),
            ]

            sesp = os.path.join(workdir, f"esp-{label}.img")
            sdisk = os.path.join(workdir, f"disk-{label}.img")
            from x86_image import build_image
            rc = build_image(sdisk, build, mkfs, 16, fs="mfs", data_mb=0,
                             extra=["--file", f"/etc/{label}.jpg={spath}"],
                             ports=ports if os.path.isdir(ports) else None)
            if rc != 0:
                expect(f"{label} image built", False, "build_image failed")
                continue
            cmd = [sys.executable, os.path.join(ROOT, "tools", "uefi_esp.py"),
                   "--image", sesp, "--build", build, "--disk", sdisk]
            r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if r.returncode != 0:
                expect(f"{label} esp built", False, r.stdout[-200:])
                continue
            scopy = os.path.join(workdir, f"vars-{label}.fd")
            shutil.copyfile(variables, scopy)
            sm = Machine(sesp, code, scopy, workdir)
            try:
                sm.open(args.timeout)
            except MachineError as e:
                expect(f"{label} boots", False, str(e))
                sm.close()
                continue
            sm.send("exec /bin/wm --empty")
            if not sm.wait_for("wm: the desktop is up", args.timeout):
                expect(f"{label} wm up", False, sm.transcript[-300:])
                sm.close()
                continue
            time.sleep(1.5)
            sm.sendkey("alt-t")
            sm.wait_for("wm: window term", 20.0)
            time.sleep(1.0)
            sm.type_text(f"photo /etc/{label}.jpg")
            sm.sendkey("ret")
            got = sm.wait_for("photo: frame presented", 120.0)
            expect(f"{label} photo line", got, sm.transcript[-300:] if not got else "")
            spic = None
            for _ in range(3):
                spic = sm.screenshot(f"{label}.ppm")
                if spic is not None:
                    break
                time.sleep(0.5)
            sm.sendkey("q")
            time.sleep(1.0)
            no_efault = "EFAULT" not in sm.transcript and "not memory it owns" not in sm.transcript
            expect(f"{label} no EFAULT", no_efault, sm.transcript[-300:] if not no_efault else "")
            expect(f"{label} screendump", spic is not None)
            if spic is not None:
                expect(f"{label} screen size", spic.width == screen_w and spic.height == screen_h,
                       f"{spic.width}x{spic.height}")
                first = spic.pixel(0, 0)
                all_same = all(spic.pixel(x, y) == first
                               for y in range(0, spic.height, 17)
                               for x in range(0, spic.width, 17))
                expect(f"{label} not blank", not all_same)
                win_h = spic.height - 24
                fw, fh = iw, ih
                if fw > spic.width or fh > win_h:
                    sw2 = spic.width
                    sh2 = fh * sw2 // fw
                    if sh2 > win_h:
                        sh2 = win_h
                        sw2 = fw * sh2 // fh
                    fw, fh = sw2, sh2
                ox = (spic.width - fw) // 2
                oy = (win_h - fh) // 2
                for (x0, y0, x1, y1), expected in ssamples:
                    sx0 = ox + x0 * fw // iw
                    sx1 = ox + x1 * fw // iw
                    sy0 = oy + y0 * fh // ih
                    sy1 = oy + y1 * fh // ih
                    avg = spic.avg(sx0, sy0, sx1, sy1)
                    diff = max(abs(avg[i] - expected[i]) for i in range(3))
                    ok = diff <= 40.0
                    expect(f"{label} quadrant near {expected}", ok,
                           f"avg={tuple(round(v,1) for v in avg)} maxdiff={diff:.1f}")
            for line in sm.transcript.splitlines():
                if line.startswith("photo: "):
                    print(f"  info {line.strip()}")
            sm.close()

    print(f"uefi-photo-smoke: {len(checks) - failures} of {len(checks)} checks held")
    if failures == 0:
        print("RESULT: PASS")
        return 0
    print("RESULT: FAIL")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
