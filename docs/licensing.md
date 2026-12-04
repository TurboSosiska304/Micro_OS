# Licenses

Micro OS is released under the MIT license ([`LICENSE`](../LICENSE)). The
tree also carries components of other people, and each of them keeps its own
license. This page is the list and the rule that keeps the boundary clear.

This is an engineering policy, not legal advice. A binary distribution of a
third-party part should be reviewed by a lawyer before it ships
commercially; the note here is what the tree does.

## The components of other people

| Component | Version | License | Where | In the binaries |
|---|---|---|---|---|
| Spleen 8x16 | 2.3.0 | BSD-2-Clause | `third_party/spleen`, `ports/port_x86_64/src/font_spleen.c` | the x86-64 kernel image; `LICENSE.spleen` in its tar |
| zlib | 1.3.1 | zlib | `third_party/zlib`, `ports/port_x86_64/programs/zcat.c` | `/bin/zcat` of the x86-64 MicroFS image; `/etc/licenses/zlib` in the image and `LICENSE.zlib` in the x86-64 tar |
| Mbed TLS | 3.6.2 | Apache-2.0 (of the dual Apache-2.0 / GPL-2.0-or-later) | `third_party/mbedtls` | the x86-64 network image, and the host tests; `LICENSE.mbedtls` in the x86-64 tar |
| PCRE2 | 10.42 | BSD-3-Clause WITH PCRE2-exception | `third_party/pcre2`, `ports/port_x86_64/programs/pcre2grep.c` | `/bin/pcre2grep` of the x86-64 MicroFS image; `/etc/licenses/pcre2` in the image and `LICENSE.pcre2` in the x86-64 tar |
| Lua | 5.4.7 | MIT | `third_party/lua`, `ports/port_x86_64/programs` (the `main` is the release's `lua.c`) | `/bin/lua` of the x86-64 MicroFS image; `/etc/licenses/lua` in the image and `LICENSE.lua` in the x86-64 tar |
| zstd | 1.5.7 | BSD-3-Clause | `third_party/zstd`, `ports/port_x86_64/CMakeLists.txt` (the `main` is the release's `zstdcli.c`) | `/bin/zstd` and `/bin/zstdcat` of the x86-64 MicroFS image; `/etc/licenses/zstd` in the image and `LICENSE.zstd` in the x86-64 tar |
| sbase | c546c3a (tip) | MIT | `third_party/sbase`, the ten commands `cat grep head ls tail wc sort find xargs sed` | `/bin/cat`, `/bin/grep`, `/bin/head`, `/bin/ls`, `/bin/tail`, `/bin/wc`, `/bin/sort`, `/bin/find`, `/bin/xargs` and `/bin/sed` of the x86-64 MicroFS image; `/etc/licenses/sbase` in the image and `LICENSE.sbase` in the x86-64 tar |
| bc and dc | 7.2.0 | BSD-2-Clause | `third_party/bc` (the `main` is the release's `main.c`) | `/bin/bc` and `/bin/dc` of the x86-64 MicroFS image; `/etc/licenses/bc` in the image and `LICENSE.bc` in the x86-64 tar |
| file (libmagic) | 5.45 | BSD-2-Clause | `third_party/file`, `/bin/file` and the database `/etc/magic.mgc` of `/etc` | `/bin/file` of the x86-64 MicroFS image; `/etc/licenses/file` in the image and `LICENSE.file` in the x86-64 tar |
| SQLite | 3.54.1 | public domain | `third_party/sqlite`, the amalgamation, `/bin/sqlite3` | `/bin/sqlite3` of the x86-64 MicroFS image; `/etc/licenses/sqlite` in the image and `LICENSE.sqlite` in the x86-64 tar |
| TJpgDec | R0.03 | ChaN permissive | `third_party/tjpgd`, `ports/port_x86_64/programs/photo.c` | `/bin/photo` of the x86-64 MicroFS image; `/etc/licenses/tjpgd` in the image and `LICENSE.tjpgd` in the x86-64 tar |
| awk (the One True Awk) | 20240728 | Lucent permissive | `third_party/awk`, `ports/port_x86_64/programs` (the `main` is the release's `main.c`) | `/bin/awk` of the x86-64 MicroFS image; `/etc/licenses/awk` in the image and `LICENSE.awk` in the x86-64 tar |
| Info-ZIP UnZip | 6.0 | Info-ZIP License (2009-Jan-02) | `third_party/unzip` | `/bin/unzip` of the x86-64 MicroFS image; `/etc/licenses/unzip` in the image and `LICENSE.unzip` in the x86-64 tar |
| less | 668 | BSD-like 2-clause (Mark Nudelman) | `third_party/less` | `/bin/less` of the x86-64 MicroFS image; `/etc/licenses/less` in the image and `LICENSE.less` in the x86-64 tar |
| TinyCC (tcc) | 0.9.28 (mob 79ba990) | LGPL-2.1-or-later | source outside the tree (ADR 0025); patch `tools/tcc-mos.patch`, build `tools/build_tcc_mos.sh` | `/bin/tcc` and `/bin/cc` wrapper in the x86-64 image; `/etc/licenses/tcc` in the image |
| kilo | 323d93b (tip) | BSD-2-Clause | `tests/ports/kilo`, the editor of the gate of the terminal (ADR 0051) | `/bin/ports/kilo` of the volume of `make ports-smoke` and `make tty-smoke`; `/etc/licenses/kilo` in that volume |
| Linux iwlwifi register facts (FH TX door, TFD/TCSR, host command header) | v6.12 | GPL-2.0 (facts and register indices only) | q9 door, TFD and the command header in `components/wifi/src/iwl8265_loader.c` and `ports/port_x86_64/src/wifi_8265.c` (code written here; no Linux source copied) | x86-64 kernel image; provenance in the headers and the commit message |
| Linux amdgpu register facts (Polaris/gmc_v8, gfx8) | v6.12 | MIT | register indices/masks and decode facts in `ports/port_x86_64/src/gpu_amd.c`, `ports/port_x86_64/include/port_x86_64_gpu_amd.h` (code written here; no Linux source copied) | x86-64 kernel image; provenance in file headers and commit messages |
| Intel iwlwifi 8265 firmware | linux-firmware (API 34, 36) | Intel firmware license (redistributable; no GPL) | `tools/firmware/iwlwifi-8265/`, copied from `linux-firmware.git` (`intel/iwlwifi/`) | `/etc/firmware/iwlwifi-8265-*.ucode` and `/etc/firmware/LICENCE.iwlwifi_firmware` in the x86-64 disk/ISO/UEFI stick images; not linked into the kernel |

Spleen is a font by Frederic Cambus; the license and the note are in
[`third_party/spleen`](../third_party/spleen/README.md). The 8x16 table is
generated from the upstream BDF by `tools/spleen_font.py`, and the BSD
2-Clause license asks that its notice travel with a binary: the x86-64
bundle carries a copy.

zlib is a compression library by Jean-loup Gailly and Mark Adler; the
version, the files and the port layer are in
[`third_party/zlib`](../third_party/zlib/README.md). The zlib license asks
that the origin not be misrepresented and that a notice travel with a
binary, so the MicroFS image carries `/etc/licenses/zlib` beside `/bin/zcat`,
and `tools/bundle.sh` puts `LICENSE.zlib` into the x86-64 archive. A package
that installs `zcat` (`microos-progs` of a release) copies the same file
beside the program. The file stays zlib: it is not merged into the MIT
`LICENSE` of the tree.
Mbed TLS is the TLS stack of the x86-64 port (ADR 0024 §3), vendored from the
3.6.2 release with only a configuration and a CMake file of this tree beside
it; the note and the sum of the tarball are in
[`third_party/mbedtls`](../third_party/mbedtls/README.md). The library is
dual-licensed and Micro OS takes the **Apache-2.0** half (its patent grant is
compatible with the MIT tree; the rule 1 below names it). The board does not
link this copy: ESP-IDF carries its own, under the configuration of the
firmware. `tools/bundle.sh` puts the upstream license into every x86-64
archive as `LICENSE.mbedtls`.

PCRE2 is a regular expression library by Philip Hazel and the PCRE2
contributors; the release, the archive sum, the configuration and the two
optimization passes the image leaves out are in
[`third_party/pcre2`](../third_party/pcre2/README.md). The license is the
BSD-3-Clause of the release with the PCRE2 exception for a binary that uses
the library without shipping its source: the three conditions stay (the
notice, the list of the conditions and the disclaimer), and the exception
only settles the form of the binary. The MicroFS image carries
`/etc/licenses/pcre2` beside `/bin/pcre2grep`, and `tools/bundle.sh` puts
`LICENSE.pcre2` into the x86-64 archive. The text stays PCRE2's: it is not
merged into the MIT `LICENSE` of the tree.

Lua is a language by the team of PUC-Rio; the version, the files, the port
layer and the one configuration file of the port are in
[`third_party/lua`](../third_party/lua/README.md). Its MIT license asks for
the copyright notice and the permission text to travel with a copy of the
software, so the image carries `/etc/licenses/lua` beside `/bin/lua` and
`tools/bundle.sh` puts `LICENSE.lua` into the x86-64 archive. The text is the
MIT of the release and not a second copy of the MIT of this tree: the two
notice lines are different and the tree keeps both.

zstd is a compression library by Meta Platforms (Yann Collet and the
contributors of the project); the version, the files, the port layer and the
memory policy of the port are in
[`third_party/zstd`](../third_party/zstd/README.md). The files of the release
are dual licensed "BSD-3-Clause or GPL-2.0"; this tree takes the
**BSD-3-Clause** and vendors no copy of the GPL text (the `COPYING` of the
tarball is not here). The license asks that the copyright notice and the
permission text travel with a copy of the software, so the image carries
`/etc/licenses/zstd` beside `/bin/zstd` and `/bin/zstdcat`, and
`tools/bundle.sh` puts `LICENSE.zstd` into the x86-64 archive. The text is the
BSD-3-Clause of the release and not the MIT of this tree: the two notices are
different and the tree keeps both.
sbase is a collection of Unix tools by suckless; the subset, the commit and
the two hunks of the port are in
[`third_party/sbase`](../third_party/sbase/README.md). Its license is the MIT
text of the collection, which names its authors. The MicroFS image carries
`/etc/licenses/sbase` beside the ten commands, `tools/bundle.sh`
puts `LICENSE.sbase` into the x86-64 archive, and a package that installs a
tool (`microos-progs` of a release) copies the same file beside it. The
notice is not merged into the MIT `LICENSE` of the tree: the two are the same
license but not the same text.

kilo is a full-screen editor by Salvatore Sanfilippo (antirez), the first
program of somebody else in this tree that is not a command of a stream: it
asks a terminal for its mode and for the size of its screen and draws with
the escape sequences of a screen (ADR 0051). It is not a program of the
release image but a program of the gate - `tests/ports/kilo` is the source
byte for byte, `make ports-smoke` and `make tty-smoke` build it with the SDK
and run it - and the volume of those runs carries `/etc/licenses/kilo`
beside `/bin/ports/kilo`. The BSD-2-Clause license asks that the notice
travel with the binary, and it does; the file is not merged into the MIT
`LICENSE` of the tree.

bc and dc are the calculators of Gavin D. Howard, one engine with two names;
the version, the files, the port layer and the configuration of the port are
in [`third_party/bc`](../third_party/bc/README.md). The 2-Clause BSD license
keeps its copyright notice with a copy of the source, so the image carries
`/etc/licenses/bc` beside `/bin/bc` and `/bin/dc`, and `tools/bundle.sh` puts
`LICENSE.bc` into the x86-64 archive. The text is the BSD-2-Clause of the
release and not the MIT of the tree; the two are not merged.
file is the command of a Unix-like system that names the type of a file, and
libmagic is its library (Ian Darwin, Christos Zoulas and the contributors of
the release). The subset of the magic files, the port layer and the seven
hunks of the port are in [`third_party/file`](../third_party/file/README.md).
The BSD-2-Clause license asks that the copyright notice and the conditions
travel with a binary: the MicroFS image carries `/etc/licenses/file` beside
`/bin/file` and its database, `tools/bundle.sh` puts `LICENSE.file` into the
x86-64 archive, and a package that installs `file` copies the same file beside
the program. The magic database of the image is a *subset* of the rules of the
release and not the whole of it; the notice of the release covers it the same
way.
SQLite is the database library of the public domain, released by Hwaci; the
version, the source and the port layer are in
[`third_party/sqlite`](../third_party/sqlite/README.md). The statement of
<https://www.sqlite.org/copyright.html> travels as `LICENSE` of that
directory, the MicroFS image carries it as `/etc/licenses/sqlite` beside
`/bin/sqlite3`, `tools/bundle.sh` puts `LICENSE.sqlite` into the x86-64
archive, and a package that installs the program copies the same file beside
it. It is not merged into the MIT `LICENSE` of the tree: the deliverable code
is public domain and the tree says so with the upstream text.

TJpgDec is a JPEG decompressor by ChaN (elm-chan.org); the version, the
source and the configuration of the port are in
[`third_party/tjpgd`](../third_party/tjpgd/README.md). Its license is a
permissive notice that allows use, modification and redistribution under the
user's responsibility, so the MicroFS image carries `/etc/licenses/tjpgd`
beside `/bin/photo`, `tools/bundle.sh` puts `LICENSE.tjpgd` into the x86-64
archive, and a package that installs the program copies the same file beside
it. The copyright notice in the source files is retained.
awk is the One True Awk of Brian Kernighan and the team of Bell Labs; the
version, the files, the generated parser, the port layer and the refusals of
the machine are in [`third_party/awk`](../third_party/awk/README.md). Its
license is the Lucent permissive text of 1997: a permissive license with a
notice, and the image carries `/etc/licenses/awk` beside `/bin/awk`,
`tools/bundle.sh` puts `LICENSE.awk` into the x86-64 archive, and a package
that installs the interpreter copies the same file beside the program. It is
not the BSD-3-Clause of a newer re-reading and not the MIT of this tree.

Info-ZIP UnZip is the extractor of a zip archive by the Info-ZIP group; the
version, the files and the port layer are in
[`third_party/unzip`](../third_party/unzip/README.md). Its license is the
Info-ZIP License (version 2009-Jan-02), a permissive BSD-like license: the
copyright notice, the disclaimer and the conditions travel with a copy of the
source or the binary. The image carries `/etc/licenses/unzip` beside
`/bin/unzip`, `tools/bundle.sh` puts `LICENSE.unzip` into the x86-64 archive,
and a package that installs the program copies the same file beside it. The
license is permissive and compatible with the MIT tree, but it is not one of
the licenses already named in rule 1; the table names it and the file in
`third_party/unzip/LICENSE` is the text of the release.

less is a pager by Mark Nudelman; the version, the files and the port layer
are in [`third_party/less`](../third_party/less/). Its license is a
permissive BSD-like 2-clause text: the copyright notice, the conditions and
the disclaimer travel with a copy of the source or the binary. The image
carries `/etc/licenses/less` beside `/bin/less`, `tools/bundle.sh` puts
`LICENSE.less` into the x86-64 archive, and a package that installs the
program copies the same file beside it. The text is not merged into the MIT
`LICENSE` of the tree.

The Intel iwlwifi 8265 firmware files (`iwlwifi-8265-34.ucode`,
`iwlwifi-8265-36.ucode`) are redistributable binary data from
[linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/),
`intel/iwlwifi/`. They are distributed under Intel's firmware license
(`LICENCE.iwlwifi_firmware`, copied beside the files) - redistribution in
binary form is permitted with the license and copyright notice; the license
forbids reverse engineering, decompilation and disassembly. This is **not
GPL** and it is **not our code**: the kernel never embeds it, it reads the
files through VFS from `/etc/firmware` (see `components/wifi/src/iwl8265_fw_file.c`).
The image carries the firmware and its license together; `tools/integrity_check.py`
fails if a firmware blob is present without `LICENCE.iwlwifi_firmware` beside it.

## The rule

1. **The MIT tree takes permissive code only.** MIT, BSD-2-Clause,
   BSD-3-Clause, ISC, Apache-2.0 (with its patent grant), the zlib license
   and the Lucent permissive text of the One True Awk may live in
   `components/`, `ports/`, `main/`, `tools/` and `third_party/`. A new one is
   a line in the table above, a license file in its directory and a note in
   this page.
2. **Copyleft does not go into the kernel image.** GPL, LGPL, AGPL and CDDL
   code is not linked into a binary of the MIT tree. A driver or a library
   under such a license lives in a repository of its own, or runs as a
   program of the system (a user-space driver), with a documented interface;
   the user chooses to install it. This is the boundary
   [ADR 0025](adr/0025-copyleft-outside-the-tree.md) records.
3. **No code from the Linux kernel.** Its `font_8x16.c`, its drivers and its
   headers are GPL-2.0-only; they are not copied into this tree. A driver
   ported from a permissive source (FreeBSD, OpenBSD, NetBSD) keeps its
   notice and is listed here.
4. **A binary carries the licenses of what it contains.** `tools/bundle.sh`
   puts `LICENSE.spleen`, `LICENSE.zlib`, `LICENSE.pcre2`, `LICENSE.lua`,
   `LICENSE.sbase` and `LICENSE.mbedtls` into the x86-64 archive; a new
   third-party part adds its license to the same bundle. The board image
   contains the mbedTLS that ESP-IDF links into it (Apache-2.0), which is not
   a copy of this tree.
5. **The notice stays with the source.** A generated file names its origin
   and its SPDX identifier; a vendored file keeps its copyright lines.

## What is not in the tree, and why

The Linux kernel module ABI is not a stable ABI: a `.ko` is built for one
kernel and one configuration, and a GPU driver leans on DRM, DMA and power
management that this kernel does not have. The tree therefore does not load
`.ko`, and a future driver of that kind is a separate, optional component
([ADR 0025](adr/0025-copyleft-outside-the-tree.md)), not a file of
`components/`.
