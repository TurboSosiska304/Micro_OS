#!/usr/bin/env python3
"""Micro OS — the gate of the isolation of 3.0 (ADR 0007, two page tables).

The port has given every program its own page tables since 1.0: CR3 is
switched on the task, the window of a program is mapped only in its own space,
and a page outside that window is not present. This gate proves the property
that makes that a boundary and not a decoration: one program cannot read the
memory of another program.

  1. `iso_a` maps a page at a fixed address in the window, writes a word that
     only it knows there, and stays alive (its child sleeps with the mapping);
  2. `iso_b` reads the same address and must not see the word - the read is a
     page fault, the port answers EFAULT and the task ends with 255;
  3. a read of the kernel (0xFFFFFFFF80000000) is also a page fault and also
     EFAULT - the supervisor bit protects the kernel as the absent page protects
     the other program;
  4. the machine is alive after the fault and `iso_a` is not killed: the fault
     took the task that made it, not the one that held the word.

The gate fails on broken isolation. The proof was made by running it with the
space of a program set to the kernel's CR3 (the two programs then share one
map): iso_b read the word of A and the gate turned red. The space is back to
its own page tables.

    tools/x86_isolation_smoke.py [--image PATH] [--build DIR]
                                 [--timeout SECONDS] [--verbose]
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from qemu_session import Machine, MachineError  # noqa: E402

ISO_ADDR = "0000000010100000"
ISO_MAGIC = "c0deface12345678"
KERNEL_ADDR = "ffffffff80000000"


class Report:
    """The checks of the gate, in the order they were made."""

    def __init__(self, verbose: bool = False) -> None:
        self.checks: list[tuple[str, bool, str]] = []
        self.verbose = verbose

    def expect(self, name: str, condition: bool, detail: str = "") -> bool:
        self.checks.append((name, bool(condition), detail))

        if self.verbose or not condition:
            mark = "ok  " if condition else "FAIL"
            print(f"  [{mark}] {name}")

            if not condition and detail:
                for line in str(detail).strip().splitlines()[-12:]:
                    print(f"         {line}")

        return bool(condition)

    def failed(self) -> list:
        return [check for check in self.checks if not check[1]]


def main(argv: list) -> int:
    parser = argparse.ArgumentParser(description="the gate of the isolation of 3.0")
    parser.add_argument("--image", default=os.path.join("build-x86", "programs.img"))
    parser.add_argument("--build", default="build-x86")
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    if not os.path.exists(args.image):
        print(f"isolation-smoke: no image at {args.image}; run `make x86-disk`", file=sys.stderr)
        return 2

    if not os.path.exists(os.path.join(args.build, "microos64.bin")):
        print(f"isolation-smoke: no kernel in {args.build}; run `make x86-build`", file=sys.stderr)
        return 2

    run_image = os.path.join(args.build, "isolation-smoke.img")
    shutil.copyfile(args.image, run_image)

    report = Report(args.verbose)

    try:
        with Machine(args.build, run_image) as machine:
            banner = machine.open(args.timeout)
            report.expect("the boot reaches the shell", "the kernel is up" in banner, banner)

            # A writes the word at the fixed address and stays alive (its child
            # sleeps). The parent exits so the shell takes the next command.
            a = machine.run("exec /bin/iso_a", args.timeout)
            report.expect("iso_a: the program starts", "PROGRAM: iso_a starts" in a, a)
            report.expect("iso_a: the word is written at the fixed address",
                          f"PROGRAM: iso_a wrote 0x{ISO_MAGIC} at 0x{ISO_ADDR}" in a, a)
            report.expect("iso_a: the child stays alive",
                          "PROGRAM: iso_a child is " in a and "the parent returns" in a, a)
            report.expect("iso_a: the parent returns to the shell",
                          "the program exited with 0" in a, a)

            # B reads the same address. It must not see the word: the page is
            # not in B's space, so the read is a fault and the task ends.
            b = machine.run("exec /bin/iso_b", args.timeout)
            report.expect("iso_b: the program starts", "PROGRAM: iso_b starts" in b, b)
            report.expect("iso_b: it reads the fixed address",
                          f"PROGRAM: iso_b reads 0x{ISO_ADDR}" in b, b)
            report.expect("iso_b: the read is a page fault",
                          "the program faulted: vector 14" in b, b)
            report.expect("iso_b: the fault names the fixed address",
                          f"the program faulted: vector 14 at 0x{ISO_ADDR}" in b, b)
            report.expect("iso_b: the answer is EFAULT and the task ends",
                          "EFAULT, the task ends, the machine stays" in b
                          and "the program exited with 255" in b, b)
            report.expect("iso_b: the word of A was not printed",
                          ISO_MAGIC not in b.lower().split("iso_b reads")[-1], b)
            report.expect("iso_b: the isolation is not reported broken",
                          "saw the word of A" not in b, b)

            # The kernel is also not readable from a program.
            kern = machine.run("exec /bin/mmu_kernel", args.timeout)
            report.expect("kernel: the read is a page fault",
                          "the program faulted: vector 14" in kern, kern)
            report.expect("kernel: the fault names the kernel address",
                          f"the program faulted: vector 14 at 0x{KERNEL_ADDR}" in kern, kern)
            report.expect("kernel: the answer is EFAULT and the task ends",
                          "EFAULT, the task ends, the machine stays" in kern
                          and "the program exited with 255" in kern, kern)

            # The machine is alive and A was not killed by B's fault.
            alive = machine.run("exec /bin/echo alive", args.timeout)
            report.expect("the machine is alive after the fault",
                          "alive" in alive and "the program exited with 0" in alive, alive)
            transcript = machine.transcript.decode("utf-8", errors="replace")
            # A's child sleeps forever; only the parent's exit (code 0) may appear.
            a_exits = transcript.lower().count("iso_a")
            report.expect("iso_a was not killed by the fault of iso_b",
                          "killed" not in transcript.lower().split("iso_b starts")[-1].split("alive")[0]
                          and "the program exited with 0" in a, transcript)

    except MachineError as error:
        print(f"isolation-smoke: {error}", file=sys.stderr)
        return 1

    failed = report.failed()

    for name, _, detail in failed:
        print(f"isolation-smoke: FAIL {name}")
        if detail:
            for line in str(detail).strip().splitlines()[-6:]:
                print(f"    {line}")

    if os.path.exists(run_image):
        os.remove(run_image)

    print(f"isolation-smoke: {len(report.checks) - len(failed)} of {len(report.checks)} checks passed")

    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
