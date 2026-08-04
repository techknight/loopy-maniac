#!/bin/bash
#
# Build the Loopy Sopwith ROMs.
#
# A thin wrapper around `make` that locates the Wonderful Toolchain in the
# usual places, so you do not have to remember where you installed it. Any
# arguments are passed straight through to make.
#
# Usage:
#   ./scripts/build.sh
#   ./scripts/build.sh clean
#   ./scripts/build.sh TRACE=1
#
set -e

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

# Respect an explicit setting; otherwise look where the toolchain usually is.
if [ -z "$WONDERFUL_TOOLCHAIN" ]; then
    for d in /opt/wonderful "$HOME/wonderful"; do
        if [ -x "$d/toolchain/gcc-sh-elf/bin/sh-elf-gcc" ]; then
            WONDERFUL_TOOLCHAIN="$d"
            break
        fi
    done
fi

if [ -z "$WONDERFUL_TOOLCHAIN" ]; then
    echo "ERROR: could not find a SuperH toolchain." >&2
    echo "Run ./scripts/setup-toolchain.sh first, or set" >&2
    echo "WONDERFUL_TOOLCHAIN to your install location." >&2
    exit 1
fi

echo "Toolchain: $WONDERFUL_TOOLCHAIN"
make WONDERFUL_TOOLCHAIN="$WONDERFUL_TOOLCHAIN" "$@"

# Only report artifacts when we actually built some.
if [ -f LoopySopwith.bin ]; then
    echo
    ls -l LoopySopwith.bin LoopySopwith-byteswapped.bin
fi
