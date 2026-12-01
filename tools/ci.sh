#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Build and host tests; CI and people run the same script. Loads nothing.
# Prints "SKIPPED: ..." for every check that can't run here.
set -eu
CDPATH= cd -- "$(dirname -- "$0")/.."

make clean
make test     # ASan/UBSan
make layout   # needs the macOS SDK
make kext     # compiles and links, loads nothing

set -- /Library/Developer/KDKs/KDK_*_25G241.kdk
if [ -d "$1" ]; then
    make KDK="$1" symbols abi-fresh
else
    echo "SKIPPED: symbol check and ABI table freshness, no 25G241 KDK on this machine"
    if [ -n "${GITHUB_ACTIONS:-}" ]; then
        echo "::warning::no KDK: a missing import or a stale ABI table would not be noticed here (see #20)"
    fi
fi
