# Ten debts to close before 3.0

The owner's instruction of 30 November 2026: 2.7 and 2.8 ship, and **at least
ten debts of `docs/debts.md` are closed by 3.0**. The debts below are chosen
because each one is a small lane with a test - not a rewrite.

A debt is closed when the behaviour is in the tree **and a gate names it**;
the row of `docs/debts.md` is updated in the same change, and the `Status`
column becomes a sentence of what was done (or the row moves to the release
notes of the release that closed it).

| # | Debt | Lane | Gate | State |
|---|---|---|---|---|
| D1 | `fstat` has no call of its own | `KSYS_FSTAT` on the descriptor | host test: `fstat` of an open file names it | closed: the row was **stale** - `KSYS_FSTAT` (42) has existed since 1.5.0; what the lane added is the direct path from the descriptor (`vfs_fstat` op, `mfs_fstat`) with no walk of a path, and `test_fstat_and_exclusive` (fstat == statx of the path, size after a write, position untouched, `EBADF`, `EFAULT`, `ESPIPE` of a pipe) |
| D2 | libc knows neither the newest codes nor the directory flag | names in `strerror`, `S_IFDIR` | host test of `open` of a directory | closed: `strerror` names `EROFS` and `ETIMEDOUT` and an unknown code carries its number; `stat`/`fstat` set `S_IFDIR` from `vfs_statx.type` (1 file, 2 dir), `test_libc_user` checks `open`+`fstat`+`stat` on a directory, `strerror(ENOTSUP)` and an unknown code |
| D3 | the `x` bit of the directories of a path is not walked | every directory on the way down | host tests: 0700, 0711, 0755 | open |
| D4 | `readlink` answers `EINVAL` | a real `readlink` | host test of a link and of `EINVAL` | open |
| D5 | `printf` of a float differs from the host in precision | `dtoa` or a documented precision | host test against the host `printf` | open |
| D6 | the board builds the ext2 reader but never registers it | one registration behind the flag | `idf-build` and a boot line | open |
| D7 | a resize of the terminal is not a signal | `SIGWINCH` and the ioctl that raises it | host test of the signal | open |
| D8 | no scroll region, no insert/delete of a line | the console sequences | cell tests of the screen | open |
| D9 | `ESRCH` and `EEXIST` share `-3` | honest numbers | ABI table, `tests/corpus/abi.txt` | open |
| D10 | the environment of a program is four words | a wider bound of `envp` | host test of a long environment | open |

The order is the order of risk, not of importance: D1-D4 are days of work,
D9 touches the ABI table and goes last, D6 needs the board toolchain.
