#!/usr/bin/env python3
"""Micro OS — x86-64 wm damage smoke (docs/desktop.md).

Boot the desktop, move the pointer to five positions and prove that the old
cursor is gone: every screendump has exactly one cursor tip at the expected
position. It also reads the frame meter from the serial log and fails when the
worst present is slower than 50 ms.

The gate is headless and works with the default 16bpp QEMU card; it also works
on a 1920x1080 UEFI boot when the machine gives it one.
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


CURSOR_INK = vga.WM_CURSOR_RGB
CURSOR_EDGE = vga.WM_CURSOR_EDGE_RGB


def is_cursor_tip(picture: vga.Picture, x: int, y: int) -> bool:
    """The tip of the arrow: white ink, edge above, left and right."""
    w = picture.width
    h = picture.height
    if x < 1 or y < 1 or x + 1 >= w or y >= h:
        return False
    return (
        picture.pixel(x, y) == CURSOR_INK
        and picture.pixel(x, y - 1) == CURSOR_EDGE
        and picture.pixel(x - 1, y) == CURSOR_EDGE
        and picture.pixel(x + 1, y) == CURSOR_EDGE
        and picture.pixel(x, y + 1) == CURSOR_INK
        and picture.pixel(x + 1, y + 1) == CURSOR_INK
    )


def find_cursor_tips(picture: vga.Picture) -> list[tuple[int, int]]:
    tips: list[tuple[int, int]] = []
    for y in range(1, picture.height):
        for x in range(1, picture.width - 1):
            if is_cursor_tip(picture, x, y):
                tips.append((x, y))
    return tips


def parse_present_ns(transcript: str) -> tuple[int | None, int | None, int | None]:
    """Return (first_frame_ns, worst_present_ns, present_calls) from the wm log."""
    first = None
    worst = None
    calls = None
    m = re.search(r"wm: the first frame took (\d+) ns by TSC", transcript)
    if m:
        first = int(m.group(1))
    m = re.search(r"wm: present: (\d+) calls, (\d+) ns total, (\d+) ns at the worst", transcript)
    if m:
        calls = int(m.group(1))
        worst = int(m.group(3))
    return first, worst, calls


def move_pointer(machine: vga.Machine, dx: int, dy: int) -> None:
    """Send relative mouse movement in small monitor steps."""
    remaining_x = dx
    remaining_y = dy
    while remaining_x != 0 or remaining_y != 0:
        step_x = max(-100, min(100, remaining_x))
        step_y = max(-100, min(100, remaining_y))
        machine.monitor_command(f"mouse_move {step_x} {step_y}")
        remaining_x -= step_x
        remaining_y -= step_y
        time.sleep(0.02)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", default="build-x86_64/disk.img")
    parser.add_argument("--loader", default="build-x86_64/loader32.elf")
    parser.add_argument("--kernel", default="build-x86_64/microos64.bin")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--display", default="none")
    parser.add_argument("--shots", default="")
    args = parser.parse_args(argv)

    shots = args.shots or os.path.join(tempfile.gettempdir(), "microos-wm-damage-smoke")
    os.makedirs(shots, exist_ok=True)
    vga.SHOTS_DIR = shots

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, condition: bool, detail: str = "") -> None:
        checks.append((name, bool(condition), detail))

    with tempfile.TemporaryDirectory(prefix="microos-x86-wm-damage-") as workdir:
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
                raise RuntimeError("no shell")

            machine.type_line("exec /bin/wm")
            expect(
                "wm takes the screen",
                machine.wait_serial("fb: the console is taken", args.timeout),
                "no FBIO_TAKE",
            )
            expect(
                "desktop is up",
                machine.wait_serial("wm: the desktop is up", args.timeout),
                "desktop never started",
            )

            # Let the first frame settle and capture the desktop with its
            # default windows in place.
            time.sleep(1.0)
            picture = vga.settled_picture(machine, workdir, lambda seen: True, seconds=5.0)
            expect("desktop picture is drawn", picture is not None, "no screendump")
            if picture is None:
                raise RuntimeError("no screendump")

            shutil.copyfile(os.path.join(workdir, "screen.ppm"), os.path.join(shots, "00-desktop.ppm"))
            width = picture.width
            height = picture.height

            # The default desktop opens edit and fm; confirm a window title is
            # present where wm places it.
            edit_x = vga.WM_EDIT_RECT[0] + vga.UI_FRAME_PAD
            edit_y = vga.WM_EDIT_RECT[1] + vga.UI_TITLE_Y
            title_ok = picture.text_at(
                edit_x, edit_y, "edit - /doc.txt", vga.EDIT_TITLE_INK_RGB, vga.EDIT_BAR_RGB
            )
            expect("window is in place", title_ok, "edit title not found at expected position")

            # Open another window through the server key (Alt+T).
            machine.monitor_command("sendkey alt-t")
            opened = machine.wait_serial("wm: the desktop is up", 2.0)
            # Alt+T spawns term; wait for a window to appear by giving it time.
            time.sleep(2.0)
            picture_after = vga.settled_picture(machine, workdir, lambda seen: True, seconds=5.0)
            if picture_after is not None:
                shutil.copyfile(
                    os.path.join(workdir, "screen.ppm"), os.path.join(shots, "01-window-open.ppm")
                )
                # The desktop should still have the edit window.
                still_there = picture_after.text_at(
                    edit_x, edit_y, "edit - /doc.txt", vga.EDIT_TITLE_INK_RGB, vga.EDIT_BAR_RGB
                )
                expect("window stays in place after open", still_there, "edit title moved or lost")

            # Move the pointer to five positions. Start by parking it at (0,0)
            # so the expected position is known regardless of earlier motion.
            for _ in range(30):
                machine.monitor_command("mouse_move -200 -200")
                time.sleep(0.01)
            time.sleep(0.3)

            # Positions relative to (0,0) after parking. Keep them inside the
            # screen and away from each other.
            targets = [
                (120, 90),
                (420, 240),
                (width // 2, height // 2),
                (width - 120, height // 3),
                (width // 3, height - 80),
            ]
            cur_x, cur_y = 0, 0
            for idx, (tx, ty) in enumerate(targets):
                tx = max(0, min(width - 12, tx))
                ty = max(0, min(height - 15, ty))
                move_pointer(machine, tx - cur_x, ty - cur_y)
                cur_x, cur_y = tx, ty
                time.sleep(0.35)

                shot = vga.settled_picture(machine, workdir, lambda seen: True, seconds=4.0)
                if shot is None:
                    expect(f"cursor position {idx + 1} screendump", False, "no screendump")
                    continue
                shutil.copyfile(
                    os.path.join(workdir, "screen.ppm"),
                    os.path.join(shots, f"02-cursor-{idx + 1}-{tx}x{ty}.ppm"),
                )

                tips = find_cursor_tips(shot)
                at_target = any(abs(x - tx) <= 1 and abs(y - ty) <= 1 for x, y in tips)
                expect(
                    f"cursor at position {idx + 1} ({tx},{ty})",
                    at_target,
                    f"tips found: {tips[:10]}",
                )
                expect(
                    f"no cursor tail at position {idx + 1}",
                    len(tips) == 1,
                    f"tips found: {tips[:10]}",
                )

            # Ask wm to report its frame meter and collect the numbers.
            machine.monitor_command("sendkey f12")
            time.sleep(0.5)
            machine.monitor_command("sendkey alt-f4")
            # Close windows until desktop exits.
            for _ in range(8):
                machine.monitor_command("sendkey alt-f4")
                time.sleep(0.3)
            machine.wait_serial("wm: the desktop is closed, the screen goes back", 20.0)
            time.sleep(0.5)

            transcript = machine.transcript.decode("utf-8", errors="replace")
            first_ns, worst_present_ns, present_calls = parse_present_ns(transcript)

            if first_ns is not None:
                print(f"  first frame: {first_ns} ns ({first_ns / 1_000_000:.1f} ms)")
            if worst_present_ns is not None:
                print(f"  worst present: {worst_present_ns} ns ({worst_present_ns / 1_000_000:.1f} ms)")
            if present_calls is not None:
                print(f"  present calls: {present_calls}")

            expect("first frame reported", first_ns is not None, "no first frame line in log")
            expect("present stats reported", worst_present_ns is not None, "no present line in log")
            if worst_present_ns is not None:
                expect(
                    "worst present < 50 ms",
                    worst_present_ns < 50_000_000,
                    f"worst present {worst_present_ns} ns",
                )
            if first_ns is not None:
                # The problem states "первый кадр заметно быстрее 716 мс".
                expect(
                    "first frame < 716 ms",
                    first_ns < 716_000_000,
                    f"first frame {first_ns} ns",
                )

        finally:
            machine.close()

    print("Micro OS — x86-64 wm damage smoke")
    print("=" * 60)
    for name, ok, detail in checks:
        print(f"  {' ok ' if ok else 'FAIL'}  {name}")
        if detail and not ok:
            print(f"          {detail}")
    print("=" * 60)
    failed = [c for c in checks if not c[1]]
    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s)")
        return 1
    print(f"OK: {len(checks)} check(s) passed")
    print(f"screenshots: {shots}")
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
