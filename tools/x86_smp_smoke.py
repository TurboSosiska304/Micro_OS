#!/usr/bin/env python3
"""Micro OS — the smoke test of the SMP x86-64 port.

`tools/x86_smoke.py` boots the kernel and reads what it says. This one boots
the same machine with KERNEL_SMP on and every processor QEMU gives it (ADR
0012), and its question is the one the kernel of many cores has to answer:
are the cores the firmware reports really started, does each of them take its
own ticks, and can the scheduler keep a task on one of them without ever
claiming it on both?

    tools/x86_smp_smoke.py [--build DIR] [--image PATH] [--timeout SECONDS]
                           [--seconds N] [--verbose]

The boot lines are the first half of the answer: the processors reported by
the MADT, every one of them in use, and the kernel's own count of the cores
it runs. The second half is the `smp` command of the shell, which is the
report of the scheduler:

  * `smp` prints the cores, their APIC ids and their ticks, checks the run
    queues and says which core ran the command;
  * `smp workers 8` puts eight tasks on the machine and prints the core each
    of them ran on - the proof that the cores take work, and not only the one
    that boots;
  * `smp ping` sends an IPI to the other core and reads the count of the
    local APIC timer around it, which is the interrupt path a core of this
    machine needs to be preempted at all.

A second `smp` after the load is the check of the clock: the ticks of every
AP have to be strictly greater than in the first one, or an AP timer is not
running and that core would only be a label. The queues are consistent in
both answers, and no line of the transcript says a core did not answer, that
an exception was raised, that the machine stops, or that the kernel
panicked. The machine also boots `/bin/hello` out of the disk in ring 3 and
reaches its shell, so a kernel that started the cores and lost the program
or the console fails here like it does in the smoke of one core.

The commands go out on the prompt, the way the other tools of the port type
them, and the session runs for at least `--seconds` seconds (15 by default)
so that the second `smp` reads a clock that has moved. The exit status is 0
when every check passed, 1 when one did not (the console of the machine is
printed then), and 2 when a file or QEMU is missing.

The last half of the session is the interrupt controller and the wake of a
core (ADR 0012, docs/debts.md K8):

  * `smp irq` prints the I/O APIC of the firmware, the entry of the timer and
    the one of the keyboard, and the count of the two lines per core - the
    timer of the PIT arrives on the core 0 and nowhere else;
  * `smp wake` stops the clock of the other core and puts four tasks on the
    machine: the ones of that core can only begin through the interrupt of
    this one, and the command prints the count of the tasks that did. The
    clock is started again before it returns;
  * `smp irq keyboard 1` moves the line of the keyboard to the second core,
    the monitor of QEMU presses the Shift key three times, and the next
    `smp irq` shows the interrupts on the core the line was sent to.

"""

from __future__ import annotations

import argparse
import os
import re
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_BUILD = os.path.join(ROOT, "build-x86-smp")
DEFAULT_IMAGE = os.path.join(ROOT, "build-x86", "programs.img")

# The prompt of the shell: the commands go out when it is printed, so a line
# is never typed while the shell is answering the one before it. The serial
# FIFO of the emulated chip is small and a line typed too early is a line it
# reads as two.
PROMPT = "microos> "

# The number of processors of the machine of the gate. The image we ship uses
# every core the firmware reports, so the gate boots the same machine: eight
# processors, and the kernel has to start all of them.
MACHINE_SMP = 8

# The commands of the session and what each of them is for. The second `smp`
# is the one that reads the clock after the workers and the IPI, and its
# answer is compared with the first.
COMMANDS = [
    "smp",
    "smp workers 8",
    "smp ping",
    # The floating point state of a task (K9): three tasks compute in double
    # at once, and with many cores at least one of them shares a core with
    # another. The state has to travel with the task on any core.
    "exec /bin/fpu2",
    "smp",
    # The interrupt controller of the machine and the wake of a core (K8).
    "smp irq",
    "smp wake",
    "smp irq keyboard 1",
    # The keys are pressed after this answer (see HOOKS): the line has to be
    # on the other core when the keyboard interrupts.
    "smp irq",
    "smp",
    # The guards of the bring-up (the reboot debt of 2.6): a second install of
    # the trampoline and a second bring-up are ignored, and the cores answer
    # with the same count after them. Without the guards the second call sends
    # INIT/SIPI to cores that already run the scheduler.
    "smp again",
    "smp",
]

