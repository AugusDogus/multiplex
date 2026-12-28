#!/usr/bin/env sh
# Writes what has to go with a console's program when somebody else gets it: the
# license of everything in it, the sources of its libraries, and how they were
# built. Versions and flags come from the files that build it, so they cannot differ.
#
# Usage: licenses.sh xbox-one|gamecube|wii <directory> [<directory for the sources>]
# The sources are the archives that FFmpeg and Mbed TLS are built from, 16 MB. They
# have to be offered in the same place as the program.
# MPX_COMMIT names the commit the program is from; without it, the one checked out.
set -eu

CONSOLES=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ROOT=$(CDPATH= cd -- "$CONSOLES/../.." && pwd)
CONSOLE=${1:?xbox-one, gamecube or wii}
OUT=${2:?where to write it}
SOURCES=${3:-}
FONTS=$ROOT/packages/mpx-core/fonts
COMMIT=${MPX_COMMIT:-$(git -C "$ROOT" rev-parse HEAD)}
REPOSITORY=https://github.com/AugusDogus/multiplex

case $CONSOLE in
  xbox-one)
    NAME='Xbox One'
    BUILD="xbox-one/ffmpeg.sh xbox-one/mbedtls_xbox_one_config.h xbox-one/CMakeLists.txt"
    TEXTS=
    ;;
  gamecube | wii)
    NAME=GameCube
    TEXTS="libogc.txt lwIP-and-lwBT-BSD.txt newlib.txt"
    [ "$CONSOLE" = gamecube ] || {
      NAME=Wii
      TEXTS="$TEXTS wiiuse-GPL-3.0-with-linking-exception.txt"
    }
    BUILD="gx-common/Containerfile gx-common/mbedtls_gx_config.h gx-common/gx.mk"
    ;;
  *)
    echo "There is no list of what the $CONSOLE program links. ENGINEERING.md" \
      "(Licensing) says what is known; add it here before you share a build." >&2
    exit 1
    ;;
esac

# version <what comes before it> <what comes after it>: as the build files have it.
version() {
  found=$(cd "$CONSOLES" && for file in $BUILD; do cat "$file"; done |
    sed -nE "s|.*$1([0-9]+\.[0-9.]*[0-9])$2.*|\1|p" | head -n 1)
  [ -n "$found" ] || {
    echo "The files that build it for $NAME no longer name a version after $1." >&2
    exit 1
  }
  echo "$found"
}
case $CONSOLE in
  xbox-one) FFMPEG=$(version 'version=' '') ;;
  *) FFMPEG=$(version '/ffmpeg-' '\.tar') ;;
esac
MBEDTLS=$(version '/mbedtls-' '\.tar')
FFMPEG_URL=https://ffmpeg.org/releases/ffmpeg-$FFMPEG.tar.xz
MBEDTLS_URL=https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS/mbedtls-$MBEDTLS.tar.bz2

# source_of <address>: puts that archive in $SOURCES, if it is the one we build from.
# The Xbox One's build files have the checksums.
source_of() {
  archive=$SOURCES/${1##*/}
  [ -s "$archive" ] || curl -fsSL --retry 3 -o "$archive" "$1"
  sum=$(sha256sum "$archive" | cut -d ' ' -f 1)
  cat "$CONSOLES/xbox-one/ffmpeg.sh" "$CONSOLES/xbox-one/CMakeLists.txt" | grep -q "$sum" || {
    rm -f "$archive"
    echo "$1 is not the archive that we build from: its checksum is $sum. It was" \
      "deleted. Try again, and if that does not help, compare xbox-one/ffmpeg.sh and" \
      "xbox-one/CMakeLists.txt." >&2
    exit 1
  }
}
if [ -n "$SOURCES" ]; then
  mkdir -p "$SOURCES"
  source_of "$FFMPEG_URL"
  source_of "$MBEDTLS_URL"
fi

rm -rf "$OUT"
mkdir -p "$OUT/build"
cp "$ROOT/LICENSE.md" "$OUT/Multiplex-MIT.txt"
cp "$FONTS"/*-OFL.txt "$OUT/"
for text in FFmpeg-LGPL-2.1.txt MbedTLS-Apache-2.0-or-GPL-2.0.txt \
  Lucide-ISC-and-MIT.txt $TEXTS; do
  cp "$CONSOLES/licenses/$text" "$OUT/"
done
for file in $BUILD; do cp "$CONSOLES/$file" "$OUT/build/"; done

{
  cat <<EOF
Multiplex for $NAME

Multiplex is free software under the MIT license (Multiplex-MIT.txt). It is not
affiliated with or endorsed by Plex. This program was built from

  $REPOSITORY
  commit $COMMIT

It contains these, each under its own license:

- FFmpeg $FFMPEG, libavcodec and libavutil only, with the H.264, MPEG-2 and AAC
  decoders. GNU Lesser General Public License 2.1 or later: FFmpeg-LGPL-2.1.txt.
  It is built without the parts that are under the GPL. This software is based in
  part on the work of the Independent JPEG Group.
  $FFMPEG_URL
- Mbed TLS $MBEDTLS, under the Apache License 2.0:
  MbedTLS-Apache-2.0-or-GPL-2.0.txt.
  $MBEDTLS_URL
- Letters drawn from Inter and Noto Sans, under the SIL Open Font License 1.1:
  Inter-OFL.txt, NotoSansCJK-OFL.txt, NotoSansArmenian-OFL.txt and
  NotoSansGeorgian-OFL.txt.
- The outline of its logo, the Command icon of Lucide: Lucide-ISC-and-MIT.txt.
- Root certificates from Mozilla's list, packages/mpx-core/include/mpx_ca_bundle.h
  in the repository above. That list is under https://mozilla.org/MPL/2.0/.
EOF
  case $CONSOLE in
    xbox-one)
      echo "- Microsoft's C and C++ runtime, as Visual Studio links it."
      ;;
    *)
      cat <<EOF
- libogc, with the network and Bluetooth stacks it includes: libogc.txt and
  lwIP-and-lwBT-BSD.txt. https://github.com/devkitPro/libogc
- newlib, its C library: newlib.txt. https://sourceware.org/newlib/
- Parts of GCC's own library, under the GPL with the GCC Runtime Library Exception,
  which asks for nothing here.
EOF
      ;;
  esac
  [ "$CONSOLE" != wii ] || cat <<EOF
- wiiuse, for the Wii Remote, under the GPL 3 with an exception for programs that
  link it: wiiuse-GPL-3.0-with-linking-exception.txt. It is a part of libogc.
EOF
  cat <<EOF

THE SOURCES

The sources of FFmpeg and Mbed TLS are in the same place that this program was
downloaded from: ${FFMPEG_URL##*/} and ${MBEDTLS_URL##*/}, as their
authors published them. If you pass this program on, pass those on with it.

The folder build has the scripts, flags and settings that both were built with, and
the small changes made to them. With those, the two archives and the repository above
at that commit, you can build this program again, also with an FFmpeg you have
changed. You may do that, and take the program apart to find mistakes in it.
EOF
} > "$OUT/README.txt"
