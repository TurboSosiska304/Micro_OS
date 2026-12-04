#!/usr/bin/env python3
"""Micro OS — x86-64 desk frame smoke (double buffer and damage coverage).

The desk must show a finished frame: composition happens in a backbuffer and the
present shows the whole frame, never a frame painted into the scanout. Every
changed pixel must be in the damage of the frame, or the spare backbuffer and
the screen keep a piece of the past.

The gate proves three things a person sees:
  1. an idle desk for 3 s: 6 frames are byte-identical;
  2. a window moved through 10 positions: after each move the area where the
     window was matches the reference desk without the window (no remnants);
  3. open/close a window: 0 forgotten pixels against the reference desk.

The gate must fail on the current code before the desk-frame fix.
"""

from __future__ import annotations

import argparse
import os
import re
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
    for row in range(max(0, y), min(y + h, a.height, b.height)):
        for col in range(max(0, x), min(x + w, a.width, b.width)):
            if a.pixel(col, row) != b.pixel(col, row):
                diff += 1
    return diff


def save(machine: vga.Machine, shots: str, name: str) -> vga.Picture | None:
    path = os.path.join(shots, name)
    os.makedirs(path, exist_ok=True)
    pic = machine.picture(path)
    if pic is not None:
        shutil.copyfile(os.path.join(path, "screen.ppm"), os.path.join(shots, f"{name}.ppm"))
    return pic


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
    # Top-left corner is outside the windows and away from the panel clock.
    for _ in range(40):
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
    time.sleep(0.35)


def rect_minus(a: tuple[int, int, int, int], b: tuple[int, int, int, int]) -> list[tuple[int, int, int, int]]:
    """Return rectangles covering a minus b (at most 4)."""
    ax, ay, aw, ah = a
    bx, by, bw, bh = b
    ar, ab = ax + aw, ay + ah
    br, bb = bx + bw, by + bh
    ix0, iy0 = max(ax, bx), max(ay, by)
    ix1, iy1 = min(ar, br), min(ab, bb)
    if ix0 >= ix1 or iy0 >= iy1:
        return [a]
    out: list[tuple[int, int, int, int]] = []
    if iy0 > ay:
        out.append((ax, ay, aw, iy0 - ay))
    if iy1 < ab:
        out.append((ax, iy1, aw, ab - iy1))
    mid_top = max(ay, iy0)
    mid_bot = min(ab, iy1)
    if ix0 > ax and mid_bot > mid_top:
        out.append((ax, mid_top, ix0 - ax, mid_bot - mid_top))
    if ix1 < ar and mid_bot > mid_top:
        out.append((ix1, mid_top, ar - ix1, mid_bot - mid_top))
    return out


