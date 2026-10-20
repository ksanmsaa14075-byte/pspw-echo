#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# OrbiSkate - installs the pinned PS4 build dependencies into tools/ (git-ignored).
# Same script for Forgejo Actions and local builds. Idempotent: skips what is already installed and verified.
#
#   tools/openorbis-0.5.4/OpenOrbis/PS4Toolchain   OpenOrbis PS4 Toolchain v0.5.4 (toolchain-llvm-18.tar.gz)
#   tools/goldhen-plugins-sdk                      GoldHEN Plugins SDK at commit bcea3c7
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TOOLS="$ROOT/tools"

OO_VERSION="v0.5.4"
OO_ARCHIVE="toolchain-llvm-18.tar.gz"
OO_URL="https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/$OO_VERSION/$OO_ARCHIVE"
OO_SHA256="3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526"
OO_DIR="$TOOLS/openorbis-0.5.4"

SDK_URL="https://github.com/GoldHEN/GoldHEN_Plugins_SDK.git"
SDK_COMMIT="bcea3c7ef0"
SDK_DIR="$TOOLS/goldhen-plugins-sdk"

GNM_URL="https://github.com/PS4-OpenGNM/opengnm.git"
GNM_COMMIT="4b295ca54c82c83acf308d1c646a2dfa9ae57350"
GNM_DIR="$TOOLS/opengnm"

mkdir -p "$TOOLS"

# OpenOrbis toolchain: download, verify, extract.
if [ ! -x "$OO_DIR/OpenOrbis/PS4Toolchain/bin/linux/create-fself" ]; then
    mkdir -p "$OO_DIR"
    if [ ! -f "$OO_DIR/$OO_ARCHIVE" ]; then
        echo "Downloading OpenOrbis $OO_VERSION"
        curl -fL --retry 3 -o "$OO_DIR/$OO_ARCHIVE.part" "$OO_URL"
        mv "$OO_DIR/$OO_ARCHIVE.part" "$OO_DIR/$OO_ARCHIVE"
    fi
    echo "$OO_SHA256  $OO_DIR/$OO_ARCHIVE" | sha256sum -c -
    tar -xzf "$OO_DIR/$OO_ARCHIVE" -C "$OO_DIR"
else
    echo "$OO_SHA256  $OO_DIR/$OO_ARCHIVE" | sha256sum -c - 2>/dev/null \
        || echo "OpenOrbis already extracted (archive not re-verified)"
fi

# GoldHEN Plugins SDK: clone at the pinned commit.
if [ ! -d "$SDK_DIR/.git" ]; then
    echo "Cloning GoldHEN Plugins SDK"
    git clone --quiet "$SDK_URL" "$SDK_DIR"
fi
git -C "$SDK_DIR" fetch --quiet origin
git -C "$SDK_DIR" -c advice.detachedHead=false checkout --quiet "$SDK_COMMIT"
actual="$(git -C "$SDK_DIR" rev-parse --short=10 HEAD)"
if [ "$actual" != "$SDK_COMMIT" ]; then
    echo "GoldHEN SDK is at $actual, expected $SDK_COMMIT" >&2
    exit 1
fi

# opengnm (MIT, clean-room GNM): only its surface/tiling code (src/gpuaddr) is built into the plugin, see notes/re/overlay_00_plan.md.
if [ ! -d "$GNM_DIR/.git" ]; then
    echo "Cloning opengnm"
    git clone --quiet "$GNM_URL" "$GNM_DIR"
fi
git -C "$GNM_DIR" fetch --quiet origin
git -C "$GNM_DIR" -c advice.detachedHead=false checkout --quiet "$GNM_COMMIT"
if [ "$(git -C "$GNM_DIR" rev-parse HEAD)" != "$GNM_COMMIT" ]; then
    echo "opengnm is not at $GNM_COMMIT" >&2
    exit 1
fi

echo "OO_PS4_TOOLCHAIN=$OO_DIR/OpenOrbis/PS4Toolchain"
echo "GOLDHEN_SDK=$SDK_DIR"
echo "OPENGNM=$GNM_DIR"
