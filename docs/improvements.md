# What to improve (base 2.9.0, `release_candidate` f1d3824a)

A list of proposals. Each one has a fact from the tree, a measurable effect,
and a gate. This document does not change code or gates.

## Gates

### The weak "shell reached" check in the AHCI/NVMe smokes
* Where: `tools/x86_ahci_smoke.py:231`, `tools/x86_nvme_smoke.py:224`.
* Why: the check accepts the boot as successful when `PROMPT in boot or boot != ""`
  (`expect(checks, "the second boot reaches the shell", PROMPT in boot or boot != "", boot[:200])`).
  A boot that produced any output but never reached the prompt passes this
  check; the disk smoke requires `PROMPT in first` (`tools/x86_disk_smoke.py:296`).
* What gives: a boot that hangs before the shell fails the gate instead of
  passing it on a non-empty console buffer.
* Price: S — require `PROMPT in boot` in both smokes, the same condition the
  disk smoke already uses.
* Gate: `make ahci-smoke` and `make nvme-smoke` still pass on a good image and
  fail when the prompt string is absent from the captured boot.

### The cloud runs a different gate set than `make ci`
* Where: `Makefile:261` (`CI_TARGETS += ... fork-smoke ...`) vs
  `.github/workflows/ci.yml` (no `fork-smoke` step; it does run `mmu-smoke` and
  `x86-isolation-smoke` as separate steps). Many other smokes exist in the
  Makefile (`x86-fs-smoke`, `x86-net-smoke`, `x86-sh-smoke`, about 50 `x86-*`
  targets) but are not in `CI_TARGETS` and not in `ci.yml`.
