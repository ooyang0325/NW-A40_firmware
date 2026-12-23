#!/usr/bin/env bash
set -euo pipefail

prefix="$(realpath -m "${1:?usage: build_armv7_codecs.sh INSTALL_PREFIX}")"
work="$PWD/.codecs-build.$$"
(umask 077; mkdir -- "$work")
trap 'rm -rf -- "$work"' EXIT

flags="-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -O3 -fPIC -U_FORTIFY_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32"
export PKG_CONFIG_PATH=
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
base=https://deb.debian.org/debian/pool/main

build_codec() {
    local source="$1" url="$2" hash="$3" tarball="$work/${2##*/}"
    shift 3
    curl -fsSL --retry 2 -o "$tarball" "$base/$url"
    printf '%s  %s\n' "$hash" "$tarball" | sha256sum -c -
    tar -xf "$tarball" -C "$work"
    (
        cd "$work/$source"
        CC=arm-linux-gnueabihf-gcc CFLAGS="$flags" \
            ./configure --host=arm-linux-gnueabihf --prefix="$prefix" \
            --enable-static --disable-shared "$@"
        make -j"$(nproc)"
        make install
    )
}

build_codec libogg-1.3.5 libo/libogg/libogg_1.3.5.orig.tar.xz \
    c4d91be36fc8e54deae7575241e03f4211eb102afb3fc0775fbbc1b740016705
build_codec opus-1.5.2 o/opus/opus_1.5.2.orig.tar.gz \
    65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1 \
    --disable-rtcd --disable-extra-programs --disable-doc
build_codec opusfile-0.12 o/opusfile/opusfile_0.12.orig.tar.gz \
    118d8601c12dd6a44f52423e68ca9083cc9f2bfe72da7a8c1acb22a80ae3550b \
    --disable-http --disable-examples --disable-doc
build_codec libvorbis-1.3.7 libv/libvorbis/libvorbis_1.3.7.orig.tar.gz \
    0e982409a9c3fc82ee06e08205b1355e5c6aa4c36bca58146ef399621b0ce5ab \
    --with-ogg="$prefix" --disable-examples --disable-docs

for codec in ogg opus opusfile vorbis vorbisfile vorbisenc; do
    test -f "$prefix/lib/lib$codec.a"
done
for header in ogg/ogg.h opus/opus.h opus/opusfile.h vorbis/codec.h vorbis/vorbisfile.h vorbis/vorbisenc.h; do
    test -f "$prefix/include/$header"
done
