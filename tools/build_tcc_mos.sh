#!/bin/sh
set -eu

# Build TinyCC as a MOS x86-64 MOX1 program.
# tcc is LGPL-2.1-or-later: its source is NOT in this tree (ADR 0025).
# This script fetches the pinned upstream commit, applies tools/tcc-mos.patch,
# compiles against the MOS ulibc, and produces a MOX1 image.

TCC_COMMIT="79ba990dfc2204b501de5d4c487f5f5d06b664e2"
TCC_URL="https://repo.or.cz/tinycc.git"

usage() {
    echo "usage: $0 --wt <worktree> --out <tcc.mox> [--src <tcc-src-dir>] [--build <dir>]" >&2
    exit 2
}

WT= OUT= SRC= BLD=
while [ $# -gt 0 ]; do
    case "$1" in
        --wt) WT=$2; shift 2 ;;
        --out) OUT=$2; shift 2 ;;
        --src) SRC=$2; shift 2 ;;
        --build) BLD=$2; shift 2 ;;
        *) usage ;;
    esac
done
[ -n "$WT" ] && [ -n "$OUT" ] || usage
WT=$(cd "$WT" && pwd)
OUT=$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")

if [ -z "$BLD" ]; then BLD=$(mktemp -d /tmp/mos-tcc-build.XXXXXX); fi
mkdir -p "$BLD"

if [ -z "$SRC" ]; then
    if [ -d "/tmp/tcc-src/.git" ]; then
        SRC="/tmp/tcc-src"
    else
        SRC="$BLD/tcc-src"
        if [ ! -d "$SRC/.git" ]; then
            git clone --depth 1 "$TCC_URL" "$SRC" >/dev/null 2>&1 || git clone "$TCC_URL" "$SRC" >/dev/null 2>&1
            git -C "$SRC" checkout "$TCC_COMMIT" >/dev/null 2>&1 || true
        fi
    fi
fi
SRC=$(cd "$SRC" && pwd)

# Apply MOS patch to a fresh copy
WORK="$BLD/tcc-mos"
rm -rf "$WORK"
cp -a "$SRC" "$WORK"
patch -p1 -d "$WORK" < "$WT/tools/tcc-mos.patch" >/dev/null

# Build ulibc for MOS
INC="$BLD/include"
OBJ="$BLD/obj"
rm -rf "$INC" "$OBJ"
mkdir -p "$INC/kernel" "$OBJ"
cp -R "$WT/components/libc/user/include/." "$INC/"
for h in types.h vfs.h task.h signal.h ksys.h errno.h exec.h; do
    cp "$WT/components/kernel/include/kernel/$h" "$INC/kernel/$h"
done
cp "$WT/ports/port_x86_64/programs/prog.h" "$INC/prog.h"
sh "$WT/tools/sdk/build_libc.sh" --src "$WT/components/libc/user/src" --include "$INC" \
    --out "$BLD/libc.a" --crt0 "$BLD/crt0.o" --heap 2097152 --werror --objects "$OBJ" >/dev/null

# Compile tcc (ONE_SOURCE) as MOS userland
GCC_INC=$(gcc -print-file-name=include)
# The build directory is made fresh for every build (`mktemp -d`), and the
# compiler writes the name of a source into `__FILE__`: the six random
# characters of tcc's `/tmp/mos-tcc-build.XXXXXX` then land in the binary and
# two builds of the same sources are two different images (`make
# reproducible`, 5 December 2026). The map names the build directory `.`, so
# the bytes of tcc.mox are the bytes of the sources.
CFLAGS="-Os -ffreestanding -ffile-prefix-map=$BLD=. -fno-stack-protector -fno-pic -fno-pie -mno-red-zone -march=x86-64 \
-fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections -Wall -Wextra \
-Wno-unused-parameter -Wno-sign-compare -Wno-pointer-sign -Wno-unused-function \
-Wno-missing-field-initializers -Wno-implicit-fallthrough -Wno-old-style-declaration -Wno-implicit-function-declaration \
-nostdinc -isystem $INC -isystem $GCC_INC -I$WORK -I$INC -I$WT/components/kernel/include \
-DMICROOS_USERLAND -DTCC_TARGET_X86_64 -DCONFIG_TCC_STATIC=1 -DCONFIG_TCC_BACKTRACE=0 \
-DCONFIG_TCC_BCHECK=0 -DCONFIG_TCC_SEMLOCK=0 -DCONFIG_TCC_OUTPUT_MOX=1"
mkdir -p "$BLD/tccobj"
gcc $CFLAGS -c "$WORK/tcc.c" -o "$BLD/tccobj/tcc.o"

sh "$WT/tools/link_program.sh" --cc gcc --script "$WT/ports/port_x86_64/programs/program.ld" \
    --entry _start --out "$OUT" --base 0x10000000 --arch x86-64 --mkprog "$WT/tools/mkprog.sh" \
    -- -Os -Wl,--gc-sections "$BLD/tccobj/tcc.o" "$BLD/crt0.o" "$BLD/libc.a" >/dev/null

# Install tcc internal headers (LGPL, part of tcc package) for the on-device compiler
TCC_INC="$(dirname "$OUT")/tcc-include"
rm -rf "$TCC_INC"
mkdir -p "$TCC_INC"
for f in "$WORK"/include/*.h "$WORK"/tcclib.h; do
    [ -f "$f" ] && cp "$f" "$TCC_INC/"
done
# License text travels with the binary image
if [ -f "$WORK/COPYING" ]; then cp "$WORK/COPYING" "$(dirname "$OUT")/tcc-COPYING"; fi
echo "tcc.mox: $OUT"