* Why: `make ci` is advertised as "the same list as `make ci` before a push"
  (`.github/workflows/ci.yml:3-4`), but the local target and the cloud steps
  diverged: `fork-smoke` is in `CI_TARGETS` (Makefile:261) and missing from the
  cloud, while the cloud runs steps (`reproducible`, the second integrity pass,
  the firmware bundle) that `make ci` does not model the same way. A gate that
  is not in the cloud is not a release gate (AGENTS.md: "The gate of a release
  is the cloud").
* What gives: one named list that both `make ci` and `ci.yml` follow, so a gate
  is either enforced by the cloud or explicitly marked as manual.
* Price: M — factor the gate list into one place (a Makefile target group or a
  documented table) and make the workflow call it or mirror it mechanically.
* Gate: `make ci` and the `ci.yml` step list cover the same named smoke/gate
  targets (diff of names is empty).

### The ESP32 firmware build cannot fail the pipeline
* Where: `.github/workflows/ci.yml:173-179` (`continue-on-error: true` on "the
  build of the firmware").
* Why: a red firmware build is reported as green by the job because the step is
  marked `continue-on-error: true`. The comment says "A red build is a note, not
  a stop" while the board is a compatibility port (ADR 0018), but the job still
  produces a "success" signal for a broken firmware build.
* What gives: a broken ESP32 build is visible as a failed check (or as a clearly
  separate non-gating job) instead of hiding inside a green pipeline.
* Price: S — move the firmware build into a separate job with an explicit name
  (`firmware (informational)`) or remove `continue-on-error` and accept the gate;
  either way the signal matches reality.
* Gate: a deliberate firmware build failure makes the check red, or the job name
  contains "informational" and is excluded from the release rule.

## Tests

### The config login/session/users code has no direct test
* Where: `components/config/src/config_login.c` (319 lines),
  `components/config/src/config_session.c` (830 lines),
  `components/config/src/config_users.c` (932 lines); `grep config_login|config_session`
  over `tests/cases/*.c` returns no matches. `tests/cases/test_config.c` exists
  but does not reference login/session.
* Why: 2081 lines of authentication, session and user-record logic are changed
  without a dedicated test. A regression in login or session persistence would be
  caught only indirectly (or by a QEMU smoke), not by a unit test that names the
  broken contract.
* What gives: a direct test names the contract for password check, session
  creation/expiry and user record read/write; a regression fails in `make test`.
* Price: M — add `tests/cases/test_config_auth.c` covering login success/failure,
  session round-trip and user record persistence over the host KV backend.
* Gate: `ctest --test-dir build-host -R config` runs the new cases and they fail
  when a login/session invariant is broken.

### `dns.c` has no test
* Where: `components/net/src/dns.c` (378 lines); no `test_dns` in
  `tests/src/main.c` or `tests/CMakeLists.txt`.
* Why: DNS packet build/parse is pure logic that runs on the host but has no
  unit test. A malformed packet or a bounds error would only show up in a net
  smoke or on real hardware.
* What gives: packet encode/decode and name-compression cases are pinned; a
  parser regression fails in `make test` without QEMU or network.
* Price: S — add `tests/cases/test_dns.c` with fixed vectors for a query/response
  round trip and a truncated-packet refusal.
* Gate: `ctest --test-dir build-host -R dns` passes and a truncated packet is
  refused by the test.

### `devfs.c` has no direct test
* Where: `components/devfs/src/devfs.c` (421 lines); no `test_devfs` in
  `tests/src/main.c` or `tests/CMakeLists.txt`.
* Why: devfs registers nodes and serves reads/writes/stat, but there is no test
  that mounts it and checks node visibility, read semantics and error codes.
  The VFS and procfs have tests (`test_vfs.c`, `test_procfs.c`); devfs is the
  sibling without one.
* What gives: a devfs regression (missing node, wrong stat, bad errno) fails in
  `make test` next to the other filesystem tests.
* Price: S — add `tests/cases/test_devfs.c` that mounts devfs on a temp VFS and
  checks `readdir`/`stat`/`read` for a known node.
* Gate: `ctest --test-dir build-host -R devfs` passes.

## Documentation

### The C standard is named C11 and C23 in the same tree
* Where: `docs/README.md:3` says "чистый C11"; `AGENTS.md:36` says "portable C11";
  `AGENTS.md:131` says "C23. No C++, no GNU extensions..."; `CMakeLists.txt:95-106`
  sets `CMAKE_C_STANDARD 23` (with fallback to 11 only when `-std=c23` is missing).
* Why: a contributor reading the docs gets two different answers. The build is
  C23-first, so the "C11" wording in README/AGENTS is stale.
* What gives: one stated standard (C23, with the existing fallback noted) in
  README and AGENTS.
* Price: S — change the two C11 words to C23 and keep the fallback note in
  AGENTS/build docs.
* Gate: `grep -n "чистый C11\|portable C11" docs/README.md AGENTS.md` returns no
  matches (or only the documented fallback sentence).

### The release index stops at 2.8 while 2.9 exists
* Where: `docs/README.md:95` says "Заметки по релизам (1.0 … 2.8)"; `docs/releases/2.9.md`
  exists; `docs/README.md:58` lists plans including `plan-2.8.md` but no
  `plan-2.9.md` while the current version is 2.9.0 (`docs/README.md:7`).
* Why: the index tells a reader the latest release note is 2.8, but 2.9 is the
  current version and has a release note file.
* What gives: the index matches the tree; a reader finds 2.9 from README.
* Price: S — update the release range to include 2.9 and add `plan-2.9.md` to the
  plan list if it exists (or note its absence).
* Gate: `docs/README.md` mentions 2.9 in the releases row and the link resolves.

## Errors and refusals

### `cd` reports a hardcoded "not found" instead of the real VFS error
* Where: `components/kshell/src/kshell_files.c:293-296`.
* Why: on `vfs_stat(path, &stat) != 0` the code prints
  `vfs_strerror(-2)` (hardcoded) instead of the actual error code. A permission
  failure, a bad path, or another VFS error is reported as "not found".
  Other commands in the same file use `path_error_text(path, rc)` /
  `microos_strerror(...)` with the real code (e.g. `ls` at 808, 824, 887).
* What gives: `cd /noaccess` reports the real reason (permission denied, etc.)
  instead of a misleading "not found".
* Price: S — capture `vfs_stat` return code and pass it through
  `path_error_text`/`vfs_strerror`, as `ls` does.
* Gate: a test that makes `vfs_stat` fail with `KERR_PERM` for a path sees a
  "permission denied" message, not "not found".

### WiFi loader TODOs carry no issue/owner address
* Where: `components/wifi/src/iwl8265_loader.c:49,764`,
  `components/wifi/include/wifi/iwl8265_loader.h:27,61` (`TODO(PRM): ...`).
* Why: four TODOs mark unconfirmed hardware facts (doorbell register, scan TLV
  layout) but only say "PRM" with no issue, ADR, or measured confirmation point.
  When the PRM is checked, there is no place in the TODO to record the answer.
* What gives: each TODO names the exact register/command to confirm and where the
  confirmation will be recorded (ADR/issue/debt row), so the TODO is actionable.
* Price: S — extend each comment with the register/field name and a pointer to a
  debt/ADR item.
* Gate: `grep -rn "TODO" components/wifi/src/iwl8265_loader.c components/wifi/include/wifi/iwl8265_loader.h`
  shows no bare TODO without a concrete confirmation target.

## Build and image

### Host tests rebuild from scratch per sanitizer/config
* Where: `Makefile:140-172` (`test` uses `$(BUILD_DIR)`, `test-asan` uses
  `$(ASAN_DIR)`, `test-tsan` uses `$(TSAN_DIR)`, `test-smp` uses `$(SMP_DIR)`,
  each with its own `cmake -B ...` configure+build).
* Why: `make ci` runs `test`, `test-asan`, `test-tsan`, `test-smp`, `test-minimal`,
  `smoke` — at least five separate CMake configure+build cycles plus host/sim
  builds. AGENTS.md notes `make ci` "costs half an hour of the host the person
  is using".
* What gives: fewer redundant compiles; the local CI loop is shorter without
  dropping a gate.
* Price: M — share a ccache-enabled build, or split "fast local" vs "full cloud"
  targets so local runs reuse objects where flags allow; keep the cloud as the
  full matrix.
* Gate: wall-clock time of the local gate target drops (measure before/after on
  the same machine) while the same test binaries still run.

### The firmware job builds the host tree twice
* Where: `.github/workflows/ci.yml:186-201` runs `make build` ("the tools of the
  host") and then `make x86-all` ("the complete machine of the x86-64 port");
  `Makefile:1062` defines `x86-all: x86-all-build build`.
* Why: `x86-all` already depends on `build`, so the workflow's explicit
  `make build` step compiles the host tree, then `make x86-all` triggers it
  again as a dependency. This duplicates work in the slowest job.
* What gives: one host build per firmware job run.
* Price: S — drop the separate `make build` step or make `x86-all` not depend on
  `build` (and let the workflow keep the explicit step); pick one.
* Gate: the firmware job log shows the host build target executed once.

## API/ABI

### `execve` argv/envp are limited to 16 words / 1024 bytes
* Where: `components/kernel/src/ksys.c:2948-2949`
  (`#define KSYS_ARGV_MAX 16u`, `#define KSYS_ARGV_BYTES 1024u`); enforced in
  `argv_copy` (3007-3045).
* Why: a command line longer than 16 arguments or 1024 bytes total fails with
  `KERR_TOOBIG`. This is smaller than typical POSIX `ARG_MAX` expectations and
  makes shell scripts with many arguments fail in non-obvious ways.
* What gives: realistic command lines work; the limit is documented as a measured
  constant.
* Price: M — raise the constants (and the stack/frame budget they imply) behind a
  measured limit, or add a new `KSYS_EXECVE2`/config path; keep the old ABI
  number and behavior stable.
* Gate: an execve with 32 small arguments succeeds in a host/kernel test; a test
  pins the old limit or the new documented limit.

## Performance

### `argv_copy` reads exec strings one byte at a time through `copy_from_user`
* Where: `components/kernel/src/ksys.c:3017-3031` (`copy_from_user(&byte, word + length, 1)`
  inside the per-string loop; comment at 2965-2969 states "read one byte at a time").
* Why: each byte of each argv/env string becomes a separate `copy_from_user` call
  (bounds check + copy). A 1024-byte argument budget means up to 1024 calls per
  string, each repeating the safety check.
* What gives: fewer copy_from_user calls per exec (copy a bounded chunk, scan for
  NUL inside it) with the same safety property.
* Price: S — copy in chunks up to the remaining room, then locate the terminator
  in the copied chunk; keep the EFAULT/TOOBIG behavior.
* Gate: a micro-benchmark or counter shows fewer `copy_from_user` calls for a
  64-byte argv string; existing exec tests still pass.

### VFS mount removal scans the mount table quadratically
* Where: `components/kernel/src/vfs.c:170-200` (outer loop over mounts, inner
  loop `for (j = 0; j < g_count; j++)` to detect a mounted child before unmount).
* Why: unmounting scans all mounts for every mount entry (`g_count` x `g_count`).
  The mount count is small today, but the code is the kind of O(n^2) scan that
  grows with mount table size and is easy to make linear.
* What gives: unmount cost is linear in mount count; code is simpler to reason
  about.
* Price: S — keep one pass: check "is child mounted below point" once per
  unmount call, not once per candidate slot.
* Gate: a test with N mounts confirms unmount still refuses a busy parent and
  succeeds for a leaf; no behavior change.

## Developer experience

### The shell prompt string is duplicated in 18 smoke scripts
* Where: `PROMPT = "microos> "` appears in 18 files under `tools/` (e.g.
  `tools/sim_smoke.py:75`, `tools/x86_smoke.py:562`, `tools/qemu_session.py:35`,
  `tools/x86_ahci_smoke.py:58`, `tools/x86_nvme_smoke.py:58`, plus 13 more).
* Why: a prompt change requires editing 18 scripts in sync. The prompt was
  already a source of breakage (the task context names `PROMPT` as a burn).
  Some scripts import helpers from `x86_smoke`/`qemu_session`, but the constant
  itself is still copied.
* What gives: one definition of the prompt; a change touches one line.
* Price: S — define `PROMPT` once (e.g. in `qemu_session.py`) and import it in
  all smoke scripts.
* Gate: `grep -rn 'PROMPT = "microos> "' tools/*.py` returns exactly 1 match.

### No single command to clean stale build dirs after merge/checkout
* Where: AGENTS.md notes "after a merge or a `git checkout`, `rm -rf build-*`
  before a gate, and never call a red real until the build is clean"; there is
  `make clean` (Makefile:122 removes `$(BUILD_DIR) $(SIM_DIR)`) but no target
  that removes the full set of build dirs (`build-host`, `build-sim`,
  `build-asan`, `build-tsan`, `build-smp`, `build-x86*`, etc.).
* Why: a stale build directory caused a real hang (documented in AGENTS.md
  "A hang can be a stale build"). The fix is known but manual and easy to forget.
* What gives: one safe command to return to a clean build state before a gate.
* Price: S — add `make clean-builds` (or extend `clean`) to remove the known
  `build-*` directories, documented in `commands.md`.
* Gate: after `make clean-builds`, no `build-*` directory remains; `make test`
  configures from scratch.
