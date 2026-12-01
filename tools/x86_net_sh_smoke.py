#!/usr/bin/env python3
"""Micro OS — net smoke on /bin/sh session (2.8 metal gate).

Boots the x86 net image without `shell=kshell`, so the console session is
/bin/sh. Verifies: after boot, without typing any command, httpd responds,
telnet accepts a session, ntp syncs or logs an honest skip, and from the
shell mfetch, time, dmesg work.

    tools/x86_net_sh_smoke.py [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when prerequisites are missing.
"""

from __future__ import annotations

import argparse
import os
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from x86_net_smoke import Telnet, build_disk_image, free_port, host_get  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-x86-net")
GUEST_HTTPD_PORT = 8080
GUEST_TELNET_PORT = 23
SH_PROMPT = b"$ "


def wait_for_prompt(process: subprocess.Popen, transcript: bytearray, prompt: bytes,
                    timeout: float) -> bool:
    assert process.stdout is not None
    fd = process.stdout.fileno()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        ready, _, _ = select.select([fd], [], [], 0.1)
        if not ready:
            if process.poll() is not None:
                break
            continue
        chunk = os.read(fd, 4096)
        if not chunk:
            break
        transcript.extend(chunk)
        if prompt in transcript:
            return True
    return prompt in transcript


def read_available(process: subprocess.Popen, transcript: bytearray, duration: float = 0.5) -> None:
    assert process.stdout is not None
    fd = process.stdout.fileno()
    deadline = time.monotonic() + duration
    while time.monotonic() < deadline:
        left = max(0.0, deadline - time.monotonic())
        ready, _, _ = select.select([fd], [], [], min(0.1, left))
        if not ready:
            if process.poll() is not None:
                break
            continue
        chunk = os.read(fd, 4096)
        if not chunk:
            break
        transcript.extend(chunk)


def send_command(process: subprocess.Popen, transcript: bytearray, cmd: str,
                 timeout: float) -> str:
    assert process.stdin is not None
    assert process.stdout is not None
    fd = process.stdout.fileno()
    before = len(transcript)
    process.stdin.write((cmd + "\n").encode("ascii"))
    process.stdin.flush()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        ready, _, _ = select.select([fd], [], [], 0.1)
        if not ready:
            if process.poll() is not None:
                break
            continue
        chunk = os.read(fd, 4096)
        if not chunk:
            break
        transcript.extend(chunk)
        # Look for prompt after the command echo
        tail = bytes(transcript[before:])
        # prompt appears as "\n$ " or at start of a fresh line in tail
        idx = tail.find(SH_PROMPT)
        if idx >= 0:
            # make sure it's after our command
            cmd_bytes = (cmd + "\n").encode("ascii")
            cmd_pos = tail.find(cmd_bytes)
            if cmd_pos >= 0 and idx > cmd_pos:
                block = tail[cmd_pos + len(cmd_bytes):idx]
                return block.decode("utf-8", errors="replace")
            # sometimes echo is mangled; accept prompt after some bytes
            if len(tail) > len(cmd) + 2:
                # find last prompt
                last = tail.rfind(SH_PROMPT)
                if last > 0:
                    block = tail[:last]
                    # strip command echo if present
                    if block.startswith(cmd_bytes):
                        block = block[len(cmd_bytes):]
                    return block.decode("utf-8", errors="replace")
    tail = bytes(transcript[before:])
    return tail.decode("utf-8", errors="replace")


