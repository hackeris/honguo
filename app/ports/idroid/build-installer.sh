#!/usr/bin/env bash
set -euo pipefail
if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <prepared iDroid source> <output.a|--test>" >&2
    exit 2
fi
port=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
native=${OHOS_SDK_NATIVE:-${DEVECO_SDK_HOME:-/apps/harmony/sdk}/default/openharmony/native}
if [[ "$2" == --test ]]; then
    out="$(dirname "$1")/build/test-fwprep.a"
else
    out=$(python3 -c 'import os,sys; print(os.path.abspath(sys.argv[1]))' "$2")
fi
mkdir -p "$(dirname "$out")"
work=$(mktemp -d "$(dirname "$out")/installer-XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

# Build in a disposable module. The upstream checkout remains verifiable.
cp -R "$1/tools/fwprep" "$work/module"
cp "$port/ohos/installer/adapter.go" "$work/module/honguo.go"
cp "$port/ohos/installer/disk.go" "$work/module/honguo_disk.go"
cp "$port/ohos/installer/macapps.go" "$work/module/honguo_macapps.go"
cp "$port/ohos/installer/links.go" "$work/module/honguo_links.go"
cp "$port/ohos/installer/dock.go" "$work/module/honguo_dock.go"
cp "$port/ohos/installer/services.go" "$work/module/honguo_services.go"
cp "$port/ohos/installer/guest.go" "$work/module/honguo_guest.go"
if [[ -e "$port/../../.generated/idroid/guest.zip" ]]; then
    python3 "$port/guest.py" --extract "$work/module/honguo-guest"
    # The archive's plain arm64 helper passes raw function pointers to
    # arm64e CoreFoundation. Rebuild only this LaunchAgent from the matching
    # patched source. Leave all other upstream components byte-for-byte intact.
    input="$port/ohos/mac-input"
    llvm="$native/llvm/bin"
    for stub in "$input"/*.tbd.in; do
        cp "$stub" "$work/$(basename "$stub" .in)"
    done
    "$llvm/clang" --target=arm64-apple-macos14 -march=armv8.3-a -mbranch-protection=pac-ret+b-key \
        -Os -Wall -Werror -fstack-protector-strong -ffreestanding -DHONGUO_MAC_INPUT -I"$input" \
        -c "$1/guest/panel/mac-input.c" -o "$work/mac-input.o"
    "$llvm/ld64.lld" -arch arm64 -platform_version macos 14.0 14.0 -adhoc_codesign \
        -o "$work/module/honguo-guest/usr/libexec/idroid-mac-input" "$work/mac-input.o" "$work"/*.tbd
else
    mkdir "$work/module/honguo-guest"
    touch "$work/module/honguo-guest/.empty"
fi
python3 - "$port/macos.json" > "$work/module/honguo_baseline.go" <<'PY'
import json, sys
with open(sys.argv[1]) as f:
    baseline = json.load(f)
print("package main")
print("const honguoBaseline = " + json.dumps(json.dumps(baseline)))
PY
if [[ "$2" == --test ]]; then
    # Darwin's syscall.Stat_t names the same ctime field Ctimespec.
    if [[ "$(go env GOOS)" == darwin ]]; then
        perl -pi -e 's/\bst\.Ctim\./st.Ctimespec./g' "$work/module/honguo_macapps.go"
    fi
    cp "$port/tests/installer_test.go" "$work/module/honguo_test.go"
    cp "$port/tests/disk_test.go" "$work/module/honguo_disk_test.go"
    cp "$port/tests/appkit/image_test.go" "$work/module/honguo_appkit_test.go"
    cp "$port/tests/macapps_test.go" "$work/module/honguo_macapps_test.go"
    CGO_CFLAGS="-DHONGUO_HOST_TEST" sh "$work/module/with-apfs.sh" test ./...
    exit
fi
export CGO_ENABLED=1 GOOS=linux GOARCH=arm64
export CC="$native/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$native/sysroot"
python3 - "$(go env GOROOT)" "$port" "$work" > "$work/overlay.json" <<'PY'
import json, pathlib, sys
src = pathlib.Path(sys.argv[1], "src/runtime/tls_arm64.s")
dest = pathlib.Path(sys.argv[2], "ohos/installer/tls_arm64.s")
if not src.is_file() or "GLOBL runtime·tls_g+0(SB), TLSBSS" not in src.read_text():
    raise SystemExit("Review Go arm64 TLS ABI before using this toolchain")
# Like Android, the HarmonyOS loader calls .init_array without argc/argv.
# Use Go's own library startup for this ABI. Only rename the GOOS symbols
# in the temporary overlay. Never modify the developer's Go installation.
entry = src.with_name("rt0_linux_arm64.s")
android = src.with_name("rt0_android_arm64.s").read_text()
if "_rt0_arm64_android_lib(SB)" not in android or "_rt0_arm64_android_argv" not in android:
    raise SystemExit("Review Go library entry before using this toolchain")
startup = pathlib.Path(sys.argv[3], entry.name)
startup.write_text(android.replace("_rt0_arm64_android", "_rt0_arm64_linux"))
print(json.dumps({"Replace": {str(src): str(dest), str(entry): str(startup)}}))
PY
sh "$work/module/with-apfs.sh" build -overlay="$work/overlay.json" -trimpath -buildmode=c-archive -ldflags="-s -w" -o "$work/fwprep.a" .
mv "$work/fwprep.a" "$out"
