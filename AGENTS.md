# AGENTS.md

Guidance for coding agents working in this repository. The human-facing
documentation is `README.md`, `CONTRIBUTING.md` and `docs/`; this file is the
short version of what an agent needs before touching code.

## What this is

Micro OS: a Linux-like kernel for small machines. Scheduler, syscall ABI,
VFS, `/proc`, `/dev`, MicroFS, libc subset, shell, HTTP, NTP and telnet — the
same sources on three machines: the M5Stack StickC Plus2 (ESP32, ESP-IDF and
FreeRTOS), a Linux process (the tests and the simulator) and bare metal on
x86-64 in QEMU. The board is one port of several, not the project.

Three builds from one tree:

* **host** — plain CMake + GCC on Linux: unit tests and a simulator. The main
  development loop; no hardware and no ESP-IDF involved.
* **x86-64** — bare metal in QEMU (`make x86-build`, `make x86-run`,
  `make x86-smoke`), a port with its own loader and no libc under the kernel.
* **ESP32** — the same sources as an ESP-IDF v5.3 project.

Current state: `2.0.0` "Composition" is the current release - the machine of
its user: the policy of the MMU, a `fork` that copies the pages, the groups and
the `setuid` bit, a desktop that starts with the machine, DHCP on the wire of a
laptop and the stick that is the disk (`docs/releases/2.0.md`). `1.3.0` stays
the release of the many cores - `KERNEL_SMP` stays off by default and the
x86-64 machine of QEMU starts both of its processors with it on. From `1.2.0`
the board is a compatibility port (ADR 0018); the many cores are x86-64 and the
host substrate. The roadmap of the platform and of the kernel is
`docs/roadmap.md`.

## The rule that matters most

**The kernel knows nothing about hardware.** `components/kernel/` is portable
C11 with zero ESP-IDF dependencies and talks to the platform only through
`kernel/port.h`. Everything hardware-specific lives in `ports/port_host/` or
`components/port_esp32/` (and in drivers, which the host build can stub).
If a change puts `esp_*`, FreeRTOS or a pin number into `components/kernel/`,
the change is wrong.

Corollaries:

* Never call libc `printf`/`malloc` from kernel code — use `klog`, `kmm_alloc`.
* A kernel test that needs real hardware means platform and portable code got
  mixed.

## Layout

| Path | Contents |
|---|---|
| `components/kernel/` | boot levels, log, panic, version, tasks, sched, kmm (allocator + slabs), vfs, kmod, ksys (syscall table/ABI) |
| `components/board/` | board description (SoC, flash, PSRAM, pins) |
| `components/drivers/` | display (ST7789v2), input, buzzer, led, imu, rtc, battery, mic + `Kconfig` |
| `components/kshell/` | command interpreter and the built-in commands (`kshell_files.c`, `kshell_memtest.c`, `kshell_mfetch.c`) |
| `components/init/` | the init process: the scripts of `/etc/init.d`, each in a task of its own |
| `components/config/` | the configuration of `/etc`, persisted in the NVS |
| `components/net/` | the HTTP client and the clock of NTP |
| `components/pkg/` | the installer of x86-64: the index, the signature, the database and `pkg` |
| `components/mfs/` | MicroFS on flash (DATA/META/INFO sections) + VFS adapter `mfs_vfs.c` |
| `components/procfs/`, `components/devfs/` | virtual filesystems |
| `components/graphics/`, `components/font/` | console on the TFT, 5x7 font, framebuffer drawing |
| `components/telnet/` | shell over TCP port 23 (protocol part is host-testable) |
| `components/libc/` | libc subset over the syscall ABI |
| `components/wifi/` | portable station core + ESP32 radio |
| `components/port_esp32/` | ESP32 implementation of `kernel/port.h` |
| `ports/port_host/` | Linux port, simulator, host PSRAM pool |
| `ports/port_x86_64/` | QEMU x86-64 port: loader, IDT/PIT, context switch, shell |
| `ports/port_null/` | the port that is not a machine: linked by the checks |
| `main/` | firmware entry point (`app_main`, init, self test, hardware doctor) |
| `tests/` | unit tests, own framework (`framework/ktest.h`), corpus `tests/corpus/` |
| `tools/` | `console.py`, `device-test.sh`, `sim_smoke.py`, `integrity_check.py`, `bundle.sh` |
| `docs/` | architecture, roadmap, memory layout, syscall ABI, phases, ADRs, hardware notes |

