#!/usr/bin/env bash
set -euo pipefail

port=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
native=${OHOS_SDK_NATIVE:-${DEVECO_SDK_HOME:-/apps/harmony/sdk}/default/openharmony/native}
src=$(python3 "$port/upstream.py" "$@" prepare)
build="$(dirname "$src")/build/$(basename "$src")"
cmake -G Ninja -S "$src" -B "$build" \
    -DCMAKE_TOOLCHAIN_FILE="$native/build/cmake/ohos.toolchain.cmake" \
    -DHONGUO_HOST_INCLUDE="$port" \
    -DOHOS_ARCH=arm64-v8a -DOHOS_STL=c++_static -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --target ikernel --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-8}"
printf '%s\n' "$build/ikernel"
