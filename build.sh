#!/bin/sh
# Builds the launcher's program.
#   build.sh host OUT      for this PC, with pictures instead of a display (the tests)
#   build.sh unit OUT      for the SP-16, inside DriftOS's toolchain image, or with $CC and $SYSROOT set
#   build.sh iso OUT PROGRAM    the image to encrypt with encrypt.py (needs xorriso)
#   build.sh id            twelve characters that change when the launcher does
set -e
here=$(cd "$(dirname "$0")" && pwd)
what=${1:-} out=${2:-}
id() { (cd "$here" && cat autoexec.sh runner.sh ctl.sh build.sh src/*.[ch] src/*/*.[ch] third_party/zlib/*.[ch]) | { sha256sum 2>/dev/null || shasum -a 256; } | cut -c1-12; }
[ "$what" != id ] || { id; exit; }
[ -n "$out" ] || { sed -n '2,6p' "$0"; exit 2; }
mkdir -p "$(dirname "$out")"
zlib=$here/third_party/zlib
program=${3:-}
this=launcher-id:$(id)
set -- "$zlib/adler32.c" "$zlib/crc32.c" "$zlib/inffast.c" "$zlib/inflate.c" "$zlib/inftrees.c" "$zlib/uncompr.c" "$zlib/zutil.c"
flags="-std=gnu99 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Wshadow -Wno-format-truncation -Werror"
case $what in
host)
    # shellcheck disable=SC2086
    "${CC:-gcc}" -O1 -g -DBM_HOST "-DLAUNCHER_ID=\"${this#*:}\"" $flags ${SANITIZE:-} -isystem "$zlib" "$here"/src/*.c "$here"/src/*/*.c "$@" -o "$out" -lm -lpthread -ldl
    ;;
unit)
    # The unit's librt has clock_gettime and needs libpthread, which the linker does not look for on its own
    cc=${CC:-arm-linux-gnueabi-gcc}
    # shellcheck disable=SC2086
    "$cc" -O2 "-DLAUNCHER_ID=\"${this#*:}\"" $flags -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp -fno-pie -no-pie \
        -ffunction-sections -fdata-sections -Wl,--gc-sections -static-libgcc ${SYSROOT:+--sysroot="$SYSROOT"} \
        -isystem "$zlib" "$here"/src/*.c "$here"/src/*/*.c "$@" -o "$out" -lm -lrt -lpthread -ldl
    "${STRIP:-${cc%gcc}strip}" "$out"
    ;;
iso)
    [ -f "$program" ] || { echo "build.sh iso OUT PROGRAM" >&2; exit 2; }
    LC_ALL=C grep -q "$this" "$program" || { echo "build.sh: $program was not built from this source ($this)" >&2; exit 1; }
    stage=$(mktemp -d)
    trap 'rm -r "$stage"' EXIT
    cp "$here/autoexec.sh" "$here/runner.sh" "$here/ctl.sh" "$here/README.md" "$here/LICENSE" "$stage"
    cp "$program" "$stage/bootmenu"
    mkdir "$stage/licenses"
    cp "$here"/licenses/*.txt "$stage/licenses"
    cp "$zlib/LICENSE" "$stage/licenses/ZLIB-LICENSE.txt"
    echo "$this" > "$stage/version"
    chmod 755 "$stage"/*.sh "$stage/bootmenu" "$stage/licenses"
    chmod 644 "$stage/version" "$stage/README.md" "$stage/LICENSE" "$stage"/licenses/*
    # The same files make the same image
    find "$stage" -exec env TZ=UTC touch -t 202512240000.00 {} +
    SOURCE_DATE_EPOCH=1766534400 xorriso -as mkisofs -quiet -r -J -V AUTOEXEC -o "$out" "$stage"
    echo "$out: launcher $(cat "$stage/version"), $(wc -c < "$out") bytes"
    ;;
*) echo "build.sh: host, unit, iso or id, not $what" >&2; exit 2 ;;
esac