Useful headers to read first: `kernel/port.h`, `kernel/boot.h`,
`kernel/ksys.h`, `kernel/vfs.h`, `kernel/kmm.h`, `kernel/kmod.h`.

## Commands

The full reference is in `commands.md` (`commands_ru.md`); the short version:

```bash
make test                      # build + run unit tests (host)
make test-tsan                 # the same under the race detector
make x86-smoke                 # boot the kernel on x86-64 in QEMU
make sim                       # run the kernel simulator
make smoke                     # boot the simulator and check its answers
make integrity                 # repo checks: bundle, images, partitions, git, hygiene, format
make release-tag TAG=vX.Y.Z    # tag a commit the cloud's `ci` run has passed
make ci                        # build, test, test-asan, smoke, integrity
make format                    # clang-format the C sources
make idf-build                 # ESP32 firmware (needs ESP-IDF exported)
make idf-flash / idf-monitor / idf-size
make bundle                    # dist/ with firmware + flash.sh
```

Direct host build (what `make` does):

```bash
cmake -B build-host -S . -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

Device build on this machine (ESP-IDF is a **sibling** of the repo):

```bash
. ../esp-idf/export.sh
idf.py set-target esp32        # once
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

`make idf-build` finds ESP-IDF on its own: `$IDF_PATH`, then `../esp-idf`
(sibling of the repo), then `~/esp/esp-idf`. Point it elsewhere with
`IDF_EXPORT=/path/to/export.sh`. It fails with a clear message when no ESP-IDF
is found.

Requirements: `cmake`, `ninja` (make targets use `-G Ninja`), `gcc`, `python3`;
ESP-IDF brings its own toolchain and Python env. On this machine ESP-IDF v5.3
lives in `../esp-idf` (a sibling of this tree) and its env is
`~/.espressif/python_env/idf5.3_py3.14_env`. The device build writes
`build/compile_commands.json`; the repo root has a `compile_commands.json`
symlink to it so clangd (and Serena) resolve symbols with the real target flags.
A checkout that moved to a new path has to be registered once — `install.sh
esp32` does it — otherwise `export.sh` asks for the toolchains of the chips
nobody builds.

## Code conventions

* C23. No C++, no GNU extensions in the portable kernel; a port that needs a
  compiler extension sets `gnu23` on its own target, not globally. Rust only as
  an island behind a C ABI, with an ADR (0058).
* 4 spaces, max 100 columns, no tabs, LF, trailing newline (enforced by
  `make integrity`).
* `-Wall -Wextra -Werror`: warnings are errors.
* Prefixes: `k_` kernel, `board_` board, `drv_` driver, `port_` platform,
  `mfs_` filesystem, `ksys_`/`KSYS_` syscalls, `klog` logging.
* Globals: `g_` prefix plus a unit suffix (`_s`, `_ms`, `_kb`).
* Include guards: `MICRO_OS_<PATH>_H`.
* Style is in `.clang-format` (LLVM base, Linux braces); do not reformat by
  hand, run `make format`.
* Comments explain *why*, in whole sentences; the codebase reads like prose.
* English is canonical; Russian translations are `*_ru.md` and may lag.

## Tests

* Framework: `tests/framework/ktest.h` — `KT_CHECK`, `KT_CHECK_INT_EQ`,
  `KT_CHECK_STR_EQ*`, no external dependencies.
* Adding a test case needs four touches:
  1. `tests/cases/test_<thing>.c`,
  2. the `void test_<thing>(void);` declaration in `tests/include/tests/tests.h`,
  3. the call in `run_tests()` in `tests/src/main.c`,
  4. the file in `add_executable(microos_tests ...)` in `tests/CMakeLists.txt`.
* Tests run inside a real kernel task, so they exercise the task API.
* `tests/corpus/vectors.txt` holds the fixed numbers (including negatives and
  boundary values) shared by the tests; new numeric behaviour should reuse it.
