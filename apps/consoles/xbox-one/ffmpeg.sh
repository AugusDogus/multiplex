#!/usr/bin/env bash
# Builds FFmpeg's H.264, MPEG-2 and AAC decoders as static LGPL libraries for a
# UWP app. Run it in MSYS2 with make, nasm and diffutils, started from a Visual
# Studio x64 prompt with MSYS2_PATH_TYPE=inherit:
#   C:\msys64\usr\bin\bash.exe -l /d/multiplex/apps/consoles/xbox-one/ffmpeg.sh <directory>
set -euo pipefail

version=7.1.1
sha256=733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1
prefix=$(cygpath -u "${1:?where to install it}")

# MSYS2 has a link.exe of its own, which is not Microsoft's.
PATH=$(dirname "$(command -v cl)"):$PATH
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
curl -fsSLo ffmpeg.tar.xz "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz"
echo "$sha256  ffmpeg.tar.xz" | sha256sum -c -
tar -xJf ffmpeg.tar.xz
cd "ffmpeg-$version"
# Left out of the list when the AV1 decoder is, though H.264 needs it.
echo 'OBJS-$(CONFIG_H264_DECODER) += aom_film_grain.o' >>libavcodec/Makefile
./configure --prefix="$prefix" --toolchain=msvc --enable-cross-compile \
  --arch=x86_64 --target-os=win64 --enable-static --disable-shared \
  --disable-everything --disable-autodetect --disable-programs --disable-doc \
  --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale \
  --disable-swresample --disable-network --disable-debug --enable-w32threads \
  --enable-decoder=h264,mpeg2video,aac --enable-parser=h264,mpegvideo \
  --extra-cflags='-MT -DWINAPI_FAMILY=WINAPI_FAMILY_APP -D_WIN32_WINNT=0x0A00' \
  --extra-ldflags='-APPCONTAINER WindowsApp.lib' ||
  { tail -n 40 ffbuild/config.log; exit 1; }
make -j"$(nproc)"
make install
