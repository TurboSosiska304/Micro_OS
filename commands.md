# Micro OS — commands

Every command is run from the root of the repository. There are two builds from
the same sources: the **host** build (unit tests and the simulator, no hardware)
and the **device** build (ESP32 firmware through ESP-IDF v5.3).

> Russian version: [commands_ru.md](commands_ru.md)

## 1. Prerequisites

| Need | Why | Install (Arch/CachyOS) |
|---|---|---|
| `cmake`, `ninja` | the host build and ESP-IDF | `sudo pacman -S --needed cmake ninja` |
| `gcc` | the host build | `sudo pacman -S --needed gcc` |
| `python3` | the tools in `tools/` and the ESP-IDF env | `sudo pacman -S --needed python` |
| `clang-format` | `make format` and the format check | `sudo pacman -S --needed clang-format` |
| `valgrind` | the CI run of the tests (optional locally) | `sudo pacman -S --needed valgrind` |
| `pyserial` | `tools/console.py`, `tools/stream_console.py` | `python3 -m pip install pyserial` (or use the ESP-IDF env) |
| `e2fsprogs`, `dosfstools` | the ext2 and FAT32 images of `make x86-disk` | `sudo pacman -S --needed e2fsprogs dosfstools` |

ESP-IDF v5.3 is needed only for the device build. The tools look for it in this
order: `$IDF_PATH`, a checkout beside the repository (`../esp-idf`), then
`~/esp/esp-idf`. Override with `IDF_EXPORT=/path/to/export.sh`.

First-time ESP-IDF setup:

```bash
git clone -b v5.3 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf
~/esp/esp-idf/install.sh esp32
. ~/esp/esp-idf/export.sh
```

The serial port belongs to the `uucp` group on most distributions:

```bash
sudo gpasswd -a $USER uucp    # log out and back in afterwards
```

## 2. Host build, tests and simulator

