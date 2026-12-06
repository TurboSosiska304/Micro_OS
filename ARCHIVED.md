# This tree is archived

Micro OS is archived on 6 December 2026 by its owner. The reason is not one
defect but the shape of the tree: decisions taken at its start turned out to be
wrong, and the debts they left are large enough that closing them honestly
would mean rewriting close to half of the project. Keeping a version line alive
on top of that would be a promise nobody intends to keep.

What stays, and why it is worth keeping:

* the **releases** `v2.9.0` (the machine at rest), `v3.0.0` (the boundary: a
  program cannot read the memory of another) and `v3.1.0` (the strong libc,
  `pkg` with a checked signature, MOX v2) - each with its published artifacts
  and the gates that proved it;
* the **last development image**, `v3.1.0-last_dev_build`: everything the
  tree learned after 3.1.0 - the frame arena in the higher half (`fork-smoke`
  13/13 in the cloud), the output of a program in the window of the terminal,
  pipelines in `/bin/sh`, `dmesg` without the copy-on-write noise, and the
  wireless bring-up that reaches `NIC_READY` on the metal;
* the **debts**, written down rather than hidden: `docs/debts.md` names the
  USB transfer that sometimes never completes (debt number one), `tcc` that
  does not finish a compile, the double `space_destroy` whose source is not
  proved, and the rest.

What the wireless work did **not** reach: the 8265 loads its firmware and
reports `device error 0x20000000` while a chunk is written; `ALIVE` is not
reached, there is no scan, no association and no address from a network. The
next person starts from that line, not from a guess.

The licence is MIT (`LICENSE`); the code of other people keeps its own terms
(`docs/licensing.md`, `third_party/`, `tools/firmware/`). An assistant is a
tool, not an author (`NOTICE.md`).
