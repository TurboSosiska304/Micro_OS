#!/usr/bin/env python3
"""Micro OS - the handoff: what happened while the pilot was away.

A session that comes back to a tree with forty worktrees and ten lanes needs
one screen, not `git log` by hand and not a re-read of every report. This tool
prints that screen and nothing else:

    tools/handoff.py            # the default: today and the branches in flight
    tools/handoff.py --days 3   # a wider window of merges

It is deterministic: no model, no index, no state of its own. The tree is the
truth, and this is a lens on it. Written after a session in which the pilot
spent more context on "which branch is merged" than on the work itself.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STATE = "/home/nik/microos/autopilot/STATE.md"
BASE = "origin/release_candidate"


def git(*args: str) -> str:
    """Run a git command in the tree and return its stdout, or "" on failure."""
    try:
        out = subprocess.run(
            ["git", *args], cwd=ROOT, capture_output=True, text=True, timeout=30
        )
    except (OSError, subprocess.SubprocessError):
        return ""
    if out.returncode != 0:
        return ""
    return out.stdout


def section(title: str) -> None:
    print(f"\n== {title} " + "=" * max(0, 58 - len(title)))


def head() -> None:
    branch = git("rev-parse", "--abbrev-ref", "HEAD").strip()
    subject = git("log", "-1", "--format=%h %s").strip()
    dirty = [line for line in git("status", "--porcelain").splitlines() if line.strip()]
    section("the tree")
    print(f"branch {branch}  head {subject}")
    if dirty:
        print(f"uncommitted: {len(dirty)} file(s), first: {dirty[0][:70]}")
    else:
        print("uncommitted: none")


def lanes(stale_days: int, limit: int) -> None:
    """Every local branch with commits the release branch does not have.

    Sorted by the last commit and cut at `limit`, because a tree that has run
    for months carries dozens of branches that are not lanes any more and
    that would push the living ones off the screen.
    """
    out = git(
        "for-each-ref",
        "--sort=-committerdate",
        "--format=%(refname:short)\t%(committerdate:iso-strict)\t%(subject)",
        "refs/heads",
    )
    section("lanes in flight (not in release_candidate)")
    rows = []
    for line in out.splitlines():
        if "\t" not in line:
            continue
        name, when, subject = line.split("\t", 2)
        if name in ("release_candidate", "mainline"):
            continue
        age = git("log", "-1", "--format=%ct", name).strip()
        if age:
            import time as _time
            if (_time.time() - int(age)) > stale_days * 86400:
                continue
        ahead = git("rev-list", "--count", f"{BASE}..{name}").strip()
        if ahead and ahead != "0":
            day = when[:10]
            rows.append(f"{name:24s} {ahead:>3s} commit(s) {day}  {subject[:44]}")
        if len(rows) >= limit:
            break
    if rows:
        print("\n".join(rows))
    else:
        print("none")


def merged(days: int) -> None:
    out = git("log", f"--since={days} days ago", "--format=%h %ad %s", "--date=short", BASE)
    section(f"merged into {BASE} in the last {days} day(s)")
    lines = [line for line in out.splitlines() if line.strip()]
    if not lines:
        print("nothing")
        return
    for line in lines[:20]:
        print(line[:100])
    if len(lines) > 20:
        print(f"... and {len(lines) - 20} more")


def debts() -> None:
    path = os.path.join(ROOT, "docs", "debts.md")
    section("debts of docs/debts.md")
    try:
        with open(path, "r", encoding="utf-8") as handle:
            text = handle.read()
    except OSError as err:
        print(f"cannot read: {err}")
        return
    counts: dict[str, int] = {}
    for line in text.splitlines():
        if not line.startswith("|") or "|" not in line[1:]:
            continue
        cells = [cell.strip() for cell in line.split("|")]
        if len(cells) < 5:
            continue
        status = cells[-2]
        if status in ("open", "done", "decision"):
            counts[status] = counts.get(status, 0) + 1
    if counts:
        print("  ".join(f"{key}: {counts[key]}" for key in ("open", "decision", "done")))
    else:
        print("no rows read")


def milestones() -> None:
    """The achievements of docs/achievements.md and how many are closed."""
    path = os.path.join(ROOT, "docs", "achievements.md")
    section("the achievements of docs/achievements.md")
    try:
        with open(path, "r", encoding="utf-8") as handle:
            lines = handle.read().splitlines()
    except OSError:
        print("missing docs/achievements.md")
        return
    counts = {"done": 0, "in work": 0, "not started": 0}
    rows = []
    for line in lines:
        if not line.startswith("### A"):
            continue
        name = line[4:].strip()
        for key in ("in work", "not started", "done"):
            if name.endswith(f"-  {key}"):
                counts[key] += 1
                title = name[: -len(key) - 2].strip(" -")
                mark = {"done": "[x]", "in work": "[~]", "not started": "[ ]"}[key]
                rows.append(f"{mark} {title}")
                break
    for row in rows:
        print(row[:100])
    print(
        f"done {counts['done']}, in work {counts['in work']}, "
        f"not started {counts['not started']}"
    )


def state(tail_lines: int) -> None:
    section("the end of autopilot/STATE.md")
    try:
        with open(STATE, "r", encoding="utf-8") as handle:
            lines = handle.read().splitlines()
    except OSError:
        print(f"missing {STATE}")
        return
    # The last section heading and the lines under it.
    start = 0
    for index, line in enumerate(lines):
        if line.startswith("## "):
            start = index
    block = [line for line in lines[start:] if line.strip()]
    for line in block[:tail_lines]:
        print(line[:100])
    if len(block) > tail_lines:
        print(f"... ({len(block) - tail_lines} more lines; read the file)")


def main(argv: list) -> int:
    parser = argparse.ArgumentParser(description="the handoff of Micro OS")
    parser.add_argument("--days", type=int, default=1, help="the window of merges (1)")
    parser.add_argument("--state-lines", type=int, default=10, help="lines of STATE.md (10)")
    parser.add_argument("--stale-days", type=int, default=7, help="hide lanes older than this (7)")
    parser.add_argument("--lanes", type=int, default=12, help="at most this many lanes (12)")
    args = parser.parse_args(argv)

    head()
    lanes(args.stale_days, args.lanes)
    merged(args.days)
    debts()
    milestones()
    state(args.state_lines)
    print()
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
