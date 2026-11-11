# SPDX-License-Identifier: GPL-3.0-or-later
# OrbiSkate - CI build image: clang-18, lld-18 and the pinned tools/ already installed, so a run only does checkout + make.
# Built once on the runner host (not by CI):
#   docker build -t orbiskate-ci:1 -f scripts/ci/Dockerfile .
# Bump the tag in build.yml when setup-toolchain.sh pins change a lot (small changes are fetched at run time anyway).
FROM catthehacker/ubuntu:act-24.04
RUN apt-get update \
 && apt-get install -y --no-install-recommends clang-18 lld-18 curl git ca-certificates \
 && rm -rf /var/lib/apt/lists/*
COPY scripts/ci/setup-toolchain.sh /opt/orbiskate/scripts/ci/setup-toolchain.sh
RUN bash /opt/orbiskate/scripts/ci/setup-toolchain.sh \
 && rm -f /opt/orbiskate/tools/openorbis-0.5.4/*.tar.gz.part