| Command | What it does |
|---|---|
| `make` | the same as `make build` |
| `make build` | configure and build `build-host/` with Ninja |
| `make test` | build and run the unit tests through `ctest` |
| `make test-asan` | the same tests with the address and UB sanitizers, in `build-asan/` |
| `make test-tsan` | the same tests under the race detector on two cores, in `build-tsan/` |
| `make test-minimal` | the second host configuration: the optional features off, so that a symbol only one feature asked for cannot hide (`build-minimal/`) |
| `make release-gate` | the gate of a release in one command (`tools/release_gate.sh`): every smoke, the two sessions of 600 seconds, the board, `integrity --expect-tag` and a Release from an empty directory, with the table of the answers (`RELEASE_GATE_ARGS='--quick --no-board'` for the short half) |
| `make test-valgrind` | the suite under the memory checker of the cloud, byte for byte the command the workflow runs (`--error-exitcode=42 --track-origins=yes`); a child of a `fork` inherits the count, so its exit code is 42 and a case reads that |
| `make sim` | build and run the kernel simulator `build-host/ports/port_host/microos_sim` |
| `make smoke` | boot the simulator and check the shell, the filesystem and the network (needs `make build` first) |
| `make coverage` | the host build with `--coverage`, the tests, the simulator and the gcov report of `components/kernel` (70% of lines) |
| `make reproducible` | build the disk image twice and compare the bytes (`SOURCE_DATE_EPOCH`) |
| `make integrity` | the integrity check: bundle, image headers, partition table, git, sources, formatting |
| `make wiki-check` | every link and anchor of `docs/wiki` (`tools/wiki_check.py`) |
| `make format` | reformat the C sources with `clang-format` |
| `make sdk` | the SDK of a program in `build-sdk/microos-sdk/<version>/`: headers, `libmicroos_user.a`, the crt, the linker script and the CMake toolchain, so that a program is built outside the tree (`DESTDIR` names another directory, `docs/porting-programs.md` §6) |
| `make clean` | remove `build-host/`, `build-asan/`, `build-coverage/` (the device `build/` stays) |
| `make test-smp` | the host tests with `KERNEL_SMP=ON` and two cores (`MICRO_OS_CPUS=2`) |
| `make x86-smp-build` | the x86-64 kernel with `KERNEL_SMP=ON` (the APs are not started yet, ADR 0012) |
| `make x86-net-build` | the x86-64 kernel with the network, `wget` and `pkg` (`MICRO_OS_X86_NET=ON`) |
| `make x86-net-run` | that machine on the user network of QEMU |
| `make x86-net-smoke` | boot it and check the stack, a download, TLS (1.3 and 1.2, a wrong name and a wrong authority, the clock of 1970) and an install from a local repository over HTTPS |
| `make x86-run` | the same machine in a window: the framebuffer of 1280x800 and the keyboard |
| `make x86-run-serial` | the machine on the serial console and no window |
| `make x86-vga-smoke` | check the framebuffer and the text mode with a screenshot, and the keyboard |
| `make x86-disk-smoke` | two boots on one disk image: a file survives both (57 checks) |
| `make fork-smoke` | the fork of a real process (ADR 0057): a program of 64 MiB maps and touches its memory, forks, writes four pages in the child and reads the same four in the parent. The pages are shared by the call and copied on the first write, the port's line names the pages shared and the time of the call (under a millisecond), and the child's exit names the pages it copied (13 checks) |
| `make mmu-smoke` | the policy of a page (ADR 0052): a program that writes its text, executes its stack, writes the kernel, touches a page it does not own, maps a writable and executable page or grows past the limit of its task - each ends the program or is refused - plus the stack that grows by 128 KiB, a copy that sleeps, and the W^X audit of every program of the run. The machine is `-cpu qemu64,+smep,+smap`; `MMU_CPU=qemu64` runs the same suite on the supervisor bit alone (52 checks) |
| `make ports-smoke` | the gate of a program nobody rewrote: thirteen utilities of sbase built by **the SDK** and not by the CMake of the tree, byte for byte the release (`tests/ports/upstream.txt`), run on the machine out of `/bin/ports`, plus `popen`/`pclose`/`system` (1.8, `docs/ports-table.md`) |
| `make ahci-smoke` | the image on the SATA controller of a chipset (q35): the volume of `ahci0p1` is mounted read-only, a write is refused by the rule of ADR 0041, a volume of btrfs is refused at the mount, and the SHA-256 of each image is the same before and after its boot (33 checks) |
| `make power-smoke` | `shutdown` makes the process of QEMU end by itself (ACPI S5), the same image boots again with a clean volume and its file, and `reboot` boots the same process a second time (1.9, ADR 0050) |
| `make nvme-smoke` | the image on the NVMe controller of a modern laptop: the admin queue and one I/O pair, the volume of `nvme0p1` read-only, a write refused by the rule of ADR 0041, a volume of btrfs refused at the mount, and the SHA-256 of each image the same before and after its boot (35 checks) |
| `make ... X86_DISK_BUS=virtio` | the disk of any target above on the virtio-blk device of ADR 0037 instead of the primary IDE channel: the same image, the other device (`X86_DISK_BUS=virtio make x86-smoke`, `x86-disk-smoke`, `x86-root-smoke`, `x86-volume-smoke`, `x86-run`, `x86-run-disk`, `x86-run-serial`) |
| `make x86-root-smoke` | two roots of one machine: the MicroFS and the ext2 image answer the same commands, and FAT32 mounts at `/data` (52 checks) |
| `make x86-volume-smoke` | a volume of 5 GiB of ext2 and of MicroFS: written, read back, `e2fsck -fn` and `debugfs` of the host and the `fsck` of the machine (about four minutes, not a part of `make ci`) |
| `make x86-mfs-smoke` | a write interrupted by the power: the machine dies in the middle of 16 MiB, boots again on the same volume, and `fsck`/`fsck -y` find the volume it left (10 checks, ADR 0038) |
| `make cut-smoke` (`x86-cut-smoke`) | the gate of ADR 0047: twenty cuts of one write. The image is copied, the copy is killed in the middle of a write at a different point each time, and the same blocks are booted again: the mount replays the journal or discards the draft, `fsck` finds nothing, the file written before the cut is whole, and the interrupted one is whole or absent (105 checks, about a minute) |
| `make bench` | the numbers of the x86-64 port: `getpid`, fork and exec, a pipe, a file of 16 MiB and the console, one boot of fixed sizes; `make bench BENCH_ARGS="--json bench.json"` keeps the table (about a minute, not a part of `make ci`, `docs/bench.md`) |
| `make uefi` | the volume a firmware boots: a FAT32 ESP with `EFI/BOOT/BOOTX64.EFI`, the kernel and `disk.img` (needs `clang` and `lld-link`, ADR 0037) |
| `make uefi-run` | that volume in a window under OVMF |
| `make uefi-smoke` | boot it under OVMF and check the loader, the kernel, the shell and the picture of the GOP frame (29 checks, needs OVMF) |
| `make uefi-stick` | the stick of a person: one GPT with the ESP of the firmware and, in the partition after it, the MicroFS volume the kernel writes through the USB port (ADR 0056; 1 GiB volume, 64 MB ESP, about 1.1 GB raw; the release publishes it as `.img.xz`) |
| `make uefi-stick-smoke` | boot the stick as a USB disk under OVMF, write a file, take the power away and find the file in the second boot; a foreign second partition stays read-only and the SHA-256 of the image is the same (21 checks, needs OVMF and QEMU's xHCI) |
| `make x86-iso` | the BIOS ISO (El Torito) with the loader, the kernel and the root image (K13) |
| `make x86-iso-run` | boot the ISO in a terminal (`-nographic`) |
| `make x86-iso-smoke` | boot the ISO with `-cdrom` and nothing else, and check the shell and `/bin` |
| `make x86-all` | the complete machine in `build-x86-all/`: the kernel with the network, the disk with `/bin` and `/etc`, and `run.sh` |
| `make x86-all-run` | boot that machine in a window (the serial console with `x86-all-run-serial`) |
| `make x86-user` | build the complete machine and its release tar, unpack the tar and start it (the artifact a person downloads; no ESP-IDF needed) |
| `make x86-user-serial` | the same tar with the serial console and no window |
| `make bundle-x86` | the tar of the x86-64 machine alone into `dist/`, without the firmware build |
| `make ci` | `build`, `test`, `test-asan`, `test-tsan`, `test-minimal`, `test-smp`, `smoke`, `coverage`, `x86-smoke`, `mmu-smoke`, `fork-smoke`, `x86-root-smoke`, `usb-smoke` and `ports-smoke` when QEMU is there, `reproducible`, `integrity` — run it before pushing; the cloud adds valgrind, `ahci-smoke`, `nvme-smoke` and the firmware |

The same build by hand:

```bash
cmake -B build-host -S . -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build-host
ctest --test-dir build-host --output-on-failure
build-host/ports/port_host/microos_sim
```

Useful tool options:

```bash
python3 tools/sim_smoke.py --verbose
python3 tools/integrity_check.py --verbose
python3 tools/integrity_check.py --skip-format --skip-git
python3 tools/integrity_check.py --expect-version 0.2.0
```

### Signing an image (ADR 0020)

The x86-64 kernel is signed and the loader checks it before it copies a byte.
The board application is signed as well: the boot checks its trailer in the
last 4 KiB of the application slot it is running (`ota_0` or `ota_1`,
ADR 0022). A development build generates a key in
the build directory (`build-x86/signing.key`, `build/signing.key`); a release
names a key outside the tree:

```bash
make x86-build MICROOS_SIGN_KEY=/path/outside/the/tree/release.key
build-host/tools/microos_sign verify --pub build-x86/signing.pub build-x86/microos64.bin
build-host/tools/microos_sign info   build-x86/microos64.bin
build-x86-net/microos_sign sign-file   --key build-x86-net/signing.key --in hello.mox --sig hello.mox.sig
build-x86-net/microos_sign verify-file --pub build-x86-net/signing.pub --sig hello.mox.sig hello.mox
make x86-smoke                         # accepts the signed image, refuses a damaged one
make x86-open-build                    # MICRO_OS_REQUIRE_SIGNATURE=OFF
```

`sign-file` is the detached signature of a repository of programs: the index
and a `.mox` are signed over their own bytes, and `pkg` checks the signature
and the digest before a byte reaches `/usr/bin` ([wiki/pkg.md](docs/wiki/pkg.md),
ADR 0024 §4).

The refusal is a setting on both machines. `MICRO_OS_REQUIRE_SIGNATURE` is a
CMake option (default `ON`) on x86-64 and a Kconfig option (default `y`) on
the board. With it off, the check still runs, prints
`unsigned or damaged image: not guaranteed` and continues. On the board the
same Kconfig adds `MICRO_OS_ANTIROLLBACK` (default `n`): a floor in the NVS;

```bash
# a board that warns about an unsigned image, and one that refuses it
DEVICE_POLICY=unsigned         tools/device-test.sh /dev/ttyACM0
DEVICE_POLICY=require-unsigned tools/device-test.sh /dev/ttyACM0

# the update over USB and the rollback (a good slot, back, and a bad trailer)
DEVICE_OTA=1 tools/device-test.sh /dev/ttyACM0
python3 dist/ota_usb.py /dev/ttyACM0
```

`tools/microos_sign keygen|sign|verify|info` is the tool; `make bundle` signs
`micro_os.bin` (`micro_os.bin.sig`, written at `0x12F000` by `flash.sh`) and
the merged distribution image with the same key when `MICROOS_SIGN_KEY` is
set, and always writes the sums. `make x86-smoke` boots a changed byte, a
kernel without a trailer and a kernel of another key, and every one is refused
before the kernel starts; the open build boots an unsigned and a damaged
kernel with the warning. The board's check runs at the beginning of
`app_main`, not in the ROM or the ESP-IDF bootloader; ADR 0020 section 6 says
what that does and does not protect.

## 3. Device build and flashing

| Command | What it does |
|---|---|
| `make idf-build` | build the ESP32 firmware into `build/` |
| `make idf-flash` | flash the firmware over USB |
| `make idf-monitor` | attach the serial monitor (leave with `Ctrl+]`) |
| `make idf-size` | the firmware size report |
| `make bundle` | build and collect both distributions into `dist/`: the firmware and the x86-64 tar |
| `make bundle-board` | the firmware alone, into `dist/` (needs ESP-IDF and esptool) |
| `make bundle-x86` | the x86-64 tar alone, into `dist/` (no ESP-IDF, no board) |

`make bundle` is the two halves one after the other: `bundle-board` builds the
firmware and packs it, `bundle-x86` builds the complete x86-64 machine and
packs its tar. `make x86-user` uses only the second one, so a machine without
ESP-IDF can still produce and start the artifact a person downloads.

The Makefile passes `IDF_TARGET=esp32` (from `sdkconfig.defaults`). The port is
auto-detected by `idf.py`; give it explicitly when there are several boards:

```bash
make idf-flash IDF_PORT=/dev/ttyACM0
```

Without the Makefile (after `. ../esp-idf/export.sh`):

```bash
idf.py set-target esp32      # once for a fresh checkout
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
idf.py size
idf.py menuconfig            # the Micro OS Kconfig (components/drivers/Kconfig)
idf.py erase-flash           # wipes everything, including the MicroFS data
```

## 4. Running on the board

```bash
tools/device-test.sh                  # build, flash and read the console
tools/device-test.sh /dev/ttyACM0     # with an explicit port
CONSOLE_SECONDS=60 tools/device-test.sh /dev/ttyACM0
```

The script exits with `RESULT: PASS` when the self test, the hardware doctor and
the shell came up.

Read the console without flashing:

```bash
tools/console.py                          # auto-detect the port, 30 seconds
tools/console.py /dev/ttyACM0 60          # a port and a duration
tools/console.py /dev/ttyACM0 20 --reset --send "modules"
tools/stream_console.py                   # interactive console, Ctrl+Q to leave
```

### Daemons at boot

Every file of `/etc/init.d` is a script of the init process: one shell command
per line, `#` starts a comment, and each script runs in a task of its own. The
directory is created at the boot when it is missing.

```bash
# from the shell of the board:
mkdir /etc/init.d
write /etc/init.d/clock date
reboot
```

### Configuration

The files of `/etc` are the configuration; the NVS keeps the copy that
survives a restart and `mkfs -y`. The boot restores the missing files and
saves the ones it finds; the file wins when the two disagree.

```bash
# from the shell of the board:
write /etc/setting hello
config sync        # restore the missing files, save the files of /etc
config             # list the store
```

A **system of parameters** is one file of `/etc` with `key=value` lines:
`/etc/display` (the turn, the inversion, the brightness and the theme of the
screen), `/etc/font` (the scale of the 5x7 font and the cap of the dialogue)
and `/etc/console` (the colours of the console). The boot applies them before
the first frame, and the command reads and writes them at the console:

```bash
config get display.rotation       # display.rotation=0
config set display.rotation 90    # write the file and apply it at once
config set display rotation 90    # the same, in the Linux shape
config list                       # the systems and their files
config list display               # every key of one system with its value
```

A value the machine cannot honour is kept in the file and the answer says so
(`display.invert=0 (kept: this machine does not apply display)`); a key the
system does not know is refused with the list of the keys it has, so a typo
does not reach the file. The keys, the defaults and the table of what each
machine honours are in [`docs/wiki/settings.md`](docs/wiki/settings.md); the
decision is [ADR 0021](docs/adr/0021-settings-in-etc.md).

### The mode, the owner, a program and the path

A file has a mode and an owner, and the shell changes them through the system
calls (numbers 23 and 24), not through the filesystem. `stat` shows what a
record really holds, and `exec` asks the same ABI for a program: the file is
read by the kernel, checked against the format `MOX1` and handed to the port.

| Command | What it does |
|---|---|
| `fsck` | check the volume: the first problem, sizes, free blocks; `fsck -y` repairs MicroFS and `fsck fat ... -y` repairs a FAT volume |
| `chmod <mode> <path>` | the mode in octal: `0644`, `755`, `0700` (the nine bits `rwx`) |
| `chown <uid> <path>` | the owner, a decimal uid `0..32767` |
| `stat <path>` | the type, the mode, the owner and the size of one object |
| `path` | the directories of `PATH` |
| `path <dirs>` | set `PATH` with `:` between directories; an empty value is refused |
| `exec <program> [arguments...]` | run a program, by a path or found in `PATH` |

```bash
# from the shell of the board:
chmod 0700 /etc/init.d
chown 0 /etc/setting
chmod 0755 /bin/hello
stat /bin/hello
# -rwxr-xr-x 0 1234 /bin/hello
# type: file
# mode: 0755
# owner: 0
# size: 1234
exec hello one two          # found in PATH; the board cannot run a program
```

`stat` prints the line of `ls -l` first and then the same numbers as fields,
so a `chmod`/`chown` is checked without a calculator. An object of a
filesystem that keeps no modes (procfs, devfs, a volume written by an older
release) prints `mode: (not set)` and no `ls` line: nine dashes would read as
`0000`, which is a statement the record does not make.

`exec` looks at the name before it runs anything. A name with a slash is a
path and is used as it is; a name without one is looked up in `PATH`, where
the first regular file with an execute bit wins. A search that found nothing
says where it looked: `exec: hello: not found in /bin:/usr/bin`. `path` keeps
that value in the shell and not in `/etc` - it starts at `/bin:/usr/bin`, and
the splitter of the shell has no quotes, so there is no empty argument to type:
`path ""` is refused with `an empty value is not a list of directories`.

A path is normalized before any call: `.` and `..`, a run of slashes and a
trailing slash name the entry they mean. `cd ..` from `/` stays at `/`, `cd .`
stays where it is, and `ls ..` lists the parent. The filesystem never sees a
`..` in a path.

A mode that is not octal (`0999`), a uid above `32767` and a missing path are
refused with a sentence: `not an octal mode`, `a uid is 0..32767`, `no such
file`. A `chmod 000` is not a way to lock a file either: the filesystem keeps a
zero as "the record predates the modes", so it refuses the call instead of
storing a number it would read back as `0644`.

`exec` returns to the prompt only when no program ran, and says why: `ENOSYS`
becomes "this machine cannot run a program", `EPERM` "the file has no execute
bit", `EINVAL` "not a MOX1 image of this system". The board and the simulator
have no window of programs; the x86-64 port is the machine that runs one.

### Flags and the help

On x86-64 the ten commands of sbase (`ls`, `cat`, `grep`, `head`, `tail`,
`wc`, `sort`, `find`, `sed`, `xargs`) are the programs of `/bin`, not the
commands of the shell: a bare name is looked up in `PATH` first. Their flags
are the ones of the collection (`ls -l`, `grep -r`, `sort -n`, ...), and the
table below is the shell's own for the commands that remain built in.

Every command answers `-h` and `--help` with its usage line, the one line of the
list of `help` and the notes about its flags; the command does not do its work,
and the status is 0, because the help that was asked for was given. A command
whose words are its own (`write`, `exec`) only answers a help request that
stands before them: `write /etc/setting -h` writes the two characters.

```bash
# from the shell of the board:
help                     # the list of the commands
help ls                  # the usage and the notes of one command
ls -h                    # the same text
chmod --help             # ... for a command that parses no flags
help nosuch              # help: nosuch: no such command
```

The flags are read by the shell itself, not by a `getopt` of libc: `-la` and
`-l -a` are the same, an option the command does not have is refused with its
usage line (`ls: unknown option: -z`), and `--` ends the options, so a name
that begins with a dash can still be given:

```bash
# from the shell of the board:
cat -- -notes            # a file whose name is "-notes"
rm -- -notes
```

| Command | Flag | Meaning |
|---|---|---|
| `ls` | `-l` | the mode, the owner, the size and the date of every entry |
| `ls` | `--color[=always\|never\|auto]` | a directory in blue and an executable in green (the `/bin/ls` of sbase; on x86-64 a bare `ls` is that program) |
| `ls` | `-a` | `.` and `..` first |
| `ls` | `--color[=always\|never\|auto]` | a directory in blue and an executable in green; `never` and `auto` are plain (`auto` is off: no terminal to ask) |
| `tree` | `-d` | the directories only |
| `tree` | `-a` | accepted for hidden names; this system has none yet |
| `cat` | `-n` | the number of the line in front of every line |
| `rm` | `-r` | a directory with everything in it; without it a directory is refused |
| `df` | `-h` | the sizes in KB and MB instead of blocks |

`df` is the one command where `-h` is not the help but a flag of its own, as in
`df` of Linux: `df --help` prints its text. `ls -l` writes `?` where an object
keeps no mode (devfs, a volume of an older release): nine dashes would read as
"nobody may touch it", which the record does not say.

```bash
# from the shell of the board:
ls -l /etc               # drwxr-xr-x 0 0 init.d
ls -a /                 # . and .. beside the real entries
df -h                    # /: 487 KB total, 482 KB free
cat -n /etc/setting      # "     1" and the line of the file, a tab between
rm -r /tmp/mine          # the directory and everything in it
```

### HTTP and the clock

```bash
# from the shell of the board:
http get http://10.10.10.1/   # the status and the body of the answer
ntp                           # pool.ntp.org, the time goes into the RTC (UTC)
ntp time.google.com           # another server
ntp 10.0.2.2:12345            # a server on another port (a home one, or a test)

# from the shell of the x86-64 machine (the network image):
wget https://10.0.2.2:8443/file.bin /file.bin   # TLS 1.2/1.3, the roots of /etc/ssl/certs.pem
http get https://example.com/                   # the same client, into a buffer
mkdir /etc/ssl
wget http://10.0.2.2:8080/ca.pem /etc/ssl/certs.pem   # the store, a plain download
ntp 10.0.2.2:12345            # a clock is part of the trust: https before it refuses
```

The TLS client is described in `docs/wiki/network.md`; the board has the copy
of mbedTLS that ESP-IDF carries and no command of TLS yet (ADR 0018).

## 5. Overrides

| Variable / argument | Default | Meaning |
|---|---|---|
| `IDF_EXPORT` | auto-detected | path to `export.sh` of another ESP-IDF |
| `IDF_TARGET` | `esp32` | the chip of the build |
| `IDF_BUILD` | `build` | the directory of the device build |
| `BUILD_DIR` | `build-host` | the directory of the host build |
| `ASAN_DIR` | `build-asan` | the directory of the sanitizer build |
| `COVERAGE_DIR` | `build-coverage` | the directory of the coverage build |
| `COVERAGE_THRESHOLD` | `70` | the least percentage of kernel lines the report accepts |
| `SOURCE_DATE_EPOCH` | `0` | the moment of the records and the build id of a reproducible build |
| `CONSOLE_SECONDS` | `30` | how long `device-test.sh` reads the console |
| `IDF_PORT` | auto | the serial port for `make idf-flash`/`idf-monitor` |

## 6. Releases

```bash
make ci                                        # the local list of checks
python3 tools/integrity_check.py --expect-version 1.2.0
git tag v1.2.0-pre && git push origin v1.2.0-pre
```

The gates of a release are the three sessions of 600 seconds, beside the
checks above:

```bash
make soak              # x86-64, one boot, ten minutes by default
make soak-host         # the host substrate, two cores, under TSan
make board-soak        # the board (needs the board on /dev/ttyACM0)
```

A tag `vX.Y.Z` runs the tests and the firmware build in GitHub Actions and
publishes a release with `dist/` (the binaries, their sums, `flash.sh`). A tag
with a dash (`vX.Y.Z-pre`) is a pre-release. The version of the kernel is
`KERNEL_VERSION_*` in `components/kernel/include/kernel/config.h` and must match
the tag.

## 7. Two notes

* `make ci` does not build the firmware: that needs ESP-IDF and is a separate
  `make idf-build` (the cloud does both).
* The device build writes `build/compile_commands.json`; the root
  `compile_commands.json` is a symlink to it, so clangd and the Serena MCP
  resolve symbols with the real target flags.
