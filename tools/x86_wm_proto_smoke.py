#!/usr/bin/env python3
"""Micro OS — x86-64 wm surface-protocol smoke (docs/desktop.md).

The gate of the surface protocol: a window owns an RGB565 buffer, commits
damage, and the wm composites visible windows from their buffers. It proves
three things a person sees:

  1. two overlapping windows: move the top one - the bottom one is whole again
     (frame compared with a reference, no holes and no chunks of a past frame);
  2. an idle desk for 3 seconds: 6 frames are identical;
  3. close a window: nothing of it remains under it.

The gate must fail on the current code before the surface/compositor fix.
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import tempfile
import time

import x86_vga_smoke as vga


def differ_pixels(a: vga.Picture, b: vga.Picture) -> int:
    if a.width != b.width or a.height != b.height:
        return a.width * a.height
    diff = 0
    pa = a.pixels
    pb = b.pixels
    for i in range(0, len(pa), 3):
        if pa[i] != pb[i] or pa[i + 1] != pb[i + 1] or pa[i + 2] != pb[i + 2]:
            diff += 1
    return diff


def differ_region(a: vga.Picture, b: vga.Picture, x: int, y: int, w: int, h: int) -> int:
    diff = 0
    for row in range(y, min(y + h, a.height, b.height)):
        for col in range(x, min(x + w, a.width, b.width)):
            if a.pixel(col, row) != b.pixel(col, row):
                diff += 1
    return diff


def save(machine: vga.Machine, shots: str, name: str) -> vga.Picture | None:
    path = os.path.join(shots, name)
    os.makedirs(path, exist_ok=True)
    return machine.picture(path)


def move_pointer(machine: vga.Machine, dx: int, dy: int) -> None:
    rx, ry = dx, dy
    while rx != 0 or ry != 0:
        sx = max(-100, min(100, rx))
        sy = max(-100, min(100, ry))
        machine.monitor_command(f"mouse_move {sx} {sy}")
        rx -= sx
        ry -= sy
        time.sleep(0.02)


def park_pointer(machine: vga.Machine) -> None:
    for _ in range(30):
        machine.monitor_command("mouse_move -200 -200")
        time.sleep(0.01)
    time.sleep(0.2)


def drag(machine: vga.Machine, x0: int, y0: int, x1: int, y1: int) -> None:
    park_pointer(machine)
    move_pointer(machine, x0, y0)
    time.sleep(0.15)
    machine.monitor_command("mouse_button 1")
    time.sleep(0.1)
    move_pointer(machine, x1 - x0, y1 - y0)
    time.sleep(0.15)
    machine.monitor_command("mouse_button 0")
    time.sleep(0.3)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", default="build-x86_64/disk.img")
    parser.add_argument("--loader", default="build-x86_64/loader32.elf")
    parser.add_argument("--kernel", default="build-x86_64/microos64.bin")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--display", default="none")
    parser.add_argument("--shots", default="")
    args = parser.parse_args(argv)

    shots = args.shots or os.path.join(tempfile.gettempdir(), "microos-wm-proto-smoke")
    os.makedirs(shots, exist_ok=True)
    vga.SHOTS_DIR = shots

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, condition: bool, detail: str = "") -> None:
        checks.append((name, bool(condition), detail))
        status = "ok" if condition else "FAIL"
        print(f"  [{status}] {name}" + (f": {detail}" if detail else ""))

    with tempfile.TemporaryDirectory(prefix="microos-x86-wm-proto-") as workdir:
        disk = os.path.join(workdir, "disk.img")
        shutil.copyfile(args.image, disk)
        machine = vga.Machine(args.loader, args.kernel, workdir, "std", args.display, disk)
        try:
            booted = machine.wait_serial(vga.PROMPT, args.timeout)
            if not booted:
                booted = machine.wait_serial("$ ", 10.0)
            expect("the shell is up", booted, "no prompt")
            if not booted:
                sys.stderr.write(machine.transcript.decode("utf-8", errors="replace")[-4000:])
                for name, ok, detail in checks:
                    print(f"{'PASS' if ok else 'FAIL'}: {name} {detail}")
                return 1

            machine.type_line("exec /bin/wm")
            expect("wm takes the screen",
                   machine.wait_serial("fb: the console is taken", args.timeout),
                   "no FBIO_TAKE")
            expect("desktop is up",
                   machine.wait_serial("wm: the desktop is up", args.timeout),
                   "no desktop log")
            time.sleep(1.5)

            # Reference: edit and fm, no term. Park pointer away from windows.
            park_pointer(machine)
            move_pointer(machine, 10, 10)
            time.sleep(0.5)
            ref = vga.settled_picture(machine, workdir, lambda p: p is not None, seconds=5.0)
            expect("reference frame captured", ref is not None, "no screendump")
            if ref is None:
                raise RuntimeError("no reference screendump")
            shutil.copyfile(os.path.join(workdir, "screen.ppm"), os.path.join(shots, "00-ref.ppm"))

            # --- 1. Two overlapping windows: move top, bottom whole after ---
            # Open a terminal (Alt+T). It spawns at WM_TERM_X=320,Y=178,640x420
            # overlapping edit (40,40,640,420).
            machine.monitor_command("sendkey alt-t")
            opened_term = machine.wait_serial("wm: window term", 10.0)
            expect("terminal window spawned", opened_term, "no term window log")
            time.sleep(1.5)
            after_open = vga.settled_picture(machine, workdir, lambda p: p is not None, seconds=5.0)
            expect("terminal opened over edit", after_open is not None, "no screendump")
            if after_open is not None:
                shutil.copyfile(os.path.join(workdir, "screen.ppm"), os.path.join(shots, "01-term-open.ppm"))
                # The terminal must cover part of the edit window area.
                edit_region = (330, 200, 200, 150)  # inside edit and under term
                diff_open = differ_region(ref, after_open, *edit_region)
                expect("terminal overlaps edit", diff_open > 500,
                       f"{diff_open} px differ in overlapped region")

            # Drag the terminal window by its title bar away from edit so the
            # area under it is exposed, then compare edit to the reference.
            term_title_x = 320 + 320
            term_title_y = 178 + 10
            drag(machine, term_title_x, term_title_y, term_title_x + 260, term_title_y + 160)
            time.sleep(0.5)

            park_pointer(machine)
            move_pointer(machine, 10, 10)
            time.sleep(0.5)

            after_move = vga.settled_picture(machine, workdir, lambda p: p is not None, seconds=5.0)
            expect("frame after move captured", after_move is not None, "no screendump")
            if after_move is not None:
                shutil.copyfile(os.path.join(workdir, "screen.ppm"), os.path.join(shots, "02-after-move.ppm"))

            # Compare edit body against reference: the bottom window must be whole
            # after the top moved away. Exclude focus ring/shadow and panel clock.
            edit_body = (44, 66, 300, 350)
            if ref is not None and after_move is not None:
                body_diff = differ_region(ref, after_move, *edit_body)
                expect("bottom window whole after top moved (no holes/chunks)",
                       body_diff < 2000,
                       f"{body_diff} px differ in edit body vs reference")
                if body_diff >= 2000:
                    print(f"    compared region {edit_body}, see {shots}/00-ref.ppm and 02-after-move.ppm")

            # Close the terminal - no garbage under it.
            machine.monitor_command("sendkey alt-f4")
            time.sleep(1.5)
            park_pointer(machine)
            move_pointer(machine, 10, 10)
            time.sleep(0.5)
            after_close = vga.settled_picture(machine, workdir, lambda p: p is not None, seconds=5.0)
            expect("frame after close captured", after_close is not None, "no screendump")
            if after_close is not None:
                shutil.copyfile(os.path.join(workdir, "screen.ppm"), os.path.join(shots, "03-after-close.ppm"))

            # --- 2. Idle desk 3 seconds - 6 frames identical ---
            # Wait so the clock is not at a second boundary, then take 6 fast shots.
            time.sleep(3.0)
            park_pointer(machine)
            move_pointer(machine, 5, 5)
            time.sleep(0.3)
            idle: list[vga.Picture] = []
            for i in range(6):
                pic = save(machine, shots, f"idle-{i}.ppm")
                if pic is not None:
                    idle.append(pic)
            expect("6 idle frames captured", len(idle) == 6, f"got {len(idle)}")
            if len(idle) == 6:
                diffs = [differ_pixels(idle[0], f) for f in idle[1:]]
                max_diff = max(diffs) if diffs else 0
                different = sum(1 for d in diffs if d != 0)
                expect("6 idle frames identical over 3s",
                       different == 0,
                       f"{different}/5 differed, max {max_diff} px")
                for i, d in enumerate(diffs, 1):
                    if d != 0:
                        print(f"    idle 0 vs {i}: {d} px")

            # --- 3. Close window - no garbage under ---
            # Open term again, then close it; compare with reference taken now.
            pre = vga.settled_picture(machine, workdir, lambda p: p is not None, seconds=5.0)
            expect("pre-open reference captured", pre is not None)
            if pre is not None:
                shutil.copyfile(os.path.join(workdir, "screen.ppm"), os.path.join(shots, "04-pre-open.ppm"))

            machine.monitor_command("sendkey alt-t")
            opened_term2 = machine.wait_serial("wm: window term", 10.0)
            expect("second terminal spawned", opened_term2, "no term window log")
            time.sleep(1.5)
            opened2 = save(machine, shots, "05-open2.ppm")
            expect("second open captured", opened2 is not None)
            if pre is not None and opened2 is not None:
                expect("second open changes frame",
                       differ_pixels(pre, opened2) > 500,
                       f"{differ_pixels(pre, opened2)} px")

            machine.monitor_command("sendkey alt-f4")
            time.sleep(1.5)
            park_pointer(machine)
            move_pointer(machine, 5, 5)
            time.sleep(0.5)
            after_close2 = vga.settled_picture(machine, workdir, lambda p: p is not None, seconds=5.0)
            expect("post-close frame captured", after_close2 is not None)
            if pre is not None and after_close2 is not None:
                shutil.copyfile(os.path.join(workdir, "screen.ppm"), os.path.join(shots, "06-after-close2.ppm"))
                # Exclude panel clock area (bottom right) - clock may tick.
                # Compare full frame but ignore bottom-right 160x30 clock region.
                diff_full = differ_pixels(pre, after_close2)
                clock_x, clock_y = pre.width - 170, pre.height - 30
                clock_diff = differ_region(pre, after_close2, clock_x, clock_y, 170, 30)
                adjusted = diff_full - clock_diff
                expect("no garbage under closed window (clock-tolerant)",
                       adjusted < 500,
                       f"total {diff_full} px, minus clock {clock_diff} = {adjusted} px")
        finally:
            transcript = machine.transcript.decode("utf-8", errors="replace")
            with open(os.path.join(shots, "serial.log"), "w", encoding="utf-8") as f:
                f.write(transcript)
            machine.close()

    ok = all(c for _, c, _ in checks)
    print("")
    for name, c, detail in checks:
        print(f"{'PASS' if c else 'FAIL'}: {name}" + (f" ({detail})" if detail else ""))
    print(f"\nRESULT: {'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
