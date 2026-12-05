# Lane: fork-smoke

- Branch: `fix/fork-smoke`
- Base: `f461efb8` (`origin/release_candidate`, 3.1.0)

## Gate

| Gate | Result |
|---|---:|
| `make fork-smoke` | PASS, 13/13 (`fork (pid 11) shares 16404 page(s) in 865 us (tables 703 us)`, ceiling 1000 us; `the task (pid 11) copied 5 page(s) on write`) |
| `make test` | PASS, 6/6 (29.68 s) |
| `make test-tsan` | PASS, 6/6 (138.45 s) |
| `make mmu-smoke` | PASS, 53/53 |
| `make x86-isolation-smoke` | PASS, 17/17 |
| `make x86-smoke` | PASS, 445/445, RESULT: PASS |
| `make integrity` | PASS, 38 checks + wiki 214 links |

## What changed

| What changed | Number / proof |
|---|---|
| Frame arena direct-mapped in shared higher half (`g_kernel_pd_high`, PD index 128, 96×2 MiB, P|W|PS|NX, no USER) | phys 64–256 MiB reachable from any CR3; fork-smoke completes 13/13 |
| Kernel frame pointer access uses direct-map VA (`paging_phys`, frame_alloc zeroing, COW/allow_kernel_write memcpy); DMA converts back to phys | same raw-phys class fixed in MOX2 libc loader (`port_x86_64_phys_ptr`) |
| Fork/COW measurement lines visible to the gate | `kdebug` -> `kinfo` for fork share line and per-task cow count |

Cause (one paragraph): `port_x86_64_frame_alloc()` zeroed a new frame through its raw physical address. Frames come from the 64–256 MiB arena, but a user space clears the 128–256 MiB identity-map entries (shared libc range) and 256–448 MiB (user window). A 64 MiB mmap touches 16384 pages and exhausts 64–128 MiB phys; the next frame (0x08000000) has no identity-map entry in the task CR3, so the supervisor memset faults (`exception 14, error 0x2 write/not-present/ring0, rip in memset, cr2=0x0000000008000000`) and the page-fault handler stops the machine — the smoke waits for a shell prompt that never comes. Proven earlier on the same code path with the captured QEMU transcript (`x86-64: the machine stops here`); fixed build passes fork-smoke 13/13.

Open: wire `fork-smoke` back into `CI_TARGETS`/`ci.yml` after merge (debt `docs/debts.md` “fork-smoke hangs (2026-12-05)”).
