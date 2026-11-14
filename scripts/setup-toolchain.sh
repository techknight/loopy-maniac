#!/bin/bash
#
# Install the SuperH (SH-1) cross-compiler needed to build LoopyManiac.
#
# Uses the Wonderful Toolchain. By default everything goes into
# ~/wonderful, which needs no root; set WONDERFUL_TOOLCHAIN to install
# elsewhere (/opt/wonderful is the conventional system-wide location, but
# writing there requires root).
#
# The toolchain is Linux-only. On Windows, run this inside WSL2.
#
# Usage:
#   ./scripts/setup-toolchain.sh
#   WONDERFUL_TOOLCHAIN=/opt/wonderful ./scripts/setup-toolchain.sh
#
set -e

WF="${WONDERFUL_TOOLCHAIN:-$HOME/wonderful}"
BOOTSTRAP_URL="https://wonderful.asie.pl/bootstrap/wf-bootstrap-x86_64.tar.gz"

echo "Installing the Wonderful Toolchain into: $WF"

# Bootstrap wf-pacman if it is not already there. It resolves its own paths
# relative to the binary, so an unpacked-in-place install works fine.
if [ ! -x "$WF/bin/wf-pacman" ]; then
    echo "==> Fetching bootstrap"
    mkdir -p "$WF"
    tmp="$(mktemp -d)"
    curl -fsSL -o "$tmp/wf-bootstrap.tar.gz" "$BOOTSTRAP_URL"
    tar xzf "$tmp/wf-bootstrap.tar.gz" -C "$WF"
    rm -rf "$tmp"
else
    echo "==> wf-pacman already present, skipping bootstrap"
fi

export PATH="$WF/bin:$PATH"

echo "==> Syncing package databases"
wf-pacman -Syu --noconfirm

echo "==> Installing toolchain-gcc-sh-elf"
wf-pacman -S --noconfirm toolchain-gcc-sh-elf

CC="$WF/toolchain/gcc-sh-elf/bin/sh-elf-gcc"
if [ ! -x "$CC" ]; then
    echo "ERROR: expected compiler not found at $CC" >&2
    exit 1
fi

echo
echo "Installed:"
"$CC" --version | head -1
echo
echo "Now build with:"
if [ "$WF" = "/opt/wonderful" ] || [ "$WF" = "$HOME/wonderful" ]; then
    echo "  scripts/build.sh"
else
    echo "  WONDERFUL_TOOLCHAIN=$WF scripts/build.sh"
fi