* Kernel behaviour without a test is unfinished work.
* Sanitizers: `make test-asan` and `make test-tsan` (race detector).

## Syscalls and ABI

`components/kernel/include/kernel/ksys.h` is a frozen contract: numbers are
never reused or reordered, new calls take the next free number. The ABI is
documented in `docs/syscall-abi.md` and covered by `tests/cases/test_ksys*.c`.
Changing it is an architectural change (see below).

## Docs and decisions

* `docs/roadmap.md` — phases and open items; the place to look for "what next".
* `docs/architecture.md` — design, boot levels, locking model, resource budget.
* `docs/phases/phase<N>.md` — what a phase delivered, which bugs it cost.
* `docs/adr/` — architecture decision records; a significant change needs one.
* `docs/ports/esp32/hardware.md` — pinout and board quirks; read before
  writing a driver.
* `docs/memory.md`, `docs/libc.md`, `docs/syscall-abi.md` — contracts worth
  not breaking.

## The gate of a release is the cloud

`ci.yml` runs the same list as `make ci` (test, valgrind, asan, tsan, smp, the
minimal subset, smoke, coverage, the QEMU gates) on every push to `mainline`
and `release_candidate`. That run is the gate of a release; `make ci` on a
laptop is a development loop and costs half an hour of the host the person is
using, and a gate that depends on the load of the machine produces failures of
the machine and nobody believes the green either way. `make release-tag
TAG=vX.Y.Z` asks GitHub for the `ci` run of the exact commit and refuses the
tag unless it is green; the release workflow tests the tag once more before it
publishes.

## A lane runs its own gate before it reports

The owner's rule of 5 December 2026: **a lane does not hand in work it has not
put through the cloud.** Pushing is the start of the work, not its end.

* after the local gates, the lane pushes its branch and the **same commit**
  goes through `ci.yml` - the cloud is the gate of a release, and a branch that
  never ran there is a guess;
* the lane reads the failure of its own run and fixes it: the steps of the
  container (clang, mtools, OVMF, the temporary directory) are part of the
  work, not somebody else's problem;
* a lane that cannot push (the harness sometimes refuses `git push`) says so in
  one line and asks the pilot to push the exact commit, then watches that run;
* "green locally" is not a report. The report names the run: its number, its
  conclusion, and what the lane changed after it went red.

The same holds for the pilot: a tag is placed only on a commit whose run is
green, and a red run is fixed, not re-run.

## A handover image is tested as it is

**A handover image is tested as it is.** Intermediate and side gates may run
without graphics (`-nographic`, console) — that is faster. But the final gate
before handing an image to a person is **exactly the file** that is handed over
(`build-uefi/stick.img`, verified by `sha256`), booted into the **desktop**,
with commands typed in **`term`**; the proof is a `screendump`, not `exit 0`. A
gate that checks a different artifact or a different session (the serial
console) is not a final gate — that is how the `term-commands` mechanism was
"green" in December 2026 while breaking `term` on the owner's laptop.

## Commits

Linux style, one logical change per commit, area prefix, first line <= 72 chars
without a trailing dot, body explains *why*:

```
kernel: add task priority inheritance
vfs: fix path lookup for trailing slash
drivers: fix i2c timeout on mpu6886
```

**An agent never signs a commit with a model.** `Co-authored-by:` names a person
who wrote part of the change, never a model, an editor or a script; the work of
an assistant belongs to the person who directed it (ADR 0060, `NOTICE.md`).

Branches: `mainline` is always green, `release_candidate` feeds releases,
features go to `feature/<what>`, fixes to `fix/<what>`. Tags `vX.Y.Z`
publish a release; `vX.Y.Z-pre` is a pre-release and must match the kernel
version.

## Locking and concurrency (easy to get wrong)

* The panel SPI is one hardware resource: every drawing/flush/offset/rotation
  call takes the recursive display lock.
* The filesystem is one state: every public `mfs_*` call takes a recursive
  `k_mutex` (it blocks the task, it does not spin). Open file position/flags
  live in the descriptor, not in the FS.
