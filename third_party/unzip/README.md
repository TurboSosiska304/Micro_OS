# Info-ZIP UnZip 6.0 on Micro OS

UnZip is the extractor of a zip archive: it reads a zip through the VFS and
writes the files it finds. This tree carries the sources of UnZip 6.0 and
builds `/bin/unzip` for the x86-64 port, the first ported archiver in the
image.

## The release

| | |
|---|---|
| version | 6.0, 20 April 2009 (`UnZip 6.00 of 20 April 2009, by Info-ZIP`) |
| source | <https://sourceforge.net/projects/infozip/files/UnZip%206.x%20%28latest%29/UnZip%206.0/unzip60.tar.gz/download> |
| tarball | `unzip60.tar.gz`, sha256 `036d96991646d0449ed0aa952e4fbe21b476ce994abc276e49d30e686708bd37` |
| license | Info-ZIP License (version 2009-Jan-02, `LICENSE`) — permissive, BSD-like; **not** MIT and not one of the other licenses already named in `docs/licensing.md`, so the table there names it separately |

The sources of the release are copied into this directory. The upstream
`README` is kept as `README`; this file is the note of the port.

## The port layer

| File | What it answers |
|---|---|
| `port/unzip_port.h` | the configuration, force-included into every source (`-include`): `UNIX`, termios present, `GOT_UTIMBUF`, no `fchown`/`fchmod`/`lchown`/`lchmod` (the path-based calls are used), no large-file 64-bit dance, and the declarations of `timezone`/`daylight`/`tzset` that the unix port reads for the DOS-time conversion |
| `port/unzip_os.c` | `timezone = 0`, `daylight = 0`, `tzset()` as a no-op — this machine keeps UTC, so the DOS-time conversion gets a zero offset and the content of the archive is the answer |
| `port/unzip-6.0-microos.patch` | the two kinds of edits applied to the upstream sources, with reasons (see below); it applies to the pristine `unzip60.tar.gz` |

The upstream sources are built through the generic unix port (`unix/unix.c`)
with the port header force-included. Nothing of the extraction logic is
changed.

## Edits to the upstream sources

There are exactly two kinds of edits, recorded in
`port/unzip-6.0-microos.patch`:

1. **`unix/unxcfg.h` — remove K&R declarations of `gmtime()`/`localtime()`.**
   Our libc provides C23 prototypes in `<time.h>`; the old K&R declarations
   conflict with them, so the build fails without this edit. This is the only
   functional-build edit.

2. **Hygiene in 27 files — trailing whitespace removed, CR-only line endings
   normalized to LF, and a few non-UTF-8 comment bytes in vendor project
   files normalized to UTF-8.** This is required by `make integrity`
   (UTF-8/LF, no trailing whitespace) and does not change program logic. The
   files are vendor/platform project files and documentation outside the unix
   extraction path: `macos/UnZpPrj.xml`, `msdos/msc51opt.dif`,
   `netware/nlm_EOL.pat`, `new-cmdparser/unz6-newcmdparser-diffs.txt`,
   `vms/cmdline.c`, `vms/unzip_cli.help`,
   `win32-experimental/unz60d10_w32wide-Unicode_patch.txt`,
   `win32/vc6/bz2lib.dsp`, `win32/vc6/funzip.dsp`, `win32/vc6/unzip.dsp`,
   `win32/vc6/unzipbz2.dsp`, `win32/vc6/unzipsfx.dsp`,
   `wince/vc5/punzip.dsp`, `wince/vc6/punzip.dsp`,
   `wince/vcEMbed3/punzip.vcp`, `wince/vcEMbed3/unzipcmd.vcp`,
   `windll/vb/vbunzip.frm`, `windll/vc5/dll/unz32dll.dsp`,
   `windll/vc5/exampl/c_dll_ex.dsp`, `windll/vc5/lib/unz32lib.dsp`,
   `windll/vc5/sfx/SFXWiz32.dsp`, `windll/vc5/sfx/unzsfx32.dsp`,
   `windll/vc6/dll/unz32dll.dsp`, `windll/vc6/exampl/c_dll_ex.dsp`,
   `windll/vc6/lib/unz32lib.dsp`, `windll/vc6/sfx/SFXWiz32.dsp`,
   `windll/vc6/sfx/unzsfx32.dsp`. The list is verifiable by diffing this
   tree against the pristine `unzip60.tar.gz` named above.

## What is not supported

* **File timestamps are not restored.** The VFS has no syscall to set a file
  time, so `utime()` returns `ENOSYS`. The extractor warns and keeps the
  content of the file, which is the honest answer; the debt is recorded in
  `docs/debts.md`.
* **No symbolic links in MicroFS.** MicroFS has no symlink inode; an archive
  member that is a symlink cannot be represented as one. This is a phase 7
  debt (per-file mode bits/owners and a richer FS are the phase 7 work).
* **Owners and file permissions are not restored faithfully.** There is one
  user and no per-file owner/permission model yet (phase 7 debt). The
  extractor's owner/group restore is best-effort through the path-based
  calls the library provides.

## Build

`cmake/userland.cmake` builds `microos_user_unzip` as a static archive with
the compiler and flags of the guest, force-including `port/unzip_port.h`.
`ports/port_x86_64/CMakeLists.txt` links it into `/bin/unzip` together with
the libc pieces the program needs. The image carries `/etc/licenses/unzip`
and the x86-64 bundle carries `LICENSE.unzip`.
