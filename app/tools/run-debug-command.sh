#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 2 || $# -gt 4 ]]; then
    printf 'Usage: %s <hdc-target> <status|cli|memory|darling|darling-ipc|ikernel-host|ikernel-cli|ikernel-gpu|macos-echo|macos-shell|macos-metal|macos-install|macos-desktop|macos-stop> [--cold] [--trace]\n' "$0" >&2
    exit 2
fi
target=$1
command=$2
shift 2
cold=false
trace=''
for option in "$@"; do
    case "$option" in
        --cold) cold=true ;;
        --trace) trace=' --pb honguoDarlingTrace true' ;;
        *) printf 'Unknown option %s\n' "$option" >&2; exit 2 ;;
    esac
done
if [[ -n "$trace" && "$command" != darling && "$command" != darling-ipc ]]; then
    printf '%s\n' '--trace applies to darling and darling-ipc' >&2
    exit 2
fi

case "$command" in
    status|cli|memory|darling|darling-ipc|ikernel-host|ikernel-cli|ikernel-gpu|macos-echo|macos-shell|macos-metal|macos-install|macos-desktop|macos-stop) ;;
    *) printf 'Unknown command %s\n' "$command" >&2; exit 2 ;;
esac

hdc=${HDC:-${DEVECO_SDK_HOME:-/apps/harmony/sdk}/default/openharmony/toolchains/hdc}
bundle=app.hackeris.honguo
request="honguo-$(date +%s)-$$"

if "$cold"; then
    timeout 8 "$hdc" -t "$target" shell "aa force-stop $bundle" >/dev/null
fi

launch=$(timeout 8 "$hdc" -t "$target" shell \
    "aa start -a EntryAbility -b $bundle --ps honguoCommand $command --ps honguoRequestId $request$trace")
if [[ "$launch" != *'start ability successfully'* ]]; then
    printf '%s\n' "$launch" >&2
    exit 1
fi

wait_seconds=20
interval=0.25
if [[ "$command" == darling || "$command" == darling-ipc ]]; then
    wait_seconds=150
elif [[ "$command" == ikernel-cli ]]; then
    wait_seconds=85
elif [[ "$command" == macos-echo || "$command" == macos-shell || "$command" == macos-metal ]]; then
    wait_seconds=270
    interval=1
elif [[ "$command" == macos-install ]]; then
    wait_seconds=5400
    interval=3
elif [[ "$command" == macos-desktop ]]; then
    wait_seconds=630
    interval=2
fi
deadline=$((SECONDS + wait_seconds))
while ((SECONDS < deadline)); do
    logs=$(timeout 5 "$hdc" -t "$target" shell "hilog -x -T HonguoDebug")
    request_log=$(awk -v id="id=$request " 'index($0, id) { print }' <<< "$logs")
    result=$(awk '/ phase=result / { result = $0 } END { print result }' <<< "$request_log")
    if [[ -n "$result" ]]; then
        printf '%s\n' "$request_log"
        if "$cold" && [[ "$result" != *' launch=cold '* ]]; then
            printf 'Expected a cold launch for %s\n' "$request" >&2
            exit 1
        fi
        [[ "$result" == *' phase=result status=0 '* ]]
        exit
    fi
    sleep "$interval"
done

printf 'Timed out waiting for HonguoDebug request %s\n' "$request" >&2
exit 1
