#!/usr/bin/env python3
"""Micro OS — the gate of a GPL program installed as a package.

The image of the release carries 61 promised names, all permissive; GPL does
not ship in the image (ADR 0025). The promise is the other half: a GPL program
comes as a signed package from microos-progs, `pkg` installs it, and the
program runs from /usr/bin like any other program of the machine.

The gate is narrow and real:

  1. build a disk image that carries a foreign file at /usr/bin/gzip and the
     signed gzip package at /pkg/gzip.mox (+ .sig);
  2. boot with shell=kshell, prove `pkg -U /pkg/gzip.mox` refuses to overwrite
     the foreign file without --force;
  3. remove the foreign file, install the package, prove `pkg -Q` names gzip;
  4. run `gzip -h` from /usr/bin and see it answer;
  5. `pkg -R gzip` removes it and /usr/bin/gzip is gone.

The package comes from the neighbouring microos-progs repository. When that
repository is not present, the gate skips honestly (exit 0, RESULT: SKIP).

    tools/x86_pkg_smoke.py [--build DIR] [--mkfs PATH] [--disk BUS]
                           [--progs DIR] [--timeout SECONDS] [--verbose]

Exit 0 on success or honest skip, 1 on a failed check, 2 when build
prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402

def _find_progs(root: str) -> str:
    probe = root
    for _ in range(5):
        probe = os.path.dirname(probe)
        candidate = os.path.join(probe, "microos-progs")
        if os.path.isdir(candidate):
            return candidate
    return os.path.join(os.path.dirname(root), "microos-progs")


DEFAULT_PROGS = _find_progs(ROOT)
PKG_NAME = "gzip"
PKG_MOX = "gzip-1.2.4-x86_64.mox"
PKG_SIG = "gzip-1.2.4-x86_64.mox.sig"


def run(cmd: list[str], *, verbose: bool = False) -> subprocess.CompletedProcess[str]:
    if verbose:
        print("+", " ".join(cmd), flush=True)
    proc = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    if proc.returncode != 0:
        sys.stderr.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(cmd)}")
    return proc


def build_image(build: str, mkfs: str, image: str, mox: str, sig: str,
                verbose: bool) -> None:
    cmd = [
        sys.executable, os.path.join(ROOT, "tools", "x86_image.py"),
        "--image", image,
        "--build", build,
        "--mkfs", mkfs,
        "--dir", "/pkg",
        "--dir", "/usr/bin",
        "--text", "/usr/bin/gzip=foreign",
        "--file", f"/pkg/{PKG_MOX}={mox}",
        "--file", f"/pkg/{PKG_SIG}={sig}",
    ]
    run(cmd, verbose=verbose)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="GPL package install smoke gate")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    parser.add_argument("--mkfs", default=os.path.join(ROOT, "build-host", "tools", "microos_mkfs"))
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--progs", default=DEFAULT_PROGS,
                        help="path to microos-progs repository")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    progs = os.path.abspath(args.progs)
    kernel_bin = os.path.join(build, "microos64.bin")
    loader = os.path.join(build, "loader32.elf")
    mox = os.path.join(progs, PKG_MOX)
    sig = os.path.join(progs, PKG_SIG)

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        status = "OK" if cond else "FAIL"
        print(f"{status}: {name}")
        if detail and not cond:
            print(detail[:400])

    # Honest skip when the neighbouring package repo is not present.
    for path, label in ((mox, "package"), (sig, "signature")):
        if not os.path.isfile(path):
            print(f"SKIP: {label} not found: {path}")
            print("RESULT: SKIP")
            return 0

    for path in (kernel_bin, loader, mkfs):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2

    workdir = tempfile.mkdtemp(prefix="microos-pkg-smoke-", dir="/tmp/opencode")
    image = os.path.join(workdir, "pkg.img")
    try:
        build_image(build, mkfs, image, mox, sig, args.verbose)
        expect("disk image built with gzip package", os.path.isfile(image), image)

        with Machine(build, image, disk=args.disk) as machine:
            banner = machine.open(timeout=min(60.0, args.timeout))
            expect("machine boots to shell prompt",
                   "microos> " in banner or machine.alive(), banner[-200:])

            # 1) Foreign file refusal: /usr/bin/gzip exists and is not owned.
            refused = machine.run(f"pkg -U /pkg/{PKG_MOX}", timeout=60.0)
            expect("install without --force refuses foreign file",
                   ("already there" in refused.lower() or "not owned" in refused.lower()
                    or "use --force" in refused.lower())
                   and "installed /usr/bin/gzip" not in refused.lower(),
                   refused)

            # Remove the foreign file so the real install can proceed.
            removed_foreign = machine.run("rm /usr/bin/gzip", timeout=30.0)
            expect("foreign /usr/bin/gzip removed",
                   "no such" not in removed_foreign.lower()
                   and "not a directory" not in removed_foreign.lower(),
                   removed_foreign)

            # 2) Install the signed GPL package from a local file.
            installed = machine.run(f"pkg -U /pkg/{PKG_MOX}", timeout=120.0)
            expect("pkg -U installs gzip package",
                   "installed /usr/bin/gzip" in installed.lower()
                   or ("installed" in installed.lower() and "gzip" in installed.lower()),
                   installed)

            # 3) pkg -Q names gzip.
            query = machine.run("pkg -Q", timeout=30.0)
            expect("pkg -Q lists gzip", PKG_NAME in query, query)

            # 4) The installed program runs from /usr/bin and answers.
            help_out = machine.run("/usr/bin/gzip -h", timeout=30.0)
            expect("gzip -h runs from /usr/bin",
                   ("usage" in help_out.lower() or "help" in help_out.lower()
                    or "compress" in help_out.lower() or "decompress" in help_out.lower())
                   and "no such" not in help_out.lower(),
                   help_out)

            # 5) Remove the package.
            removed = machine.run(f"pkg -R {PKG_NAME}", timeout=60.0)
            expect("pkg -R removes gzip",
                   "removed" in removed.lower() or PKG_NAME in removed.lower(),
                   removed)

            # 6) The file is gone.
            after = machine.run("ls /usr/bin/gzip", timeout=30.0)
            expect("/usr/bin/gzip is gone after remove",
                   "no such" in after.lower() or "not found" in after.lower(),
                   after)

    except (MachineError, RuntimeError, OSError) as err:
        expect("smoke execution", False, str(err))
    finally:
        shutil.rmtree(workdir, ignore_errors=True)

    total = len(checks)
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = total - passed
    print(f"OK: {passed} check(s) passed")
    if failed:
        print(f"RESULT: FAIL ({failed} failed)")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
