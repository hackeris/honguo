#!/bin/sh
set -eu

bundle=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
mode=${2:-boot}
case "$#:$mode" in
    1:boot|2:ipc) ;;
    *) echo "Usage: $0 <new-results-directory> [ipc]" >&2; exit 2 ;;
esac
mkdir -- "$1"
results=$(CDPATH='' cd -- "$1" && pwd -P)

runtime=$bundle/runtime/usr
darwin=$runtime/libexec/darling
loader=$darwin/bin/mldr
launcher=$runtime/bin/darling
fixture=$bundle/fixtures/boot-main
export LD_LIBRARY_PATH="$bundle/host-libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export DARLING_NONROOT=1
export DPREFIX="$results/prefix"
unset __mldr_sockpath

run() {
    label=$1
    shift
    rc=0
    timeout -k 5s 45s "$@" >"$results/$label.stdout" 2>"$results/$label.stderr" || rc=$?
    printf '%s\n' "$rc" >"$results/$label.exit"
    printf '%s=%s\n' "$label" "$rc"
}

{
    uname -m
    id
    getconf GNU_LIBC_VERSION
    sha256sum "$launcher" "$runtime/bin/darlingserver" "$loader" \
        "$darwin/usr/lib/dyld" "$darwin/usr/lib/libSystem.B.dylib" "$fixture"
    if [ "$mode" = ipc ]; then
        sha256sum "$bundle/fixtures/mach-ipc-client" "$bundle/fixtures/mach-ipc-server"
    fi
} >"$results/environment.log" 2>&1

run mldr-missing-socket "$loader" "$fixture"
run mldr-missing-image env "__mldr_sockpath=$results/unused.sock" "$loader" "$results/missing.macho"
run launcher-proc "$bundle/fixtures/check-launcher-proc" "$runtime/bin/darlingserver"
if [ "$mode" = ipc ]; then
    run ipc "$launcher" exec "$bundle/fixtures/mach-ipc-client" \
        "/Volumes/SystemRoot$bundle/fixtures/mach-ipc-server" "/Volumes/SystemRoot$results/ipc-server.stderr"
    cat "$results/ipc.stdout"
else
    run launch "$launcher" exec "$fixture" honguo 'two words'
fi
run shutdown "$launcher" shutdown

# This run owns a fresh prefix. Darwin services are already stopped before
# removing the two files left by the launcher's shutdown path.
if [ "$(cat "$results/shutdown.exit")" = 0 ] && [ -f "$DPREFIX/.init.pid" ]; then
    server_pid=$(cat "$DPREFIX/.init.pid")
    case "$server_pid" in
        ''|0|1|*[!0-9]*) ;;
        *)
            if ! kill -0 "$server_pid" 2>/dev/null && [ ! -d "/proc/$server_pid" ]; then
                find "$DPREFIX" -mindepth 1 -maxdepth 1 \
                    \( -type f -name .init.pid -o -type s -name .darlingserver.sock \) -delete
            fi
            ;;
    esac
fi

if [ -d "$DPREFIX" ]; then
    find "$DPREFIX" -maxdepth 1 \( -type s -o -name '.*.pid' \) -print >"$results/prefix-residuals.log"
else
    : >"$results/prefix-residuals.log"
fi

if [ "$mode" = ipc ]; then
    if [ "$(cat "$results/ipc.exit")" = 0 ] &&
        grep -qx 'mach-ipc-roundtrip=pass' "$results/ipc.stdout" &&
        [ "$(cat "$results/shutdown.exit")" = 0 ] &&
        [ ! -s "$results/prefix-residuals.log" ]; then
        echo 'darling-arm64-ipc=pass'
        exit 0
    fi
    echo 'darling-arm64-ipc=fail'
    exit 1
fi

if [ "$(cat "$results/launch.exit")" = 23 ] &&
    grep -qx 'honguo-darling-main argc=3' "$results/launch.stdout" &&
    grep -qx 'arg1=<honguo>' "$results/launch.stdout" &&
    grep -qx 'arg2=<two words>' "$results/launch.stdout" &&
    [ "$(cat "$results/shutdown.exit")" = 0 ] &&
    [ ! -s "$results/prefix-residuals.log" ]; then
    echo 'darling-arm64-boot=pass'
    exit 0
fi
echo 'darling-arm64-boot=fail'
exit 1
