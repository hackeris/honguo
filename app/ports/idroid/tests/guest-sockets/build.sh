#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
llvm="${OHOS_SDK_NATIVE:-${DEVECO_SDK_HOME:-/apps/harmony/sdk}/default/openharmony/native}/llvm/bin"
out="$here/../../../../.generated/idroid/build/guest-sockets"
mkdir -p "$out"
cat >"$out/libSystem.tbd" <<'EOF'
--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos ]
install-name: '/usr/lib/libSystem.B.dylib'
exports:
  - targets: [ arm64-macos ]
    symbols: [ dyld_stub_binder, ___stack_chk_fail, ___stack_chk_guard, _socket, _socketpair, _close,
               _bind, _listen, _accept, _mkdtemp, _snprintf, _unlink, _rmdir,
               _connect, _dup, _dup2, _fcntl, _getsockopt, _setsockopt, _shutdown, _signal, _send,
               _write, _writev, _sendmsg, ___error, _printf, _fork, _waitpid, __exit ]
...
EOF
"$llvm/clang" --target=arm64-apple-macos14 -Os -Wall -Wextra -Werror -ffreestanding \
    -fstack-protector-strong -c "$here/flags.c" -o "$out/flags.o"
"$llvm/ld64.lld" -arch arm64 -platform_version macos 14.0 14.0 -adhoc_codesign \
    -o "$out/flags" "$out/flags.o" "$out/libSystem.tbd"
