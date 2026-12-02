# The achievements: what a person can see, and what proves it

Three different things, and confusing them is the defect this file exists to
prevent:

* **a gate is the crafting table** - the release does not exist without it: it
  is the proof that a lane did what it promised, and it goes red when something
  breaks;
* **the path is the work of a release** - the lanes of `docs/plan-2.9.md` and
  the criterion written there; that is what a release *is*;
* **an achievement is "Diamonds!"** - it marks something a person can see, it
  is earned on the way, and **it never blocks anything**: a release may ship
  with an achievement still open, and that is not a defect.

So: the release gate stays the only thing that decides whether a version goes
out. An achievement is the answer to "and what can I do now that I could not do
yesterday", written so that it is visible from the outside and not a `PASS`
line. An achievement nobody can see is not an achievement, and a gate that
cannot fail is not a gate.

## The shape of an entry

```
### A<n>. <name>  -  done | in work | not started
What a person can see or do: one sentence, from the outside.
Done when: the condition, with a number if it has one.
Proven by: the gates and their numbers; `metal` when the proof is a laptop run.
Closed: the date, the commit.
```

## The demo runner is parked (2 December)

Every entry below names the `make demo-<x>` that should show it. The runner is
**parked on purpose**: the owner put it behind the work that is nearer to a
person's hands (the flip, the install, the radio). The lane keeps its state in
`.worktrees/demos` (branch `feature/demos`, seven files, four demos real:
`demo-desk`, `demo-photo`, `demo-3d`, `demo-net`, and four honest stubs that
say "not yet"), and `docs/lanes/demos.md` is its report. Nothing is lost: the
commands in this file are the intent, the lane is the half-built tool.

## The achievements (Minecraft sense: they never block)

### A1. The machine starts into a desk  -  done
How to see it: `make demo-desk` opens a window with the machine: the desktop comes up and `Ctrl+Alt+F1` gives the shell.
What a person can see or do: turn the laptop on, and the desktop is there -
windows, the file manager, the terminal - without typing a command.
Done when: the desk comes up, `Ctrl+Alt+F1` gives a shell, and a desk that fails
gives the shell instead of a black screen.
Proven by: `x86-wm-session-smoke` 9/9 (desk in 1.0 s, the terminal window, the
fallback line `session: the desk gave the shell back`), `uefi-stick-smoke` 21,
`uefi-smoke` 29; metal: the owner's screen, 1 December.
Closed: 1 December 2026, `338166ef`.

### A2. A photograph on the panel, in the colours of the photograph  -  done
How to see it: `make demo-photo` opens a window on the panel and runs `/bin/photo /etc/photo.jpg`: the picture appears, the terminal prints `photo: WxH in N ms`.
What a person can see or do: `photo /etc/photo.jpg` shows the picture on a
1920x1080 32 bpp panel, with red where red is - on the metal, not only in QEMU.
Done when: the decoder reads the file, the frame goes through the present
contract, and the four quadrants of a test picture land within a few counts of
the source, on 16 bpp and on 32 bpp.
Proven by: `x86-photo-smoke` (1280x800 in 33 ms), `uefi-photo-smoke` 8/8
(1920x1080 in 314 ms), the GOP channel swap fixed in `gop.c`.
Closed: 1 December 2026, `d8b1a15f`.

### A3. The 3D scene is a program, and its frame is deterministic  -  done
How to see it: `make demo-3d` opens a window and runs `/bin/demo3d`: the cube turns, and the last line says how many frames it drew and how fast.
What a person can see or do: `/bin/demo3d` draws a rotating textured cube in a
window or on the panel, and the same frame comes out of the same scene.
Done when: the scene is a file in `/bin`, animated, exits on Esc, and frame 0
matches a golden reference on both 1280x800 and the 1920x1080 panel.
Proven by: `x86-3d-smoke` 11/11, `uefi-3d-smoke` 10/10 (9.38 fps at 1920x1080),
the goldens unchanged to the pixel through the rasterizer rewrite.
Closed: 1 December 2026, `c0cd6f40`.

