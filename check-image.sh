#!/bin/sh
# Whether autoexec.bin is the launcher of this source:  ./check-image.sh [vNUMBER]
# With a release's tag it also compares that with LAUNCHER_VERSION.
cd "$(dirname "$0")" || exit 2
fail() { echo "check-image.sh: $*" >&2; exit 1; }
[ -s autoexec.bin ] && read -r sum id < autoexec.txt || fail "autoexec.bin or autoexec.txt is missing (README.md, \"Build autoexec.bin\")"
have=$({ sha256sum 2>/dev/null || shasum -a 256; } < autoexec.bin | cut -c1-64)
[ "$have" = "$sum" ] || fail "autoexec.bin is not the file that autoexec.txt describes"
now=$(./build.sh id)
[ "$id" = "$now" ] || fail "autoexec.bin was made from $id, and the source is now $now"
version=$(sed -n 's/^#define LAUNCHER_VERSION \([0-9]*\).*/\1/p' src/boot.h)
[ -z "${1:-}" ] || [ "$1" = "v$version" ] || fail "the tag is $1, and LAUNCHER_VERSION is $version"
echo "autoexec.bin: launcher $version ($id), SHA-256 $sum"