* The allocator is behind one lock (`kmm`), the host PSRAM pool behind a mutex.
* The scheduler keeps a run queue and a `struct k_cpu` per core
  (`KERNEL_SMP`, off by default) under `k_cpu_lock()`, which is the critical
  section of the port with the kernel's own nesting. It is dropped before a
  sleep, a switch and the charge of a tick, and only the scheduler writes
  `struct task::cpu` - a running task never moves (ADR 0012).
* Error-code translation happens only in `components/mfs/src/mfs_vfs.c`;
  filesystem codes and syscall codes are not identical.

## Hardware and resource limits

* No MMU: no memory protection, `fork()` temporarily shares the parent memory
  and re-runs the parent program (see README "Known limitations").
* Flash: 8 MB — two application slots of 1.125 MiB (`ota_0`/`ota_1`), `progs`
  132 KiB, MicroFS 5.56 MiB (ADR 0022); an update is over USB with a rollback
  (`partitions.csv`, checked by `make integrity`).
* Internal SRAM ~100 KB is scarce: big buffers go to PSRAM, kernel/drivers get
  internal RAM, 48 KB is reserved from applications.
* Board quirks: no PMIC (`HOLD` G4 must be high after wake), RTC needs a backup
  battery, LED and IR share G19, one power + two user buttons.

## Repo hygiene

* Generated and must not be committed: `build*/`, `sdkconfig`, `sdkconfig.old`,
  `dist/`, `compile_commands.json`, `.serena/cache`, `esp-idf/`.
* `.serena/project.yml` and `opencode.jsonc` are project-local tooling config
  (Serena MCP with clangd for symbol navigation); they are safe to keep.
* `make integrity` also checks git objects, UTF-8/LF, trailing whitespace,
  tabs, line length and clang-format — run it before claiming a task is done.

## Where to go next (snapshot)

Open items from `docs/roadmap.md`:

* Phase 5 is done; the demo applications are not in this tree (a repository of
  their own).
* The kernel roadmap: the host machine boots the whole system, then programs
  (`execve`), protection, and the port for a processor with an MMU.
* Phase 7: `execve` and a format of the programs, per-file mode bits and
  owners, a real `fork()` with its own address space.
* Phase 8: NTP at the boot with a time zone in `/etc`, an HTTP server, MQTT,
  OTA (the flash has to be repartitioned first).
* Phase 9: the RTC alarm and deep sleep, the microphone, `drv_ir`, a factory
  reset, the enclosure modes.
* K8 (many cores): the pilot is closed in `1.3.0` (`KERNEL_SMP` off by
  default, the run queues per core, the big kernel lock, the AP bring-up of
  x86-64, `make x86-smp-smoke` and `make soak-smp`; the host gate of
  `make test-smp`/`test-tsan`/`soak-host`). What is still open - the I/O
  APIC, the wake IPI of the scheduler, the FPU state, a guard page - is the
  K8 table of `docs/debts.md`; the decision is ADR 0012.

## Subagents

**Every** subagent runs on a **free model of the tariff** - a model whose price
is zero - and the free models are two families with one difference that decides
the order: `opencode-go/*-free` has **no usage limit**, `opencode/*-free` has
one. So the first choice is `opencode-go/*-free`; an `opencode/*-free` model is
the fallback for the day the go list answers "this model is not available in
your country" or refuses the request, not the default. The named agents of
`.opencode/agents/` carry their model in the frontmatter and follow the same
order. The names change often; the fresh list is the console of the
organisation,
`https://opencode.ai/console/org_01M5DMN4878N24E7VNZT19HA36/models?filter=free`
(every entry marked `Free` with a zero price), and `tools.opencode.models(type:
"chat")` filtered by a zero price is the same list as the harness sees it. The
only exception is an instruction from the owner for that run: "use this model"
or "the same model as yours". **A lane that spawns its own subagents passes
`model` on every call**, with an `opencode-go/*-free` name: a call without the
field can rise on a paid default, and one such call spends the limit of the
owner - the same rule as a lane of the pilot, one level down. The brief names the files, the constraints and
the command that decides "done"; the answer is a report, not a transcript.

## Tool economy (measured, 24 November 2026)