# What is done after the answer of a command of the list, before the next one
# is typed: the keyboard of the machine is a device of QEMU and not a line of
# the serial console, so it is pressed through the monitor of the emulator.
# The Shift key is the one that raises the line and types nothing: the shell
# reads the keyboard of the PS/2 as its console, and a letter would land in
# the line it is about to read.
KEY_AFTER = 7
KEYS = ["shift", "shift", "shift"]

# What the boot has to say before the shell exists: the loader verified the
# image, the port came up, the scheduler is there and the map is W^X. The
# lines are the same the smoke of one core reads (ADR 0020, ADR 0007).
def board_line() -> str:
    """The line of the board of the port, read from the source of the machine.

    The x86-64 port is not QEMU's board - the name says what the machine of the
    port is - and a rename there is one edit of `kmain.c` and not one edit of
    every smoke of the port (`board: x86_64` since the wire of 2.0).
    """
    try:
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        path = os.path.join(root, "ports/port_x86_64/src/kmain.c")
        with open(path, encoding="utf-8") as handle:
            found = re.search(r'\.name\s*=\s*"([^"]+)"', handle.read())
        if found is not None:
            return "board: " + found.group(1)
    except OSError:
        pass
    return "board: x86_64"


EXPECTED = [
    "Micro OS: image signature ok (sha-256, ed25519)",
    board_line(),
    "port: x86_64, contract",
    "[ ok ] sched",
    "subsystem(s) ready",
    "the kernel is up",
    "x86-64: the map is W^X",
    "MicroOS shell ready",
]

# The words that mean the machine of two cores did not come up whole. The
# first one is the sentence of the port for an AP that never answered the
# start-up IPI; it may not be in a transcript of a run that uses both cores.
FATAL = [
    "did not answer",
    "exception",
    "the machine stops here",
    "panic",
]

# The APIC timer and the APIC id of the lines of `smp`: the id is the one the
# port read out of the MADT, and the ticks are the count of the core itself.
# The port prints the id in hexadecimal (`apic 0x1`); the pattern takes the
# decimal form of the contract (`apic 1`) as well, so either spelling of the
# line is the line of that core.
SMP_CPU = re.compile(r"smp: cpu (\d+) apic (?:0x)?[0-9a-fA-F]+ ticks (\d+) current (\S+)")


def core_line(cpu: int) -> re.Pattern:
    """The line of one core of `smp`, with the APIC id in decimal or hex."""
    return re.compile(rf"smp: cpu {cpu} apic (?:0x)?0*{cpu:x} ticks \d+ current \S+")

# A strip of the escape sequences of a console that turns them on: the checks
# look for the text of a line and a colour in front of a word would hide it.
ANSI = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]|\x1b[@-_]")


def strip_ansi(text: str) -> str:
    """The text of the console without the escape sequences of a colour."""
    return ANSI.sub("", text)


class Monitor:
    """The human monitor of QEMU: the keyboard of the machine.

    The serial console of the machine carries the shell; the keyboard of the
    PS/2 is a device of the emulator, and `sendkey` is how a test presses it.
    The monitor is a unix socket that takes one command at a time and answers
    with its own prompt, so nothing is parsed out of the console of QEMU.
    """

    def __init__(self, path: str, timeout: float = 10.0) -> None:
        self.path = path
        self.sock = None
        deadline = time.monotonic() + timeout

        while time.monotonic() < deadline:
            if os.path.exists(path):
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                try:
                    sock.connect(path)
                except OSError:
                    sock.close()
                else:
                    sock.settimeout(0.2)
                    self.sock = sock
                    break

            time.sleep(0.05)

        if self.sock is None:
            raise RuntimeError(f"no monitor at {path}: QEMU did not start")

        # The banner and the first prompt of the monitor are not an answer.
        self.read(0.3)

    def read(self, window: float = 0.3) -> str:
        assert self.sock is not None
        text = ""
        self.sock.settimeout(max(window, 0.01))

        while True:
            try:
                chunk = self.sock.recv(4096)
            except (socket.timeout, BlockingIOError):
                break

            if not chunk:
                break

            text += chunk.decode("utf-8", errors="replace")

        return text

    def command(self, text: str, window: float = 0.5) -> str:
        assert self.sock is not None
        self.sock.sendall((text + "\n").encode("ascii"))
        return self.read(window)

    def close(self) -> None:
        if self.sock is not None:
            self.sock.close()
            self.sock = None


