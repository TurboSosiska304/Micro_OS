# The lanes: a report is a file, not a chat message

A lane is a piece of work with a gate. When it ends, its report is read by the
pilot - the agent that owns the releases - and the pilot's context is the
scarcest thing in the tree. A report pasted into a chat is read once and then
costs its bytes again on every turn; a report written here is read **when it is
needed**, and the numbers stay where the next session can find them.

## What a lane writes

One file, `docs/lanes/<lane>.md`, no longer than a screen:

```markdown
# <lane>: <one line of what it does>

branch `<name>` at `<commit>`, base `<commit>`, not merged.

| Gate | Result |
|---|---|
| `make test` | 6/6 |
| `make x86-smoke` | 440/440 |

| What changed | The number that proves it |
|---|---|
| the door takes the write | readback equals 0x1, metal run of <date> |

Open: <what is not done, and what would close it>.
```

Rules that make it worth reading:

* **the numbers, not the adjectives** - "faster" is not a result, "17.8 fps from
  0.99" is;
* **a gate that cannot fail is named as such** - this tree has produced two of
  them in one day, and both were caught only because the report said what the
  gate does;
* **the metal and the emulator are told apart** - "green in QEMU, metal
  pending" is a status, "green" is not;
* **one screen** - if it needs more, the rest belongs in the code, the commit
  message or `docs/debts.md`.

## The pilot's screen

`tools/handoff.py` prints what a session needs when it comes back: the branch,
the lanes with commits the release branch does not have, what was merged in
the last day, how many debts are open, and the end of `autopilot/STATE.md`.

```bash
tools/handoff.py             # the last day
tools/handoff.py --days 3    # a wider window
```

It is deterministic and has no state of its own: the tree is the truth and the
tool is a lens on it. A vector index over this tree was considered and set
aside - the corpus is small enough for `grep`, and a second index drifts from
the files it was built from.
