#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 3 && $# != 4 ]]; then
    echo "Usage: $0 <debs-arm64.zip> <libxml2-16_arm64.deb> <new-output-directory> [Darling macOS SDK directory]" >&2
    exit 2
fi

here=$(cd -- "$(dirname -- "$0")" && pwd -P)
archive=$(realpath -- "$1")
xml_deb=$(realpath -- "$2")
out=$3
printf '%s  %s\n' \
    df84dabf25227418da4724a1462848c426aac914384e241ea4a0f5c6fab658f5 "$archive" \
    2d2c8c56f50f5ae2371aec0dcf62a291db858bd11adaacbb29816557d0498e3c "$xml_deb" \
    | sha256sum --check --strict

mkdir -- "$out"
out=$(realpath -- "$out")
mkdir -- "$out"/{debs,payload}
mkdir -- "$out"/payload/{fixtures,host-libs,runtime}
version='0.1.20261121~resolute-1'
for package in darling-core darling-system darling-cli; do
    name="${package}_${version}_arm64.deb"
    unzip -q "$archive" "$name" -d "$out/debs"
    dpkg-deb -x "$out/debs/$name" "$out/payload/runtime"
done
chmod u-s "$out/payload/runtime/usr/bin/darling"

dpkg-deb -x "$xml_deb" "$out/xml"
cp -L "$out/xml/usr/lib/aarch64-linux-gnu/libxml2.so.16" "$out/payload/host-libs/"

"${CLANG:-clang-18}" --target=arm64-apple-macos12 -nostdinc -O2 -c \
    "$here/boot-main.c" -o "$out/boot-main.o"
"${LD64_LLD:-ld64.lld-18}" -arch arm64 -platform_version macos 12.0 12.0 \
    -syslibroot "$out/payload/runtime/usr/libexec/darling" \
    -e _main -o "$out/payload/fixtures/boot-main" "$out/boot-main.o" -lSystem
"${CC_AARCH64:-aarch64-linux-gnu-gcc}" -O2 -Wall -Wextra -Werror \
    "$here/check-launcher-proc.c" -o "$out/payload/fixtures/check-launcher-proc"
cp -- "$here/run-arm64-boot.sh" "$out/payload/"
if [[ $# == 4 ]]; then
    sdk=$(realpath -- "$4")
    for fixture in mach-ipc-client mach-ipc-server; do
        "${CLANG:-clang-18}" --target=arm64-apple-macos12 -isysroot "$sdk" -O2 -Wall -Wextra -Werror \
            -c "$here/$fixture.c" -o "$out/$fixture.o"
        "${LD64_LLD:-ld64.lld-18}" -arch arm64 -platform_version macos 12.0 12.0 \
            -syslibroot "$out/payload/runtime/usr/libexec/darling" \
            -e _main -o "$out/payload/fixtures/$fixture" "$out/$fixture.o" -lSystem
    done
fi
tar -C "$out/payload" -czf "$out/darling-arm64-boot.tar.gz" .
sha256sum "$out/darling-arm64-boot.tar.gz"