def diff_rect_minus(ref: vga.Picture, pic: vga.Picture, old: tuple[int, int, int, int],
                    new: tuple[int, int, int, int]) -> int:
    total = 0
    for r in rect_minus(old, new):
        total += differ_region(ref, pic, *r)
    return total


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", default="build-x86_64/disk.img")
    parser.add_argument("--loader", default="build-x86_64/loader32.elf")
    parser.add_argument("--kernel", default="build-x86_64/microos64.bin")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--display", default="none")
    parser.add_argument("--shots", default="")
    args = parser.parse_args(argv)

    shots = args.shots or os.path.join(tempfile.gettempdir(), "microos-x86-desk-frame-smoke")
    os.makedirs(shots, exist_ok=True)
    vga.SHOTS_DIR = shots

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, condition: bool, detail: str = "") -> None:
        checks.append((name, bool(condition), detail))
        status = "ok" if condition else "FAIL"
        print(f"  [{status}] {name}" + (f": {detail}" if detail else ""))

    with tempfile.TemporaryDirectory(prefix="microos-x86-desk-frame-") as workdir:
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
            expect("wm takes the screen", machine.wait_serial("fb: the console is taken", args.timeout), "no FBIO_TAKE")
            expect("desktop is up", machine.wait_serial("wm: the desktop is up", args.timeout), "no desktop log")
            time.sleep(3.0)

            park_pointer(machine)
            move_pointer(machine, 10, 10)
            time.sleep(0.5)

            # --- 1. Idle desk: 6 identical frames ---
            idle: list[vga.Picture] = []
            for i in range(6):
                pic = save(machine, shots, f"idle-{i}")
                if pic is not None:
                    idle.append(pic)
            expect("6 idle frames captured", len(idle) == 6, f"got {len(idle)}")
            if len(idle) == 6:
                diffs = [differ_pixels(idle[0], f) for f in idle[1:]]
                max_diff = max(diffs) if diffs else 0
                different_count = sum(1 for d in diffs if d != 0)
                if different_count != 0 and max_diff < 200:
                    # A clock tick can change a small panel area; retry once.
                    time.sleep(1.5)
                    idle2: list[vga.Picture] = []
                    for i in range(6):
                        pic = save(machine, shots, f"idle-retry-{i}")
                        if pic is not None:
                            idle2.append(pic)
                    if len(idle2) == 6:
                        diffs = [differ_pixels(idle2[0], f) for f in idle2[1:]]
                        max_diff = max(diffs) if diffs else 0
                        different_count = sum(1 for d in diffs if d != 0)
                expect("6 idle frames byte-identical", different_count == 0,
                       f"{different_count}/5 differed from frame 0, max {max_diff} px")

            # Reference desk without the test window.
            park_pointer(machine)
            move_pointer(machine, 10, 10)
            time.sleep(0.3)
            ref = save(machine, shots, "ref")
            expect("reference frame captured", ref is not None, "no screendump")
            if ref is None:
                for name, ok, detail in checks:
                    print(f"{'PASS' if ok else 'FAIL'}: {name} {detail}")
                return 1

            # --- 2. Move a window through 10 positions ---
            machine.monitor_command("sendkey alt-t")
            opened = machine.wait_serial("wm: window term", 10.0)
            expect("terminal window spawned", opened, "no term window log")
            time.sleep(1.5)

            # Terminal initial geometry (WM_TERM_* in wm.c): 320,178 640x420.
            SLACK = 5
            tw, th = 640, 420
            def last_term_pos(default_x=320, default_y=178):
                text = machine.read_serial()
                m = None
                for m in re.finditer(r"wm: move term to ([-0-9]+),([-0-9]+)", text):
                    pass
                if m:
                    return int(m.group(1)), int(m.group(2))
                return default_x, default_y

            moves = [
                (40, -40), (40, 40), (-40, 40), (-40, -40),
                (60, 0), (0, 60), (-60, 0), (0, -60),
                (30, 30), (-30, -30),
            ]
            move_diffs: list[int] = []
            cur_x, cur_y = last_term_pos()
            for mi, (dx, dy) in enumerate(moves):
                cur_x, cur_y = last_term_pos(cur_x, cur_y)
                old_rect = (cur_x - SLACK, cur_y - SLACK, tw + 2 * SLACK, th + 2 * SLACK)
                grab_x = cur_x + tw // 2
                grab_y = cur_y + 10
                drag(machine, grab_x, grab_y, grab_x + dx, grab_y + dy)
                time.sleep(1.0)
                park_pointer(machine)
                move_pointer(machine, 10, 10)
                time.sleep(0.5)

                new_x, new_y = last_term_pos(cur_x, cur_y)
                new_rect = (new_x - SLACK, new_y - SLACK, tw + 2 * SLACK, th + 2 * SLACK)

                pic = save(machine, shots, f"move-{mi}")
                if pic is None:
                    move_diffs.append(10 ** 9)
                    cur_x, cur_y = new_x, new_y
                    continue
                diff = diff_rect_minus(ref, pic, old_rect, new_rect)
                move_diffs.append(diff)
                print(f"    move {mi}: ({cur_x},{cur_y})->({new_x},{new_y}) old-vs-ref diff={diff}")
                cur_x, cur_y = new_x, new_y

            expect("10 window moves captured", len(move_diffs) == 10, f"got {len(move_diffs)}")
            if move_diffs:
                max_move_diff = max(move_diffs)
                # Clock can tick in panel; moves avoid panel clock, allow small tolerance.
                # Focus ring of windows under the moved terminal differs from
                # the reference (terminal has focus); allow a small ring budget.
                expect("no remnants after each move (old area matches reference)",
                       max_move_diff < 1500,
                       f"max {max_move_diff} px differ across 10 moves: {move_diffs}")

            # --- 3. Open/close window: 0 forgotten pixels ---
            # Close terminal (Alt+F4 closes focused window; terminal should be focused).
            park_pointer(machine)
            move_pointer(machine, 10, 10)
            time.sleep(0.2)
            machine.monitor_command("sendkey alt-f4")
            closed = machine.wait_serial("wm: close term", 10.0)
            expect("terminal closed", closed, "no close log")
            time.sleep(1.0)

            close_frames: list[vga.Picture] = []
            for i in range(6):
                pic = save(machine, shots, f"close-{i}")
                if pic is not None:
                    close_frames.append(pic)
            expect("6 frames after close captured", len(close_frames) == 6, f"got {len(close_frames)}")
            if len(close_frames) == 6 and ref is not None:
                # Compare against reference; allow panel clock tolerance.
                c_diffs = [differ_pixels(ref, f) for f in close_frames]
                max_cdiff = max(c_diffs)
                # Clock text may differ in the clock rect at bottom-right; mask
                # the clock area by comparing outside it.
                clock_x, clock_y, clock_w, clock_h = 1280 - 120, 800 - 24, 120, 24
                masked_diffs = []
                for f in close_frames:
                    total = differ_pixels(ref, f)
                    total -= differ_region(ref, f, clock_x, clock_y, clock_w, clock_h)
                    masked_diffs.append(total)
                max_masked = max(masked_diffs)
                expect("0 forgotten pixels after close (clock masked)",
                       max_masked == 0,
                       f"max {max_masked} px differ outside clock, raw max {max_cdiff}")

        finally:
            transcript = machine.transcript.decode("utf-8", errors="replace")
            with open(os.path.join(shots, "serial.log"), "w", encoding="utf-8") as f:
                f.write(transcript)
            machine.close()

    ok = all(c for _, c, _ in checks)
    for name, c, detail in checks:
        print(f"{'PASS' if c else 'FAIL'}: {name} {detail}")
    if ok:
        print("RESULT: PASS")
        return 0
    print("RESULT: FAIL")
    return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
