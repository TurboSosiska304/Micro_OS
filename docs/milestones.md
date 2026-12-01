# The milestones: what a person can see, and what proves it

A gate answers "did this change break something" - it is a number that goes red
or green, and on its own it says nothing about the machine being better. A
**milestone** is the other half: a goal big enough that a person notices it,
written so that "done" means something you can see on the screen or do with the
machine, and proven by the gates that carry it.

The rule of both, one sentence: **a gate that cannot fail is not a gate, and a
milestone nobody can see is not a milestone.**

## The shape of an entry

```
### M<n>. <name>  -  done | in work | not started
What a person can see or do: one sentence, from the outside.
Done when: the condition, with a number if it has one.
Proven by: the gates and their numbers; `metal` when the proof is a laptop run.
Closed: the date, the commit.
```

## The milestones

### M1. The machine starts into a desk  -  done
What a person can see or do: turn the laptop on, and the desktop is there -
windows, the file manager, the terminal - without typing a command.
Done when: the desk comes up, `Ctrl+Alt+F1` gives a shell, and a desk that fails
gives the shell instead of a black screen.
Proven by: `x86-wm-session-smoke` 9/9 (desk in 1.0 s, the terminal window, the
fallback line `session: the desk gave the shell back`), `uefi-stick-smoke` 21,
`uefi-smoke` 29; metal: the owner's screen, 1 December.
Closed: 1 December 2026, `338166ef`.

### M2. A photograph on the panel, in the colours of the photograph  -  done
What a person can see or do: `photo /etc/photo.jpg` shows the picture on a
1920x1080 32 bpp panel, with red where red is - on the metal, not only in QEMU.
Done when: the decoder reads the file, the frame goes through the present
contract, and the four quadrants of a test picture land within a few counts of
the source, on 16 bpp and on 32 bpp.
Proven by: `x86-photo-smoke` (1280x800 in 33 ms), `uefi-photo-smoke` 8/8
(1920x1080 in 314 ms), the GOP channel swap fixed in `gop.c`.
Closed: 1 December 2026, `d8b1a15f`.

### M3. The 3D scene is a program, and its frame is deterministic  -  done
What a person can see or do: `/bin/demo3d` draws a rotating textured cube in a
window or on the panel, and the same frame comes out of the same scene.
Done when: the scene is a file in `/bin`, animated, exits on Esc, and frame 0
matches a golden reference on both 1280x800 and the 1920x1080 panel.
Proven by: `x86-3d-smoke` 11/11, `uefi-3d-smoke` 10/10 (9.38 fps at 1920x1080),
the goldens unchanged to the pixel through the rasterizer rewrite.
Closed: 1 December 2026, `c0cd6f40`.

### M4. The network answers before any command, from the shell of the person  -  done
What a person can see or do: boot the machine with a network, and a page is
served, telnet accepts a session, the clock is set - and `mfetch`, `time`,
`dmesg`, `poweroff` work from `/bin/sh`, not only from the kernel's own shell.
Done when: the same proofs hold without `shell=kshell`, and the commands of the
machine are programs.
Proven by: `x86-net-sh-smoke` 7/7, `x86-net-smoke` 147/147, `x86-sh-power-smoke`
8/8, `x86-sh-basics-smoke` 20/20.
Closed: 1 December 2026, `5ff3abdf`.

### M5. The device flips the frame instead of copying it  -  in work
What a person can see or do: a window or a 3D scene updates without the machine
copying a whole frame into a buffer every time.
Done when: a frame presented from the same source maps the GGTT slot **once**,
not once per frame; the metal log has no `present refused`; and the frame rate
on the panel comes back to at least what the copy path gave.
Proven by, so far: the host test of the slot allocator (1 map for 120 frames of
one source, 2 for two alternating buffers), `x86-fb-smoke` 8/8. Metal pending.
Open: the double buffer, which has to come from the program.

### M6. Install the machine on a disk and start from it  -  in work
What a person can see or do: run the installer from the stick, choose a disk,
confirm, and boot the machine from that disk with the files still there.
Done when: `/bin/installer` shows the disks (and refuses the one it booted
from), writes the plan, takes the exact confirmation, installs, and the disk
boots in UEFI with a file that survives a reboot; the loader on the ESP is an
explicit question, never a surprise.
Proven by: `x86-installer-smoke` (in work), `x86_install_smoke`,
`x86_install_boot_smoke`.

### M7. The machine sleeps, keeps the hour, and wakes where it was  -  not started
What a person can see or do: close the lid or say "sleep", open it later, and
the same session and the right time are there, with every committed file whole.
Done when: the criterion of `docs/plan-2.9.md` holds - sleep, wake on the hour
or the lid, the session, the clock and the volume intact.
Proven by: lanes S1-S4 of `docs/plan-2.9.md`; metal only.

### M8. The radio associates and gets a lease  -  not started
What a person can see or do: the laptop - which has no Ethernet at all - joins
the WiFi and reaches the network.
Done when: the 8265 loads its firmware, reaches ALIVE, scans, associates,
installs WPA2-PSK and takes a DHCP lease; every step with a number.
Proven by: W1-W7 of `autopilot/WIFI_LANE.md`; W1-W4 green on the host model,
metal pending, W5-W7 not started.

### M9. The device computes  -  not started
What a person can see or do: a hundred thousand arithmetic operations run on
the GPU in parallel and come back identical to the CPU's answer, faster.
Done when: `gpu: 100000 ops in N us (cpu M ms), Kx, result identical` on the
metal, with N and K reported and the array compared byte for byte.
Proven by: G8 (the ring answers), G9 (the first EU kernel), G10 (the scale) in
`docs/plan-gpu.md`.
