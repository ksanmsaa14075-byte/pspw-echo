#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Downloads the pinned third-party files of the launcher into third_party/ (git-ignored). Idempotent.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
mkdir -p third_party

# miniz: zip extraction for Thunderstore mods (the toolchain ships no zlib).
if [ ! -f third_party/miniz/miniz.c ]; then
  mkdir -p third_party/miniz
  curl -fL --retry 3 -o third_party/miniz.zip \
    "https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip"
  echo "ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5  third_party/miniz.zip" | sha256sum -c -
  unzip -oq third_party/miniz.zip miniz.c miniz.h LICENSE -d third_party/miniz
  rm third_party/miniz.zip
fi

# PkgTool.Core is .NET Core 3.0: it needs OpenSSL 1.1, which current distros no longer ship.
# Unpack it locally; the Makefile points LD_LIBRARY_PATH at it.
if [ ! -f third_party/openssl11/libssl.so.1.1 ]; then
  DEB=libssl1.1_1.1.1f-1ubuntu2.24_amd64.deb
  mkdir -p third_party/openssl11 third_party/ssl-extract
  curl -fL --retry 3 -o third_party/$DEB "https://archive.ubuntu.com/ubuntu/pool/main/o/openssl/$DEB"
  echo "7cf39d70a639017d1dd7c8d36daa2258063608688e449fddf40ffdd46f992a78  third_party/$DEB" | sha256sum -c -
  dpkg-deb -x third_party/$DEB third_party/ssl-extract
  cp third_party/ssl-extract/usr/lib/x86_64-linux-gnu/lib{ssl,crypto}.so.1.1 third_party/openssl11/
  rm -rf third_party/ssl-extract third_party/$DEB
fi
