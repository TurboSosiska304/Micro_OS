#!/bin/sh
#
# Install the host tools of a CI job when the archive is not answering.
#
# The firmware job of a release runs in the ESP-IDF container, which carries
# the toolchain of the board but no cmake, ninja or mkfs. A runner that loses
# its route to the Ubuntu archive for a minute leaves apt with no lists at
# all: `apt-get update` fails, and the installs that follow cannot even find
# cmake. Both releases of 2.4.2 ended there, with the release job skipped and
# three assets uploaded by hand. Retry the update and the installs with a
# bounded backoff, and still try an install when the archive stayed down —
# the image usually carries lists of its own.
#
# Usage: tools/ci_apt.sh PKG [PKG ...] [--optional PKG ...]
#
# The packages before `--optional` are required; those after it are asked for
# one by one, and a missing one is a sentence in the log, not a failed job
# (the medium of K18). CI_APT_TRIES and CI_APT_PAUSE set the number of
# attempts and the seconds between them; CI_APT_SUDO=1 prefixes apt with sudo
# for a job that is not a container.

set -u

TRIES="${CI_APT_TRIES:-4}"
PAUSE="${CI_APT_PAUSE:-5}"
APT="apt-get"
if [ "${CI_APT_SUDO:-0}" = "1" ]; then
    APT="sudo apt-get"
fi
OPTS="-o Acquire::Retries=3 -o Acquire::http::Timeout=20 -o Acquire::https::Timeout=20"

attempt() {
    label="$1"
    shift
    n=1
    while [ "$n" -le "$TRIES" ]; do
        # The options are fixed words of this script, not user input.
        # shellcheck disable=SC2086
        if $APT $OPTS "$@"; then
            return 0
        fi
        printf 'ci-apt: %s failed (attempt %s/%s)\n' "$label" "$n" "$TRIES" >&2
        n=$((n + 1))
        if [ "$n" -le "$TRIES" ]; then
            sleep "$PAUSE"
        fi
    done
    return 1
}

required=""
optional=""
mode="required"
for pkg in "$@"; do
    if [ "$pkg" = "--optional" ]; then
        mode="optional"
    elif [ "$mode" = "required" ]; then
        required="$required $pkg"
    else
        optional="$optional $pkg"
    fi
done

if ! attempt "the update" update -qq; then
    printf 'ci-apt: the archive stayed down; trying the lists of the image\n' >&2
fi

if [ -n "$required" ]; then
    # shellcheck disable=SC2086
    attempt "the install of$required" install -y -qq --no-install-recommends $required || exit 1
fi

for pkg in $optional; do
    if ! attempt "the install of $pkg" install -y -qq --no-install-recommends "$pkg"; then
        printf 'ci-apt: the image has no %s\n' "$pkg" >&2
    fi
done
