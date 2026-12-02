#!/usr/bin/env python3
"""Micro OS — x86-64 wm idle smoke (flip-stale).

Boot the desktop, wait for it to settle, then take 6 screendumps in a row with
nothing touched. On an idle desk every frame must be byte-identical: a GGTT slot
that holds stale content, a plane that flips to it, or a present that refuses and
falls back to a copy that the plane does not read is a failure, and the gate
reports how many pixels differed between the frames.

Then the gate moves the pointer and proves the frames change (the mouse works),
and opens/closes a window and proves the desk goes stable again after 0.5 s.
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
    # 3 bytes per pixel
    for i in range(0, len(pa), 3):
        if pa[i] != pb[i] or pa[i + 1] != pb[i + 1] or pa[i + 2] != pb[i + 2]:
            diff += 1
    return diff


def take_picture(machine: vga.Machine, shots: str, name: str) -> vga.Picture | None:
    path = os.path.join(shots, name)
    os.makedirs(path, exist_ok=True)
    return machine.picture(path)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", default="build-x86_64/disk.img")
    parser.add_argument("--loader", default="build-x86_64/loader32.elf")
    parser.add_argument("--kernel", default="build-x86_64/microos64.bin")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--display", default="none")
    parser.add_argument("--shots", default="")
    args = parser.parse_args(argv)

    shots = args.shots or os.path.join(tempfile.gettempdir(), "microos-wm-idle-smoke")
    os.makedirs(shots, exist_ok=True)
    vga.SHOTS_DIR = shots

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, condition: bool, detail: str = "") -> None:
        checks.append((name, bool(condition), detail))
        status = "ok" if condition else "FAIL"
        print(f"  [{status}] {name}" + (f": {detail}" if detail else ""))

    with tempfile.TemporaryDirectory(prefix="microos-x86-wm-idle-") as workdir:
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
            expect(
                "wm takes the screen",
                machine.wait_serial("fb: the console is taken", args.timeout),
                "no FBIO_TAKE",
            )
            expect(
                "wm desktop is up",
                machine.wait_serial("wm: the desktop is up", args.timeout),
                "no desktop log",
            )

            # Let the first frame settle and the clock move away from the
            # second boundary so the 6 quick screendumps land in one tick.
            time.sleep(3.0)

            frames: list[vga.Picture] = []
            for i in range(6):
                pic = take_picture(machine, shots, f"idle-{i}")
                if pic is None:
                    expect(f"idle frame {i} captured", False, "no screendump")
                else:
                    frames.append(pic)
                # As fast as the monitor allows; no extra sleep.

            expect("6 idle frames captured", len(frames) == 6, f"got {len(frames)}")

            if len(frames) == 6:
                base = frames[0]
                diffs = [differ_pixels(base, f) for f in frames[1:]]
                max_diff = max(diffs) if diffs else 0
                different_count = sum(1 for d in diffs if d != 0)
                expect(
                    "all 6 idle frames byte-identical",
                    different_count == 0,
                    f"{different_count}/5 frames differed from frame 0, max {max_diff} px",
                )
                for i, d in enumerate(diffs, 1):
                    if d != 0:
                        print(f"    frame 0 vs {i}: {d} pixels differ")

            # Move the mouse — frames must change.
            before_move = take_picture(machine, shots, "before-move")
            for _ in range(5):
                machine.monitor_command("mouse_move 30 20")
                time.sleep(0.05)
            time.sleep(0.3)
            after_move = take_picture(machine, shots, "after-move")
            if before_move is not None and after_move is not None:
                moved = differ_pixels(before_move, after_move)
                expect("mouse move changes the frame", moved > 0, f"{moved} px differ")
            else:
                expect("mouse move captures", False, "missing screendump")

            # Open a window (Alt+T spawns a terminal), let it settle, then close.
            # The reference is the clean desk before the window; after close and
            # 1 s of rest the frame must be identical to it modulo the clock.
            pre_open = take_picture(machine, shots, "pre-open")
            machine.monitor_command("sendkey alt-t")
            time.sleep(2.0)
            after_open = take_picture(machine, shots, "after-open")
            machine.monitor_command("sendkey alt-f4")
            time.sleep(1.0)
            stable: list[vga.Picture] = []
            for i in range(6):
                pic = take_picture(machine, shots, f"after-close-{i}")
                if pic is not None:
                    stable.append(pic)
            if after_open is not None and len(stable) == 6 and pre_open is not None:
                changed_after_open = differ_pixels(pre_open, after_open)
                expect(
                    "open window changes the frame",
                    changed_after_open > 0,
                    f"{changed_after_open} px differ",
                )
                sdiffs = [differ_pixels(stable[0], f) for f in stable[1:]]
                max_sdiff = max(sdiffs) if sdiffs else 0
                # The panel clock may tick between screendumps; a real stale-block
                # bug shows as large regions, not a few clock pixels.
                expect(
                    "6 frames stable 1s after close (clock-tolerant)",
                    max_sdiff < 500,
                    f"max {max_sdiff} px differed from frame 0",
                )
                ref_diff = differ_pixels(pre_open, stable[0])
                # The clock may tick across the open/close; allow a small panel
                # area. Stale blocks of a past frame are much larger.
                expect(
                    "no blocks of past frame after close (vs pre-open reference)",
                    ref_diff < 5000,
                    f"{ref_diff} px differ from pre-open reference",
                )
            else:
                expect(
                    "open/close captures",
                    False,
                    f"open={after_open is not None} stable={len(stable)} pre={pre_open is not None}",
                )
        finally:
            transcript = machine.transcript.decode("utf-8", errors="replace")
            with open(os.path.join(shots, "serial.log"), "w", encoding="utf-8") as f:
                f.write(transcript)
            machine.close()

    ok = all(c for _, c, _ in checks)
    for name, c, detail in checks:
        print(f"{'PASS' if c else 'FAIL'}: {name} {detail}")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
