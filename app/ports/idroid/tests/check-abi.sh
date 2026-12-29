#!/usr/bin/env bash
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
native=${OHOS_SDK_NATIVE:-${DEVECO_SDK_HOME:-/apps/harmony/sdk}/default/openharmony/native}
src=$(python3 "$here/../upstream.py" "$@" resolve)
build="$(dirname "$src")/build/$(basename "$src")"
mkdir -p "$build"
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++20 -O2 -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti \
    -I"$src/kernel" "$here/rusage.cpp" "$src/kernel/darwin.cpp" \
    -static -Wl,--gc-sections -o "$build/check-rusage"
qemu-aarch64 "$build/check-rusage"
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -I"$here/.." "$here/cache.cpp" -static -o "$build/check-cache"
qemu-aarch64 -cpu max "$build/check-cache"
python3 "$src/tests/host/test_link_numbers.py"
