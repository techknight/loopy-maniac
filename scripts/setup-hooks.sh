#!/bin/bash
# LoopyManiac
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Point git at the repository's hooks (scripts/hooks/): the pre-commit guard
# that keeps the game's bytes out of the repository.
set -e
cd "$(dirname "$0")/.."
git config core.hooksPath scripts/hooks
chmod +x scripts/hooks/* scripts/*.sh
echo "hooks installed: $(git config core.hooksPath)"
