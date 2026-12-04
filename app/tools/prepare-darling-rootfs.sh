#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 3 && $# != 5 ]]; then
    echo "Usage: $0 <ARM64 Debian rootfs directory> <Darling CI payload directory> <new-output-directory> [<ELF bin directory> <Darling Mach-O build directory>]" >&2
    exit 2
fi

debian=$(realpath -- "$1")
payload=$(realpath -- "$2")
if [[ $# == 5 ]]; then
    elf=$(realpath -- "$4")
    mach_build=$(realpath -- "$5")
    dyld=$mach_build/src/external/dyld/dyld
    kernel=$mach_build/src/external/xnu/darling/src/libsystem_kernel/libsystem_kernel.dylib
    for binary in "$elf/darling" "$elf/darlingserver" "$elf/mldr" "$dyld" "$kernel"; do
        if [[ ! -f $binary || ! -r $binary || ! -s $binary ]]; then
            printf 'Missing or empty runtime binary: %s\n' "$binary" >&2
            exit 1
        fi
    done
fi

mkdir -- "$3"
output=$(realpath -- "$3")
root=$output/rootfs
mkdir -p "$root"/{dev,etc,home/user,opt/honguo,proc,run,sys,tmp,usr/bin,usr/lib/aarch64-linux-gnu}
chmod 1777 "$root/tmp"

for program in bash cat dirname env find getconf grep id mkdir pwd sha256sum timeout uname; do
    cp -L -- "$debian/usr/bin/$program" "$root/usr/bin/$program"
done
cp -L -- "$debian/etc/os-release" "$root/etc/os-release"
printf '%s\n' 'root:x:0:0:root:/root:/bin/sh' 'user:x:1000:1000:Honguo:/home/user:/bin/sh' \
    > "$root/etc/passwd"
printf '%s\n' 'root:x:0:' 'user:x:1000:' > "$root/etc/group"
printf 'passwd: files\ngroup: files\nhosts: files dns\n' > "$root/etc/nsswitch.conf"

ln -s usr/bin "$root/bin"
ln -s usr/lib "$root/lib"
ln -s bash "$root/usr/bin/sh"
ln -s aarch64-linux-gnu/ld-linux-aarch64.so.1 "$root/usr/lib/ld-linux-aarch64.so.1"
libs=$root/usr/lib/aarch64-linux-gnu
for library in ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libgcc_s.so.1 libstdc++.so.6 libcrypto.so.3 \
    libz.so.1 libselinux.so.1 libpcre2-8.so.0 libtinfo.so.6 libzstd.so.1; do
    cp -L -- "$debian/usr/lib/aarch64-linux-gnu/$library" "$libs/$library"
done
cp -L -- "$payload/host-libs/libxml2.so.16" "$libs/libxml2.so.16"

cp -a -- "$payload/runtime" "$payload/fixtures" "$payload/run-arm64-boot.sh" "$root/opt/honguo/"
mkdir "$root/opt/honguo/host-libs"
if [[ $# == 5 ]]; then
    bundle=$root/opt/honguo
    runtime=$bundle/runtime/usr
    guest=$runtime/libexec/darling
    install -m 0755 -- "$elf/darling" "$elf/darlingserver" "$runtime/bin/"
    install -m 0755 -- "$elf/mldr" "$guest/bin/mldr"
    install -m 0755 -- "$elf/mldr" "$guest/usr/libexec/darling/mldr"
    install -m 0755 -- "$dyld" "$guest/usr/lib/dyld"
    install -m 0755 -- "$kernel" "$guest/usr/lib/system/libsystem_kernel.dylib"
    install -m 0755 -- "$(dirname -- "$0")/../ports/darling/run-arm64-boot.sh" "$bundle/run-arm64-boot.sh"
fi
tar --format=ustar --hard-dereference --owner=0 --group=0 --numeric-owner --mode=u-s,g-s \
    -C "$root" -cf "$output/darling-rootfs-v1.tar" .
sha256sum "$output/darling-rootfs-v1.tar" "$root/opt/honguo/fixtures/boot-main"
