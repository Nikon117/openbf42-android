#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-2.1-or-later
# Run in the build/android/codecs cache using the NDK toolchain.
set -eu
export PATH="$PWD/usr/bin:/usr/bin:$(/usr/bin/cygpath -u "$2"):/mingw64/bin:$PATH"
case "$1" in
  arm64-v8a) cpu=aarch64 ;;
  x86_64) cpu=x86_64 ;;
  *) exit 2 ;;
esac
abi=$1
target=$cpu-linux-android26
mkdir -p "$abi"
cd "$abi"
if [ ! -f configure ]; then
  tar -xf ../ffmpeg-7.1.5.tar.xz --strip-components=1
fi
if [ ! -f ffbuild/config.mak ]; then
  ./configure --disable-everything --disable-autodetect --disable-programs --disable-doc \
    --disable-network --disable-avfilter --disable-avdevice --disable-swresample --disable-swscale \
    --disable-debug --disable-iconv --disable-bzlib --disable-zlib --disable-lzma --disable-asm \
    --enable-decoder=bink,binkaudio_dct,binkaudio_rdft --enable-demuxer=bink --enable-protocol=file \
    --enable-small --enable-cross-compile --enable-pic --target-os=android --arch="$cpu" \
    --cc=clang --host-cc=clang --cxx=clang++ --ar=llvm-ar --nm=llvm-nm --strip=llvm-strip --ranlib=llvm-ranlib \
    --extra-cflags="--target=$target -ffunction-sections -fdata-sections -fvisibility=hidden" \
    --extra-ldflags="--target=$target"
fi
make -j"$3" libavcodec/libavcodec.a libavutil/libavutil.a libavformat/libavformat.a