A day of the autopilot, 171 agent sessions: 38 093 tool calls and **69 MB of
tool output** (about 17 M tokens). Where it went, and what to do about it:

| Tool | Calls | Output | Median | What it means |
|---|---|---|---|---|
| `shell` | 27 154 | 48 MB | 0.8 KB | mostly `make` and QEMU logs, one line each |
| `read` | 2 503 | 19.6 MB | 4.4 KB | whole files, and **64 % of the bytes are in calls over 10 KB** |
| `grep` (the tool) | 54 | 0.1 MB | 0.9 KB | cheap, and underused |
| a `grep` inside `shell` | — | 18 MB (26 %) | — | filtering a log that is bigger than the answer |

The grep *tool* costs nothing. What costs is reading a file whole and dumping a
log without a filter. The rules that follow from the table:

* **`grep -n` first, `read` with `offset`/`limit` after**: a file of 400 lines
  read whole is 20 KB; the three lines a question is about are 0.3 KB.
* **Cap at the source**: `| tail -5`, `grep -m 3`, `grep -c`. A build log is
  never the answer, the last line of it is. `make ... 2>&1 | tail -3` beats
  `make ... > /tmp/log; grep -aE ... /tmp/log`.
* **The `grep` tool with `include` and `limit`** rather than `grep -r` in a
  shell: the first filters by glob and caps, the second walks `build*/`,
  `dist/` and the vendored trees.
* **One script per task, not ten calls**: a heredoc that does the work costs
  one command text; ten small calls cost ten, each re-sent with the context.
* **A subagent for exploration**, whose report is the only thing that comes
  back, and whose own reads stay in its context.
* **An achievement is not a gate.** `docs/achievements.md` holds what a person
  can see - the desk that comes up, the photograph in the panel's colours, the
  device computing a hundred thousand operations - each with "done when", the
  gates that prove it, the date it was earned and the `make demo-<x>` that
  shows it. The Minecraft rule: the gate is the crafting table, the lane is the
  pickaxe, the achievement is "Diamonds!". **An achievement never blocks a
  release** - a version may ship with one still open. What it must never be is
  invisible: an achievement nobody can see is not an achievement, and a gate
  that cannot fail is not a gate.
* **A memory defect outside the kernel may become a Rust island.** The rule of
  the owner (3 December 2026): the kernel stays C - it is the readable, portable
  centre of the project - but when a memory error lives **outside** it (a
  program, a parser, a driver) and survives two honest attempts in C, the code
  may be rewritten or extended in Rust, as an island behind a C ABI with its
  ADR (0058). What this buys is the class of defect we actually met this week:
  a write past a frame (`+187`, `+121` bytes), a read past a vector, a NULL
  dereference, a stack that reached its guard page. What it does not buy is a
  logic defect - a swapped frame, a wrong `SLP_TYP`, a resume that returns to
  the wrong place - so the rule is about memory, not about taste.
* **A hang can be a stale build.** Two lanes lost half a day to `x86-smoke`
  freezing at `rm -r /many` after a one-constant change; on a clean build the
  same code runs 440/440 five times. The rule is older than the lesson: after a
  merge or a `git checkout`, `rm -rf build-*` before a gate, and never call a
  red real until the build is clean. The other half of the day's lesson: the
  same instrumentation showed the shell task's stack close to its guard page,
  which is a debt even when nothing hangs.
* **`tools/handoff.py`** is the first command of a session that comes back to
  the tree: the branch, the lanes with commits the release branch does not
  have, the merges of the last day, the open debts and the end of
  `autopilot/STATE.md`, in one screen. The lanes write their report to
  `docs/lanes/<lane>.md` (the shape is in `docs/lanes/README.md`) - a report
  read when needed, not a chat message paid for on every turn. A vector index
  over this tree was considered and set aside: the corpus is small enough for
  `grep`, which is also exact, and a second index drifts from the files it was
  built from.

Serena (`opencode.jsonc`, clangd through `compile_commands.json`) answers a
symbol question in ~1 KB and is the right tool for "where is this defined";
it needs an index per checkout, and the worktree of a lane has none until it
builds - which is why the day above was grep and not Serena.
