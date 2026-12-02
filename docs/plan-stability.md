# The bar of "show it to somebody"

Promotion starts **after** the machine is stable in a person's hands, not when a
gate is green. This file is the bar: what the owner's laptop must survive before
a post, a video or a letter to a company is worth writing. Every item is a
number or a visible thing; a gate alone is not enough, and no item is closed by
"it works on my machine" without the line that says so.

## The bar

The items are marked `?1` ... `?10` on purpose: they are not lanes of a release
and not milestones of a plan, so a reader cannot mistake them for the S-lanes of
`docs/plan-2.9.md` or for the achievements of `docs/achievements.md`.

| # | What must hold | How it is seen |
|---|---|---|
| ?1 | **Two hours of use without a crash or a hang.** The desk, the terminal, the editor, the file manager, a photo and the 3D scene, in any order | one session, no reboot, `dmesg` free of `EFALUT`/panic, the machine still answers |
| ?2 | **The desk does not lag.** Moving the pointer leaves no tails; opening and closing a window takes under a frame or two at the panel size | eyes plus `wm: present: N calls, ... at the worst` under 50 ms |
| ?3 | **A photograph is instant enough.** 1920x1080 on the panel in tens of milliseconds, not seconds | `photo: 1920x1080 in N ms` |
| ?4 | **The frame rate of the 3D scene is what the panel gives**, without a remap per frame | `demo3d: ... in M ms`, and no `ggtt: mapped ... pages` inside the run |
| ?5 | **The machine installs itself and boots from the installed disk**, and a file written before the reboot is there after it | `installer` run on the metal, then a power cycle |
| ?6 | **`poweroff` switches the laptop off** and `reboot` comes back to the desk | one command each |
| ?7 | **The shell is a shell**: `ps` with parents, `free`, `uptime`, `sync`, `uname`, redirections `<` and `>` with the three streams separate | the commands, and `stdio --to/--err` into two files |
| ?8 | **The machine says what is wrong.** A failed bring-up names the step and the register; `dmesg` is not a flood of copy-on-write | `wifi` after a failure, `dmesg` after a boot |
| ?9 | **Nothing in the logs is a lie.** No `present refused` that is ignored, no "installed" without a boot, no gate that cannot fail | a read of `docs/debts.md` and the last release notes |
| ?10 | **The honest list is written**: what does not work (the radio until W5, sleep until 2.9, shaders until 4.x) in the README of the release | the release notes |

## The order of work to reach it

1. **The desk** (?2): damage rectangles and the pointer without a tail - the
   most visible defect and the most demanding to fix.
2. **The photograph** (?3) and **the scene** (?4): the two things a video shows.
3. **The install** (?5) and **the power** (?6): what makes it a machine and not
   a live medium.
4. **The shell** (?7) and **the honesty of the logs** (?8, ?9).
5. **The soak** (?1) last, over everything, with the number of hours in the
   report.
6. **Then** the video, the README with a picture, the first post - and the
   radio and the sleep keep going in parallel, because 3.0 needs them and
   because "the machine at rest" is the next release.

## Why this order

A video of a lagging desk with a tail behind the pointer tells a person more
about the project than ten green gates: it says "this is not finished". A
screenshot of a desk that moves cleanly, a photograph that appears at once and
a machine that switches itself off says the opposite, and it is the truth we can
afford to show.
