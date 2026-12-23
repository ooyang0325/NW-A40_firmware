#!/usr/bin/env bash
set -euo pipefail

prefix="$(realpath -m "${1:?usage: build_armv7_soxr.sh INSTALL_PREFIX}")"
work="$PWD/.soxr-build.$$"
(umask 077; mkdir -- "$work")
trap 'rm -rf -- "$work"' EXIT

tarball="$work/soxr-0.1.3.tar.xz"
curl -fsSL --retry 2 -o "$tarball" \
    https://deb.debian.org/debian/pool/main/libs/libsoxr/libsoxr_0.1.3.orig.tar.xz
printf '%s  %s\n' b111c15fdc8c029989330ff559184198c161100a59312f5dc19ddeb9b5a15889 "$tarball" |
    sha256sum -c -
tar -xf "$tarball" -C "$work"
cmake -S "$work/soxr-0.1.3-Source" -B "$work/build" \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DCMAKE_SYSTEM_NAME=Linux \
    -DCMAKE_SYSTEM_PROCESSOR=arm \
    -DCMAKE_C_COMPILER=arm-linux-gnueabihf-gcc \
    -DCMAKE_C_FLAGS="-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -O3 -fPIC -U_FORTIFY_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32" \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_EXAMPLES=OFF \
    -DWITH_OPENMP=OFF -DWITH_LSR_BINDINGS=OFF -DWITH_AVFFT=OFF \
    -DWITH_DOUBLE_PRECISION=OFF -DWITH_CR32S=ON \
    -DCMAKE_INSTALL_PREFIX="$prefix"
cmake --build "$work/build" --parallel "$(nproc)"
cmake --install "$work/build"
test -f "$prefix/include/soxr.h"
test -f "$prefix/lib/libsoxr.a"