### A4. The network answers before any command, from the shell of the person  -  done
How to see it: `make demo-net` boots the machine, and from the host `curl http://127.0.0.1:8080/` answers with the page while the machine has run no command; `telnet` gives a session.
What a person can see or do: boot the machine with a network, and a page is
served, telnet accepts a session, the clock is set - and `mfetch`, `time`,
`dmesg`, `poweroff` work from `/bin/sh`, not only from the kernel's own shell.
Done when: the same proofs hold without `shell=kshell`, and the commands of the
machine are programs.
Proven by: `x86-net-sh-smoke` 7/7, `x86-net-smoke` 147/147, `x86-sh-power-smoke`
8/8, `x86-sh-basics-smoke` 20/20.
Closed: 1 December 2026, `5ff3abdf`.

### A5. The device flips the frame instead of copying it  -  in work
How to see it: `make demo-3d` twice, and the log of the port has no `present refused` and no `mapped ... pages` line for the second run of the same scene.
What a person can see or do: a window or a 3D scene updates without the machine
copying a whole frame into a buffer every time.
Done when: a frame presented from the same source maps the GGTT slot **once**,
not once per frame; the metal log has no `present refused`; and the frame rate
on the panel comes back to at least what the copy path gave.
Proven by, so far: the host test of the slot allocator (1 map for 120 frames of
one source, 2 for two alternating buffers), `x86-fb-smoke` 8/8. Metal pending.
Open: the double buffer, which has to come from the program.

### A6. Install the machine on a disk and start from it  -  in work
How to see it: `make demo-install` boots the stick, runs `/bin/installer`, and the machine comes back from the freshly installed disk with a file the person wrote before the reboot.
What a person can see or do: run the installer from the stick, choose a disk,
confirm, and boot the machine from that disk with the files still there.
Done when: `/bin/installer` shows the disks (and refuses the one it booted
from), writes the plan, takes the exact confirmation, installs, and the disk
boots in UEFI with a file that survives a reboot; the loader on the ESP is an
explicit question, never a surprise.
Proven by: `x86-installer-smoke` (in work), `x86_install_smoke`,
`x86_install_boot_smoke`.

### A7. The machine sleeps, keeps the hour, and wakes where it was  -  not started
How to see it: `make demo-sleep` puts the machine to sleep, waits, wakes it, and prints the hour before and after and the file written before the sleep.
What a person can see or do: close the lid or say "sleep", open it later, and
the same session and the right time are there, with every committed file whole.
Done when: the criterion of `docs/plan-2.9.md` holds - sleep, wake on the hour
or the lid, the session, the clock and the volume intact.
Proven by: lanes S1-S4 of `docs/plan-2.9.md`; metal only.

### A8. The radio associates and gets a lease  -  not started
How to see it: `make demo-wifi` prints the access points the radio sees, then the association and the lease - or the exact step where it stopped.
What a person can see or do: the laptop - which has no Ethernet at all - joins
the WiFi and reaches the network.
Done when: the 8265 loads its firmware, reaches ALIVE, scans, associates,
installs WPA2-PSK and takes a DHCP lease; every step with a number.
Proven by: W1-W7 of `autopilot/WIFI_LANE.md`; W1-W4 green on the host model,
metal pending, W5-W7 not started.

### A9. The device computes  -  not started
How to see it: `make demo-compute` prints one line: `gpu: 100000 ops in N us (cpu M ms), Kx, result identical`.
What a person can see or do: a hundred thousand arithmetic operations run on
the GPU in parallel and come back identical to the CPU's answer, faster.
Done when: `gpu: 100000 ops in N us (cpu M ms), Kx, result identical` on the
metal, with N and K reported and the array compared byte for byte.
Proven by: G8 (the ring answers), G9 (the first EU kernel), G10 (the scale) in
`docs/plan-gpu.md`.
