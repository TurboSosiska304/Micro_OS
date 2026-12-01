# sh-basics: the basic commands of a person's /bin/sh

branch `feature/sh-basics` at `<COMMIT>`, base `e741f582`, not merged.

| Gate | Result |
|---|---|
| `make test` | 6/6 |
| `make integrity` | 35 checks, OK |
| `make x86-smoke` | 440/440 |
| `make x86-sh-smoke` | 21/21 |
| `make x86-sh-power-smoke` | 8/8 |
| `make x86-sh-basics-smoke` | 20/20 |

| Command | Works | Proof | Exit code |
|---|---|---|---|
| `uname` | yes | `uname` prints `MicroOS`; `uname -a` prints system + machine | 0 |
| `uptime` | yes | prints `up ... s, ... ticks` from `/proc/uptime` | 0 |
| `ps` | yes | prints `pid  prio  state     name` table from `/proc/tasks` | 0 |
| `sleep N` | yes | `sleep 1` returns after ~1s | 0 |
| `kill [-9] PID` | partial | `kill 99999` -> non-zero, clear "No such process"; `kill -9 1` -> non-zero, clear "SIGKILL (9) is not supported by this kernel"; `kill` no args -> non-zero | 0 on success, !=0 on error |
| `free` | yes | prints kernel heap / psram / filesystem from `/proc/meminfo` | 0 |
| `clear` | yes | emits ANSI clear/home, exits 0 | 0 |
| `shutdown [-r|-h|-P]` | yes | `--help` prints usage; wraps `reboot`/`halt`/`poweroff` syscalls (same clean path as existing programs) | 0 on --help, !=0 on bad arg |
| `sync` | yes | calls `KSYS_SYNC` (new syscall 58, `k_power_sync()`), exits 0 | 0 |
| `mount` | honest stub | no mount syscall in ABI; prints clear "not supported: no mount syscall in the ABI" and what is needed | 0 on --help, !=0 otherwise |
| `umount` | honest stub | no umount syscall in ABI; prints clear message and what is needed | 0 on --help, !=0 otherwise |
| `df` | honest stub | no statfs/mount-list syscall in ABI; prints clear message and what is needed | 0 on --help, !=0 otherwise |

Negatives proved by `x86-sh-basics-smoke`: `kill 99999` exits non-zero with clear "No such process"; `kill -9 1` exits non-zero with clear SIGKILL-not-supported message; `kill` with no args exits non-zero; `sleep abc` exits non-zero.

## What was not done and why

- `mount`/`umount`/`df`: no `KSYS_MOUNT`/`KSYS_UMOUNT`/`KSYS_STATFS` (or `/proc/mounts`) in the ABI. VFS has kernel-internal `vfs_mount`/`vfs_umount`/`vfs_statfs` but no userland syscall. Adding them needs new syscall numbers, ABI docs, userland wrappers, and tests - not faked. Stubs report the missing ABI clearly.
- `kill -9` / SIGKILL: kernel signal set has no SIGKILL (signals are INT/PIPE/TERM/CHLD/CONT/STOP/TSTP). The command reports this honestly; adding SIGKILL needs kernel signal-slot/state handling.

## ABI/libc change

- Added `KSYS_SYNC = 58`, `KSYS_COUNT = 59` in `kernel/ksys.h`, registered `sys_sync` in `ksys.c` calling `k_power_sync()`, added `ksys_sync()` wrapper, documented in `docs/syscall-abi.md`, updated `tests/corpus/abi.txt` and `tests/cases/test_ksys.c`. Userland `sync()` wrapper in `components/libc/user/src/syscall.c`, declared in `ulibc.h` and `unistd.h`. Requested by `sync` program.

## Proof

`make x86-sh-basics-smoke` — 20 checks, live image booted into `/bin/sh` (no `shell=kshell`), each command exercised, negatives verified. QEMU run under `flock /tmp/microos-qemu.lock`.

Open: mount/umount/df/statfs ABI; SIGKILL support in kernel signal path.
