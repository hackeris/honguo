#!/usr/bin/env bash
set -euo pipefail
ulimit -c 0

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
native=${OHOS_SDK_NATIVE:-${DEVECO_SDK_HOME:-/apps/harmony/sdk}/default/openharmony/native}
src=$(python3 "$here/../upstream.py" "$@" resolve)
build="$(dirname "$src")/build/$(basename "$src")"
mkdir -p "$build"
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++20 -O2 -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti \
    -I"$here/.." -I"$src/kernel" "$here/rusage.cpp" "$src/kernel/darwin.cpp" \
    -static -Wl,--gc-sections -o "$build/check-rusage"
qemu-aarch64 "$build/check-rusage"
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++20 -O2 -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti \
    -I"$here/.." -I"$src/kernel" "$here/signal_frame.cpp" \
    -static -Wl,--gc-sections -o "$build/check-signal-frame"
qemu-aarch64 -cpu max "$build/check-signal-frame"
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++17 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -I"$here/.." "$here/terminal.cpp" "$here/../ohos/terminal.cpp" \
    -static -o "$build/check-terminal"
qemu-aarch64 -cpu max "$build/check-terminal"
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++17 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -I"$here/../../../entry/src/main/cpp/macos" "$here/downloads.cpp" \
    "$here/../../../entry/src/main/cpp/macos/download_store.cpp" -static -o "$build/check-downloads"
qemu-aarch64 -cpu max "$build/check-downloads"
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++20 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    -I"$src/kernel" "$here/shm.cpp" "$src/kernel/shm.cpp" "$src/kernel/counter.cpp" \
    "$src/kernel/log.cpp" -static -Wl,--gc-sections -o "$build/check-shm"
qemu-aarch64 -cpu max "$build/check-shm" --qemu-user
for test in aqua audio_stream cache cache_sync cache_text cache_image cache_pager cache_profile code_pages disk_wire gpu_control link_socket mach_queue mach_wait panel panel_peer panel_scan pressure resolve4 runtime_fd socket_flags stack_target thread_exit; do
    "$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
        -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
        -I"$here/.." -I"$here/../../../entry/src/main/cpp/macos" -I"$src/kernel" \
        "$here/$test.cpp" -static -o "$build/check-$test"
    args=()
    if [[ $test == socket_flags ]]; then args+=(--allow-missing-cookie); fi
    qemu-aarch64 -cpu max "$build/check-$test" "${args[@]}"
done
# Some qemu-user versions reject getsockopt(SO_COOKIE). Also exercise
# fork + SCM_RIGHTS with real socket cookies on the Linux build host.
"${HOST_CXX:-c++}" -std=c++20 -O2 -Wall -Wextra -Werror -I"$here/.." \
    "$here/socket_flags.cpp" -o "$build/check-socket_flags-host"
"$build/check-socket_flags-host"
wrap=()
for symbol in lstat fstat fstatat readlink readlinkat symlink; do
    wrap+=("-Wl,--wrap=$symbol")
done
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=c++17 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$here/.." -I"$src/kernel" \
    "$src/kernel/darwin.cpp" "$here/links.cpp" "$here/../ohos/links.cpp" "${wrap[@]}" -static -o "$build/check-links"
qemu-aarch64 -cpu max "$build/check-links"
# The upstream fileport test exercises both its default transport and
# the explicit SCM_RIGHTS relay, including low RLIMIT_NOFILE and fork.
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=gnu++20 -O2 -fno-exceptions -fno-rtti -pthread -ffunction-sections -fdata-sections \
    -Wl,--gc-sections -I"$here/.." -I"$src/kernel" -static "$src/tests/host/fileporttest.cpp" \
    "$src"/kernel/{fileport,ipc,shm,counter,log}.cpp "$here/../ohos/terminal.cpp" -o "$build/check-fileport"
qemu-aarch64 -cpu max "$build/check-fileport"
# Real SCM_RIGHTS with a mock peer. Tests descriptor lifetime and the
# OHOS branch of the client, without any Vulkan or device assumptions.
"$native/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="$native/sysroot" \
    -std=gnu++20 -O2 -fno-exceptions -fno-rtti -pthread -ffunction-sections -fdata-sections \
    -Wl,--gc-sections -I"$here/.." -I"$src/kernel" -static "$src/tests/host/gpulocktest.cpp" \
    "$src/kernel/gpu.cpp" -o "$build/check-gpu-lock"
qemu-aarch64 -cpu max "$build/check-gpu-lock"
python3 "$src/tests/host/test_link_numbers.py"
