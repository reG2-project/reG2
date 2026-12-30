#!/bin/sh
# webos_ipk.sh <build dir> <deps prefix> <out dir>: the LG webOS package, reG2-webos-arm.ipk, packed with LG's
# ares-package (in PATH, ci.sh): reg2 with libopenal.so.1 next to it, SDL-webOS's libSDL3.so.0 in lib/, the TV's
# README, the icons and the licences. The game's files are installed by the setup on the TV, from a USB stick or the
# TV's own storage (webos/README.md).
set -eu
B=$1; P=$2; OUT=$3
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d)
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
# webOS takes a version of three numbers: CMake's, without a suffix such as -dev.
V=$(sed -n 's/^GTA2_VERSION:[A-Z]*=//p' "$B/CMakeCache.txt")
V=${V%%-*}
ID=$(sed -n 's/.*"id": "\(.*\)".*/\1/p' "$HERE/webos/appinfo.json")

A=$T/app
mkdir -p "$A/lib" "$A/licenses"
llvm-strip --strip-all -R .comment -o "$A/reg2" "$B/reg2"
llvm-strip --strip-unneeded -R .comment -o "$A/libopenal.so.1" "$B/libopenal.so.1"
llvm-strip --strip-unneeded -R .comment -o "$A/lib/libSDL3.so.0" "$P/lib/libSDL3.so.0"
chmod 755 "$A/reg2"
chmod 644 "$A/libopenal.so.1" "$A/lib/libSDL3.so.0"
# The newest glibc symbol version they need: the oldest TV firmware they start on.
llvm-objdump -T "$A/reg2" "$A/libopenal.so.1" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -n 1
sed "s/@VERSION@/${V:-0.0.0}/" "$HERE/webos/appinfo.json" > "$A/appinfo.json"
cp "$HERE/webos/icon.png" "$HERE/webos/largeIcon.png" "$A/"
cp "$P/share/gamecontrollerdb.txt" "$A/gamecontrollerdb.txt"
cp "$HERE/webos/README.md" "$A/README.md"
cp "$HERE/../README.md" "$A/README-port.md"
cp "$P"/licenses/* "$A/licenses/"

ares-package --no-minify -o "$T" "$A" > /dev/null
mv "$T/${ID}_${V:-0.0.0}_arm.ipk" "$OUT/reG2-webos-arm.ipk"
echo "$OUT/reG2-webos-arm.ipk"
rm -rf "$T"
