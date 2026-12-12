#!/bin/sh
# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# Writes SHA256SUMS for all release files in <dir>. Usage: checksums.sh <dir>
set -eu
cd "$1"
rm -f SHA256SUMS
sha256sum $(ls | grep -E '\.(msi|zip)$') >SHA256SUMS
cat SHA256SUMS
