#!/bin/bash
# LoopyManiac
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the ROM.
#
# Locates the Wonderful Toolchain in either of the two places it normally
# lives, then builds. Arguments go on to make.
#
# Usage: scripts/build.sh [make args...]
#   With no arguments (or only NESROM= / WONDERFUL_TOOLCHAIN=, which say
#   where things are rather than what to build) it is a release build: it
#   builds from clean and files the ROMs under release/.
#
set -e

if [ -z "$WONDERFUL_TOOLCHAIN" ]; then
    for d in /opt/wonderful "$HOME/wonderful"; do
        if [ -x "$d/toolchain/gcc-sh-elf/bin/sh-elf-gcc" ]; then
            WONDERFUL_TOOLCHAIN="$d"
            break
        fi
    done
fi

if [ -z "$WONDERFUL_TOOLCHAIN" ]; then
    echo "Wonderful Toolchain not found in /opt/wonderful or \$HOME/wonderful." >&2
    echo "Run scripts/setup-toolchain.sh first, or set WONDERFUL_TOOLCHAIN." >&2
    exit 1
fi

SRC="$(cd "$(dirname "$0")/.." && pwd)"

RELEASE=1
for a in "$@"; do
    case "$a" in
        NESROM=*|WONDERFUL_TOOLCHAIN=*) ;;
        *) RELEASE=0 ;;
    esac
done

# make compares timestamps, not flags, so objects left by a test build
# (AUTOPILOT=, PROFILE=1, ...) would be linked into the release unchanged.
# A release therefore starts from clean; build/, the extracted game data,
# is kept.
if [ "$RELEASE" = 1 ]; then
    make -C "$SRC" clean >/dev/null
fi

make -C "$SRC" WONDERFUL_TOOLCHAIN="$WONDERFUL_TOOLCHAIN" "$@"

[ "$RELEASE" = 1 ] || exit 0

# A release build files its ROM under release/ by the No-Intro convention,
# the version from the newest v* tag (the one the splash shows): the native
# image, and the little-endian one of the same name in
# release/LittleEndian-for-MAME/. Builds with any other switch are test
# builds and leave release/ alone.
TITLE="Maniac Mansion (USA)"
VER="$(sed -n 's/^#define MM_VERSION "\(.*\)"$/\1/p' "$SRC/build/mm_version.h")"
[ -n "$VER" ] || VER=v0.0
NAME="$TITLE ($VER) (Aftermarket) (Unl).bin"
LE="$SRC/release/LittleEndian-for-MAME"
mkdir -p "$LE"
# An older version's copies go, so the folder holds one.
rm -f "$SRC/release/$TITLE (v"*") (Aftermarket) (Unl).bin" \
      "$LE/$TITLE (v"*") (Aftermarket) (Unl).bin"
cp "$SRC/LoopyManiac.bin" "$SRC/release/$NAME"
cp "$SRC/LoopyManiac-little-endian.bin" "$LE/$NAME"
echo "release/$NAME (and release/LittleEndian-for-MAME/)"

# Whether this is the released ROM, byte for byte (tools/mm_releases.txt).
# The game data in it is the user's own dump, but the build checks that dump
# against one MD5, so the same source and the same compiler give the same
# bytes on anyone's machine.
SUM="$(sha1sum "$SRC/LoopyManiac.bin" | cut -d' ' -f1)"
REL="$(awk -v s="$SUM" '$2 == s { print $1; exit }' "$SRC/tools/mm_releases.txt")"
if [ -n "$REL" ]; then
    echo "Identical to the released $REL ROM (sha1 $SUM)."
elif grep -q "^$VER " "$SRC/tools/mm_releases.txt"; then
    echo "Not identical to the released $VER ROM (sha1 $SUM). That is expected"
    echo "if the source has changed since $VER. If it has not, the likely"
    echo "cause is another compiler: $VER was built with the Wonderful"
    echo "Toolchain's sh-elf-gcc 13.1.0."
fi