def run_machine(loader: str, kernel: str, image: str, timeout: float, seconds: float,
                hang: float = 20.0) -> str:
    """Boot the SMP machine, drive the shell and return the transcript.

    The output is read while the machine runs; a command goes out only when
    the prompt of the one before is on the console. Two clocks are kept: the
    total deadline of the run, and the silence of the console while an answer
    is still owed - a machine that stops writing in the middle of a command
    is a hang and not a slow answer, and the checks below say what is missing
    instead of waiting out the whole timeout.

    After the last answer the machine is left at its prompt until the session
    is `seconds` old: the second `smp` has to read a clock that has moved,
    which is a fact about time and not only about the number of commands.

    The keyboard is pressed through the monitor of QEMU (see Monitor), and the
    socket lives beside the copy of the disk image and goes away with it.
    """
    workdir = tempfile.mkdtemp(prefix="microos-smp-smoke-")
    monitor_path = os.path.join(workdir, "monitor.sock")

    command = [
        "qemu-system-x86_64",
        "-kernel",
        loader,
        "-initrd",
        kernel,
        "-m",
        "256",
        # The processors of the gate of ADR 0012. The firmware then lists them
        # all in the MADT of ACPI and the port has to start every one of them.
        "-smp",
        str(MACHINE_SMP),
        # No window and the console of the serial port, as `-nographic` gives,
        # and the monitor on a socket of its own: the keyboard of the machine
        # is pressed through it and the shell is read from the serial port.
        "-display",
        "none",
        "-serial",
        "stdio",
        "-monitor",
        f"unix:{monitor_path},server=on,wait=off",
        "-no-reboot",
        "-append",
        "shell=kshell",
        # The disk of the machine: the programs of /bin are files of the
        # MicroFS volume in it, as in the smoke of one core (ADR 0008).
        "-drive",
        f"file={image},format=raw,if=ide,index=0,cache=writeback",
    ]

    process = subprocess.Popen(
        command,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    assert process.stdout is not None
    assert process.stdin is not None

    monitor = None
    fd = process.stdout.fileno()
    transcript = b""
    text = ""
    sent = 0
    keys_pressed = False
    started = time.monotonic()
    last_output = started
    deadline = started + timeout

    try:
        while time.monotonic() < deadline:
            ready, _, _ = select.select([fd], [], [], 0.1)
            now = time.monotonic()

            if not ready:
                # An answer is still owed: a console that says nothing for
                # `hang` seconds is a machine that stopped, not a slow one.
                if text.count(PROMPT) <= len(COMMANDS) and now - last_output >= hang:
                    break

                # Every answer is in; the session is kept alive until it is
                # old enough for the second `smp` to be a check of the clock.
                if text.count(PROMPT) > len(COMMANDS) and now - started >= seconds:
                    break

                continue

            chunk = os.read(fd, 4096)
            if not chunk:
                break  # the machine went away on its own

            transcript += chunk
            last_output = time.monotonic()
            text = strip_ansi(transcript.decode("utf-8", errors="replace"))

            # One command per prompt: the shell prints the prompt before it
            # reads, so the line is written only when the shell is waiting.
            while sent < len(COMMANDS) and text.count(PROMPT) > sent:
                if sent - 1 == KEY_AFTER and not keys_pressed:
                    # The answer of the command before this one is in, and it
                    # moved the line of the keyboard: press the keys now.
                    keys_pressed = True

                    if monitor is None:
                        monitor = Monitor(monitor_path)

                    for key in KEYS:
                        monitor.command(f"sendkey {key}", 0.2)
                        time.sleep(0.2)

                process.stdin.write((COMMANDS[sent] + "\n").encode("ascii"))
                process.stdin.flush()
                sent += 1

            if text.count(PROMPT) > len(COMMANDS) and time.monotonic() - started >= seconds:
                break
    finally:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()

        # Whatever the machine wrote before it stopped is part of the answer.
        while True:
            chunk = os.read(fd, 4096)
            if not chunk:
                break
            transcript += chunk

        process.stdout.close()
        process.stdin.close()

        if monitor is not None:
            monitor.close()

        shutil.rmtree(workdir, ignore_errors=True)

    return strip_ansi(transcript.decode("utf-8", errors="replace"))


def check(output: str) -> list:
    """The expectations about the boot and the shell of the SMP machine."""
    checks = []

    def expect(name: str, condition: bool, detail: str = "") -> None:
        checks.append((name, bool(condition), detail))

    # --- the boot
    for line in EXPECTED:
        expect(line, line in output)

    # --- the processors the kernel uses (ADR 0012)
    expect(
        "the firmware lists the processors of the machine",
        re.search(rf"x86-64: {MACHINE_SMP} cpu\(s\) reported by the firmware", output) is not None,
        f"the MADT of ACPI was not read, or QEMU was not given -smp {MACHINE_SMP}",
    )
    expect(
        "the kernel starts every core the firmware reports",
        re.search(
            rf"x86-64: {MACHINE_SMP} cpu\(s\) reported by the firmware, {MACHINE_SMP} in use",
            output,
        )
        is not None,
        "the port reported the cores but did not start all of them",
    )
    expect(
        "the scheduler counts the cores",
        re.search(rf"cpu: {MACHINE_SMP} core\(s\) of the machine are used by the kernel", output)
        is not None,
        "k_sched_init() was given the wrong core count",
    )
    # --- the interrupt controller of the machine (ADR 0012, K8)
    #
    # The I/O APIC of the firmware takes the two lines of the port off the
    # 8259, one entry each: the timer of the PIT arrives on the core 0 through
    # the global system interrupt the MADT names for IRQ0, and the keyboard on
    # the one of IRQ1. The report of the table is `smp irq`, read below; the
    # boot says nothing of it, because a line of the boot is a line of the
    # screen the other smokes count.
    # A core that did not answer the start-up IPI is the failure the AP
    # bring-up exists to avoid: the boot may not say it and must not be quiet
    # about a core it left behind either. The sentence of the branch before
    # the bring-up ("not written yet") is a lie in a kernel that runs two.
    for word in FATAL:
        expect(
            f"the transcript has no '{word}'",
            word not in output,
            "the machine did not come up whole",
        )
    expect(
        "the boot does not say the AP bring-up is missing",
        "the AP bring-up is not written yet" not in output,
        "the port still prints the sentence of the one-core phase",
    )

    # --- the program of the boot and the shell
    expect("the program writes to the console", "PROGRAM: hello from /bin" in output)
    # The number is read from CS by the program itself: the proof that the
    # entry went through an iretq into ring 3 on this machine too.
    expect("the program runs in ring 3", "PROGRAM: cpl 3" in output)

    # The answers, separated by the prompt. The echo of the typed line is
    # part of the block; the checks below look for the answer itself.
    blocks = output.split(PROMPT)[1:]

    def answer(index: int) -> str:
        return blocks[index] if index < len(blocks) else ""

    expect(
        f"every command is answered ({len(COMMANDS)})",
        len(blocks) > len(COMMANDS),
        f"{len(blocks)} block(s) for {len(COMMANDS)} command(s)",
    )

    first = answer(0)
    # --- the report of the scheduler, before the load
    expect(
        "the command names the cores in use",
        re.search(
            rf"smp: {MACHINE_SMP} core\(s\) in use of {MACHINE_SMP} reported, apic 0x[0-9a-fA-F]+",
            first,
        )
        is not None,
        first,
    )
    for cpu in range(MACHINE_SMP):
        expect(
            f"the report has the line of the core {cpu}",
            core_line(cpu).search(first) is not None,
            first,
        )
    expect("the report checks the queues", "smp: queues consistent" in first, first)
    expect(
        "the command says which core ran it",
        re.search(r"smp: the command ran on cpu \d+", first) is not None,
        first,
    )

    # The ticks of the core 1 in the first answer are the baseline of the
    # check of the timer; the line has to exist for the comparison below.
    first_ticks = {
        int(match.group(1)): int(match.group(2))
        for match in SMP_CPU.finditer(first)
    }

    # --- the workers: every core takes work
    workers = answer(1)
    worker_cpus = {int(m.group(1)) for m in re.finditer(r"smp: worker \d+ on cpu (\d+)", workers)}
    for cpu in range(MACHINE_SMP):
        expect(
            f"a worker ran on the core {cpu}",
            cpu in worker_cpus,
            workers,
        )
    expect(
        "every worker is done",
        re.search(r"smp: 8 worker\(s\) done", workers) is not None,
        workers,
    )

    # --- the interrupt path between the cores
    ping = answer(2)
    expect(
        "the ping names the core and the IPI count",
        re.search(r"smp: ping cpu \d+: ipi count \d+ -> \d+", ping) is not None,
        ping,
    )
    expect("the ping answers its own core", "smp: ping ok" in ping, ping)

    # --- the floating point state of a task (K9)
    #
    # The parent and the two children keep a pair of doubles in the XMM
    # registers across a loop that the scheduler preempts many times. The
    # arithmetic is exact, so the three lines are the registers of three
    # tasks; with two cores the tasks are spread over both, and a core whose
    # CR4 does not enable the units (the AP trampoline) would fault here
    # instead of printing.
    fpu = answer(3)
    expect(
        "a task keeps its floating point registers across the switches",
        "FPU: parent 1.000000000000 1.000000000000" in fpu
        and "FPU: child 3 3.000000000000 0.333333333333" in fpu
        and "FPU: child 7 7.000000000000 0.142857142857" in fpu,
        fpu,
    )
    expect(
        "a new image of execve starts with the clean state",
        "FPU: state 037f 1f80" in fpu,
        fpu,
    )
    expect(
        "the tasks of the FPU test all finish on the two cores",
        "FPU: all children ended, 0 failure(s)" in fpu and "the program exited with 0" in fpu,
        fpu,
    )

    # --- the clock of every core after the load
    last = answer(9)
    expect("the second report checks the queues", "smp: queues consistent" in last, last)
    last_ticks = {
        int(match.group(1)): int(match.group(2))
        for match in SMP_CPU.finditer(last)
    }
    for cpu in range(MACHINE_SMP):
        expect(
            f"the core {cpu} answered its ticks both times",
            cpu in first_ticks and cpu in last_ticks,
            f"first {first_ticks}, last {last_ticks}",
        )
        expect(
            f"the ticks of the core {cpu} moved",
            cpu in first_ticks and cpu in last_ticks and last_ticks[cpu] > first_ticks[cpu],
            f"the core {cpu}: {first_ticks.get(cpu)} -> {last_ticks.get(cpu)}",
        )

    # --- the lines of the machine (ADR 0012, K8)
    #
    # `smp irq` before the move: the table of the I/O APIC names a core for
    # every line, and the count of the two lines per core says where they
    # arrived. The timer of the PIT is the line of the core 0, and it is the
    # only one: a line delivered twice would be a 8259 that was not masked.
    lines = answer(5)
    expect(
        "the report names the I/O APIC and the masked 8259",
        re.search(
            r"smp: the I/O APIC at 0x[0-9a-f]+, \d+ line\(s\), the 8259 is masked", lines
        )
        is not None,
        lines,
    )
    expect(
        "the entry of the timer names the vector and the core",
        re.search(r"smp: line timer: isa irq 0 -> gsi \d+, vector 0x20, cpu 0", lines) is not None,
        lines,
    )
    expect(
        "the entry of the keyboard names the vector and the core",
        re.search(r"smp: line keyboard: isa irq 1 -> gsi \d+, vector 0x21, cpu 0", lines)
        is not None,
        lines,
    )
    timer_line = re.search(r"smp: irq 0x20 \(timer\):((?: cpu \d+ \d+)+)", lines)
    timer_counts = {}
    if timer_line is not None:
        timer_counts = {
            int(m.group(1)): int(m.group(2))
            for m in re.finditer(r"cpu (\d+) (\d+)", timer_line.group(1))
        }
    expect(
        "the timer arrives on the core 0 and nowhere else",
        timer_counts.get(0, 0) > 0
        and all(timer_counts.get(cpu, -1) == 0 for cpu in range(1, MACHINE_SMP))
        and len(timer_counts) == MACHINE_SMP,
        lines,
    )

    # --- the wake of a core (K8)
    #
    # The command stops the clock of the other core, so the only way a task
    # can begin there is the interrupt of this one; the counters of the port
    # say how many did, and the clock is started again before it returns.
    wake = answer(6)
    wake_target_match = re.search(
        r"smp: wake: (\d+) task\(s\) of (\d+) started, (\d+) of them on cpu (\d+)", wake
    )
    wake_target = int(wake_target_match.group(4)) if wake_target_match is not None else -1
    wake_on_target = int(wake_target_match.group(3)) if wake_target_match is not None else 0
    expect(
        "the experiment puts its tasks on the target core",
        wake_target_match is not None and wake_target >= 0 and wake_on_target > 0,
        wake,
    )
    wake_pair = re.search(r"smp: wake: the kernel handed (\d+) -> (\d+) task\(s\) to another core", wake)
    expect(
        "the kernel hands the tasks of the experiment to the other core",
        wake_pair is not None and int(wake_pair.group(2)) > int(wake_pair.group(1)),
        wake,
    )
    ipi_pair = re.search(
        rf"smp: wake: cpu {wake_target} started (\d+) -> (\d+) task\(s\) before its tick", wake
    )
    expect(
        "the other core starts them before its tick",
        wake_target >= 0 and ipi_pair is not None and int(ipi_pair.group(2)) > int(ipi_pair.group(1)),
        wake,
    )
    tick_pair = re.search(
        rf"smp: wake: the ticks of cpu {wake_target} went (\d+) -> (\d+) with its clock stopped", wake
    )
    expect(
        "the clock of the other core did not move during the experiment",
        wake_target >= 0 and tick_pair is not None and tick_pair.group(1) == tick_pair.group(2),
        wake,
    )
    expect(
        "the experiment says the tasks woke before the tick",
        wake_target >= 0
        and f"smp: wake ok: the tasks of cpu {wake_target} started by the ipi, before its tick" in wake,
        wake,
    )
    expect(
        "every task of the experiment finished",
        re.search(r"smp: wake: \d+ task\(s\) done", wake) is not None,
        wake,
    )
    expect(
        "the clock of the other core runs again",
        wake_target >= 0 and f"smp: wake: the clock of cpu {wake_target} is running again" in wake,
        wake,
    )

    # --- the keyboard of the machine on the core it was sent to
    #
    # The line is moved to the core 1, the monitor presses Shift three times
    # (the key that raises the line and types nothing) and the count of the
    # interrupt of the keyboard moves on that core and not on the core 0.
    move = answer(7)
    expect(
        "the keyboard line moves to the second core",
        re.search(r"smp: the keyboard line is now on cpu 1 \(gsi \d+, vector 0x21\)", move)
        is not None,
        move,
    )
    after_keys = answer(8)
    expect(
        "the report has the line of the keyboard on the second core",
        re.search(r"smp: line keyboard: isa irq 1 -> gsi \d+, vector 0x21, cpu 1", after_keys)
        is not None,
        after_keys,
    )
    key_line = re.search(r"smp: irq 0x21 \(keyboard\):((?: cpu \d+ \d+)+)", after_keys)
    key_counts = {}
    if key_line is not None:
        key_counts = {
            int(m.group(1)): int(m.group(2))
            for m in re.finditer(r"cpu (\d+) (\d+)", key_line.group(1))
        }
    expect(
        "the keyboard arrives on the core the line was sent to",
        key_counts.get(1, 0) >= 3
        and all(key_counts.get(cpu, -1) == 0 for cpu in range(MACHINE_SMP) if cpu != 1)
        and len(key_counts) == MACHINE_SMP,
        after_keys,
    )
    timer_after = re.search(r"smp: irq 0x20 \(timer\):((?: cpu \d+ \d+)+)", after_keys)
    timer_after_counts = {}
    if timer_after is not None:
        timer_after_counts = {
            int(m.group(1)): int(m.group(2))
            for m in re.finditer(r"cpu (\d+) (\d+)", timer_after.group(1))
        }
    expect(
        "the timer stays on the core 0 after the move",
        timer_after_counts.get(0, 0) > 0
        and all(timer_after_counts.get(cpu, -1) == 0 for cpu in range(1, MACHINE_SMP))
        and len(timer_after_counts) == MACHINE_SMP,
        after_keys,
    )

    # --- the guards of the bring-up (the reboot debt of 2.6)
    #
    # `smp again` asks for a second install of the trampoline and a second
    # bring-up. The guards answer both with a line and no work: a second call
    # is what a wild jump into the code of the boot looked like on the metal,
    # and the next report has to show the same cores with the clock moving.
    again = answer(10)
    expect(
        "the second install of the trampoline is ignored",
        "the AP trampoline is installed once" in again,
        again,
    )
    expect(
        "the second bring-up is ignored",
        "smp init called again, ignored" in again,
        again,
    )
    for cpu in range(MACHINE_SMP):
        expect(
            f"the core {cpu} is still there after the second bring-up",
            core_line(cpu).search(again) is not None,
            again,
        )
    expect("the queues are consistent after the second bring-up",
           "smp: queues consistent" in again, again)

    healthy = answer(11)
    healthy_ticks = {
        int(match.group(1)): int(match.group(2))
        for match in SMP_CPU.finditer(healthy)
    }
    expect(
        "every core still ticks after the second bring-up",
        len(healthy_ticks) == MACHINE_SMP
        and all(healthy_ticks.get(cpu, 0) > last_ticks.get(cpu, 0) for cpu in range(MACHINE_SMP)),
        healthy,
    )

    return checks


def main(argv: list) -> int:
    parser = argparse.ArgumentParser(description="the smoke test of the SMP x86-64 port")
    parser.add_argument("--build", default=DEFAULT_BUILD, help="the build with KERNEL_SMP on")
    parser.add_argument("--image", default=DEFAULT_IMAGE, help="the image with /bin of the disk")
    parser.add_argument("--timeout", type=float, default=60.0, help="the seconds the machine gets")
    parser.add_argument(
        "--seconds",
        type=float,
        default=15.0,
        help="the shortest session: the second smp reads a clock that moved",
    )
    parser.add_argument("--verbose", action="store_true", help="print the console of the machine")
    args = parser.parse_args(argv)

    loader = os.path.join(args.build, "loader32.elf")
    kernel = os.path.join(args.build, "microos64.bin")

    for path in (loader, kernel, args.image):
        if not os.path.isfile(path):
            print(f"missing {path}: run make x86-smp-build x86-disk", file=sys.stderr)
            return 2

    # The commands of the session do not write the volume, but the copy keeps
    # the image of the build untouched if a future command does; it is the
    # same rule the smoke of one core follows.
    run_image = os.path.join(args.build, "programs-smp-smoke.img")
    shutil.copyfile(args.image, run_image)

    try:
        output = run_machine(loader, kernel, run_image, args.timeout, args.seconds)
    except FileNotFoundError:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2
    finally:
        if os.path.exists(run_image):
            os.remove(run_image)

    if args.verbose:
        print(output)

    checks = check(output)
    failed = [item for item in checks if not item[1]]

    print(f"Micro OS — the smoke test of the {MACHINE_SMP}-core x86-64 port")
    print("=" * 60)
    for name, ok, detail in checks:
        print(f"  {' ok ' if ok else 'FAIL'}  {name}")
        if detail and not ok:
            print(f"          {detail.replace(chr(13), '')}")

    print("=" * 60)
    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s) did not pass")
        print("--- the console of the machine ---")
        print(output)
        return 1

    print(f"OK: {len(checks)} check(s) passed")
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
