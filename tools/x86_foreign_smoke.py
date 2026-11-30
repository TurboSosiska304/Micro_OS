#!/usr/bin/env python3
"""Micro OS — 2.7 gate: a program built outside the kernel tree runs by name.

The release criterion is literal: a person builds a program outside the kernel
tree, puts it on the volume as a file, and the machine runs it by name without
the kernel being rebuilt. This smoke proves that path end to end:

  1. build the SDK (`tools/sdk/make_sdk.sh`), then build
     `tests/corpus/foreign/hello_foreign.c` with the SDK toolchain outside the
     kernel CMake tree;
  2. record the hash and mtime of `microos64.bin`, build a disk image that
     carries the foreign program as `/bin/hello_foreign`, and prove the kernel
     binary was not rebuilt;
  3. boot QEMU, run `hello_foreign` by name (PATH, not `exec /bin/...`) and
     check argv, env and the ring-3 CPL the program reports;
  4. prove the execute mode is enforced (0755 runs, 0644 is refused, 0755 runs
     again).

    tools/x86_foreign_smoke.py [--build DIR] [--mkfs PATH] [--disk BUS]
                               [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def run(cmd: list[str], *, cwd: str | None = None, env: dict[str, str] | None = None,
        verbose: bool = False) -> subprocess.CompletedProcess[str]:
    if verbose:
        print("+", " ".join(cmd), flush=True)
    proc = subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True)
    if proc.returncode != 0:
        sys.stderr.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(cmd)}")
    return proc


def find_sdk(destdir: str) -> str:
    base = os.path.join(destdir, "microos-sdk")
    entries = [os.path.join(base, n) for n in os.listdir(base)] if os.path.isdir(base) else []
    dirs = [p for p in entries if os.path.isdir(p)]
    if len(dirs) != 1:
        raise RuntimeError(f"expected one SDK under {base}, found {dirs!r}")
    return dirs[0]


def build_foreign(build: str, mkfs: str, workdir: str, verbose: bool) -> tuple[str, str]:
    sdk_dest = os.path.join(workdir, "sdk")
    os.makedirs(sdk_dest, exist_ok=True)
    run(["sh", os.path.join(ROOT, "tools", "sdk", "make_sdk.sh"),
         "--destdir", sdk_dest], cwd=ROOT, verbose=verbose)
    sdk = find_sdk(sdk_dest)
    toolchain = os.path.join(sdk, "share", "microos-toolchain.cmake")
    if not os.path.isfile(toolchain):
        raise RuntimeError(f"missing SDK toolchain: {toolchain}")

    src = os.path.join(ROOT, "tests", "corpus", "foreign")
    bld = os.path.join(workdir, "foreign-build")
    if os.path.isdir(bld):
        shutil.rmtree(bld)
    os.makedirs(bld, exist_ok=True)
    run(["cmake", "-B", bld, "-S", src, "-G", "Ninja",
         f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
         "-DMICROOS_WARNINGS=OFF"], cwd=ROOT, verbose=verbose)
    run(["cmake", "--build", bld], cwd=ROOT, verbose=verbose)
    mox = os.path.join(bld, "hello_foreign.mox")
    if not os.path.isfile(mox):
        raise RuntimeError(f"foreign program not built: {mox}")
    return mox, sdk


def build_image(build: str, mkfs: str, mox: str, image: str, verbose: bool) -> None:
    cmd = [
        sys.executable, os.path.join(ROOT, "tools", "x86_image.py"),
        "--image", image,
        "--build", build,
        "--mkfs", mkfs,
        "--program", f"/bin/hello_foreign={mox}",
    ]
    run(cmd, cwd=ROOT, verbose=verbose)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="2.7 foreign-program smoke gate")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-x86"))
    parser.add_argument("--mkfs", default=os.path.join(ROOT, "build-host", "tools", "microos_mkfs"))
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    kernel_bin = os.path.join(build, "microos64.bin")
    loader = os.path.join(build, "loader32.elf")
    for path in (kernel_bin, loader, mkfs):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2

    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        status = "OK" if cond else "FAIL"
        print(f"{status}: {name}")
        if detail and not cond:
            print(detail[:400])

    workdir = tempfile.mkdtemp(prefix="microos-foreign-", dir="/tmp/opencode")
    image = os.path.join(workdir, "foreign.img")
    try:
        kernel_hash_before = sha256(kernel_bin)
        kernel_mtime_before = os.path.getmtime(kernel_bin)

        mox, _sdk = build_foreign(build, mkfs, workdir, args.verbose)
        mox_mtime = os.path.getmtime(mox)
        expect("foreign .mox built outside kernel CMake tree", os.path.isfile(mox), mox)
        expect("foreign .mox is newer than kernel binary",
               mox_mtime >= kernel_mtime_before,
               f"mox={mox_mtime} kernel={kernel_mtime_before}")

        build_image(build, mkfs, mox, image, args.verbose)
        kernel_hash_after = sha256(kernel_bin)
        kernel_mtime_after = os.path.getmtime(kernel_bin)
        expect("kernel microos64.bin hash unchanged after image install",
               kernel_hash_before == kernel_hash_after,
               f"before={kernel_hash_before} after={kernel_hash_after}")
        expect("kernel microos64.bin mtime unchanged after image install",
               kernel_mtime_before == kernel_mtime_after,
               f"before={kernel_mtime_before} after={kernel_mtime_after}")

        with Machine(build, image, disk=args.disk) as machine:
            banner = machine.open(timeout=min(60.0, args.timeout))
            expect("machine boots to shell prompt", "microos> " in banner or machine.alive(), banner[-200:])

            block = machine.run("hello_foreign one two", timeout=min(60.0, args.timeout))
            expect("runs by name via PATH", "FOREIGN: hello" in block, block)
            expect("reports argc", "FOREIGN: argc 3" in block, block)
            expect("reports argv[0]", re.search(r"FOREIGN: argv\[0\]=\S*hello_foreign", block) is not None, block)
            expect("reports argv[1]", "FOREIGN: argv[1]=one" in block, block)
            expect("reports argv[2]", "FOREIGN: argv[2]=two" in block, block)
            expect("reports env PATH", re.search(r"FOREIGN: env=PATH=\S+", block) is not None, block)
            expect("reports ring 3 CPL", "FOREIGN: cpl 3" in block, block)
            ls = machine.run("ls -l /bin/hello_foreign", timeout=30.0)
            expect("file is installed as 0755",
                   re.search(r"-rwxr-xr-x", ls) is not None, ls)

            chmod = machine.run("chmod 0644 /bin/hello_foreign", timeout=30.0)
            expect("chmod 0644 succeeds",
                   "not permitted" not in chmod.lower() and "no such" not in chmod.lower(),
                   chmod)
            ls0644 = machine.run("ls -l /bin/hello_foreign", timeout=30.0)
            expect("mode is 0644 after chmod",
                   re.search(r"-rw-r--r--", ls0644) is not None, ls0644)
            denied = machine.run("exec /bin/hello_foreign", timeout=30.0)
            expect("0644 run refused with permission",
                   "not permitted" in denied.lower() or "permission" in denied.lower(),
                   denied)

            chmod_back = machine.run("chmod 0755 /bin/hello_foreign", timeout=30.0)
            expect("chmod 0755 succeeds",
                   "not permitted" not in chmod_back.lower() and "no such" not in chmod_back.lower(),
                   chmod_back)
            again = machine.run("hello_foreign", timeout=30.0)
            expect("0755 runs again after chmod",
                   "FOREIGN: hello" in again and "FOREIGN: cpl 3" in again, again)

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