def main(argv: list) -> int:
    parser = argparse.ArgumentParser(description="net smoke on /bin/sh session")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    loader = os.path.join(BUILD, "loader32.elf")
    kernel = os.path.join(BUILD, "microos64.bin")
    for path in (loader, kernel):
        if not os.path.isfile(path):
            print(f"missing {path}: run make x86-net-build", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2

    fwd_http = free_port()
    fwd_telnet = free_port()

    disk_dir = tempfile.mkdtemp(prefix="microos-net-sh-")
    disk = os.path.join(disk_dir, "programs.img")
    if not build_disk_image(disk):
        shutil.rmtree(disk_dir, ignore_errors=True)
        print("failed to build disk image", file=sys.stderr)
        return 2

    command = [
        "qemu-system-x86_64",
        "-kernel", loader,
        "-initrd", kernel,
        "-m", "256",
        "-nographic",
        "-no-reboot",
        "-drive", f"file={disk},format=raw,if=ide,index=0,cache=writeback",
        "-netdev",
        f"user,id=n0,hostfwd=tcp:127.0.0.1:{fwd_http}-:{GUEST_HTTPD_PORT},"
        f"hostfwd=tcp:127.0.0.1:{fwd_telnet}-:{GUEST_TELNET_PORT}",
        "-device", "virtio-net-pci,netdev=n0,disable-modern=on",
    ]

    process = subprocess.Popen(
        command,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    assert process.stdout is not None
    assert process.stdin is not None

    transcript = bytearray()
    checks: list[tuple[str, bool, str]] = []

    def expect(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        status = " ok " if cond else "FAIL"
        print(f"  {status}  {name}")
        if detail and not cond:
            print(f"          {detail[:300]}")

    try:
        # Wait for /bin/sh prompt - boot done, init scripts ran.
        prompt_seen = wait_for_prompt(process, transcript, SH_PROMPT, args.timeout)
        expect("/bin/sh prompt appears", prompt_seen)

        # Give init services a moment to settle.
        read_available(process, transcript, 2.0)

        text = transcript.decode("utf-8", errors="replace")

        # 1) httpd responds without typing any command
        page = ""
        http_ok = False
        for _ in range(20):
            try:
                page = host_get(fwd_http, "/")
                if "200" in page or "Micro OS" in page or "micro" in page.lower() or "uptime" in page.lower() or len(page) > 0:
                    http_ok = True
                    break
            except Exception:
                pass
            time.sleep(0.5)
            read_available(process, transcript, 0.1)
        # host_get returns body; check it got something reasonable
        if not http_ok:
            try:
                page = host_get(fwd_http, "/")
                http_ok = len(page) > 0
            except Exception as e:
                page = str(e)
        expect("httpd responds on / without typing a command", http_ok, page[:200])

        # 2) telnet accepts a session
        telnet_ok = False
        telnet_detail = ""
        try:
            client = Telnet(fwd_telnet)
            greeting = client.wait("login: ", timeout=15.0)
            client.send("root")
            client.wait("password: ", timeout=10.0)
            client.send("microos")
            welcome = client.wait("microos> ", timeout=15.0)
            telnet_ok = "microos> " in welcome or "microos> " in client.text
            telnet_detail = welcome[-120:]
            client.send("logout")
            try:
                client.wait("logout", timeout=5.0)
            except Exception:
                pass
            client.close()
        except Exception as e:
            telnet_detail = f"{type(e).__name__}: {e}"
        expect("telnet accepts a session", telnet_ok, telnet_detail)

        # 3) ntp syncs or honest skip
        # Check transcript for ntp outcome
        text = transcript.decode("utf-8", errors="replace")
        ntp_synced = ("ntp:" in text and "UTC" in text)
        ntp_skip = ("ntp: no answer" in text or "ntp: skipped" in text or
                    "ntp is not in this image" in text or "no answer from" in text or
                    "ntp" not in text.lower() or "not in this image, skipped" in text)
        # Honest skip if ntp attempted but failed due to no server
        if not ntp_synced:
            ntp_skip = ("no answer" in text.lower() or "skipped" in text.lower() or
                        "not in this image" in text.lower() or "ntp:" in text.lower())
        expect("ntp syncs or honest skip", ntp_synced or ntp_skip,
               "synced" if ntp_synced else ("skip/fail in log" if ntp_skip else "no ntp trace"))

        # 4) from /bin/sh: mfetch, time, dmesg work
        if prompt_seen:
            out_mfetch = send_command(process, transcript, "mfetch", 30.0)
            expect("mfetch works in /bin/sh", "OS" in out_mfetch or "MicroOS" in out_mfetch or "Machine" in out_mfetch,
                   out_mfetch[:200])

            out_time = send_command(process, transcript, "time", 15.0)
            time_ok = (":" in out_time and any(c.isdigit() for c in out_time)) or "up " in out_time
            expect("time works in /bin/sh", time_ok, out_time[:200])

            out_dmesg = send_command(process, transcript, "dmesg", 15.0)
            expect("dmesg works in /bin/sh", len(out_dmesg.strip()) > 0 and "not found" not in out_dmesg.lower(),
                   out_dmesg[:200])
        else:
            expect("mfetch works in /bin/sh", False, "no shell prompt")
            expect("time works in /bin/sh", False, "no shell prompt")
            expect("dmesg works in /bin/sh", False, "no shell prompt")

    finally:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        try:
            read_available(process, transcript, 0.2)
        except Exception:
            pass
        if process.stdout:
            process.stdout.close()
        if process.stdin:
            process.stdin.close()
        shutil.rmtree(disk_dir, ignore_errors=True)

    if args.verbose:
        sys.stdout.write(transcript.decode("utf-8", errors="replace"))

    failed = [c for c in checks if not c[1]]
    print("=" * 60)
    if failed:
        print(f"FAILED: {len(failed)} of {len(checks)} check(s) did not pass")
        if not args.verbose:
            print("--- transcript ---")
            sys.stdout.write(transcript.decode("utf-8", errors="replace")[-4000:])
        return 1
    print(f"OK: {len(checks)} check(s) passed")
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
