#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 2 ]]; then
    printf 'Usage: %s <hdc-target> <status|cli|memory|darling|darling-ipc|ikernel-host|ikernel-cli|ikernel-gpu|macos-echo|macos-shell|macos-metal|macos-install|macos-desktop|macos-limits|macos-stop> [--cold] [--trace] [--min-free-mib N] [--min-available-mib N] [--max-page-tables-mib N] [--max-page-table-growth-mib N]\n' "$0" >&2
    exit 2
fi
target=$1
command=$2
shift 2
cold=false
trace=''
limits=''
while (( $# )); do
    option=${1%%=*}
    value=''
    if [[ $1 == *=* ]]; then
        value=${1#*=}
        if [[ $option == --cold || $option == --trace ]]; then exit 2; fi
    elif [[ $option == *-mib && $# -ge 2 ]]; then
        shift
        value=$1
    fi
    shift
    case "$option" in
        --cold) cold=true ;;
        --trace) trace=' --pb honguoDarlingTrace true' ;;
        --min-free-mib|--min-available-mib|--max-page-tables-mib|--max-page-table-growth-mib)
            case "$option" in
                --min-free-mib) key=honguoMinFreeMiB ;;
                --min-available-mib) key=honguoMinAvailableMiB ;;
                --max-page-tables-mib) key=honguoMaxPageTablesMiB ;;
                --max-page-table-growth-mib) key=honguoMaxPageTableGrowthMiB ;;
            esac
            if [[ ! $value =~ ^(0|[1-9][0-9]{0,9})$ ]] || (( value > 2147483647 )); then
                printf '%s expects a nonnegative integer in MiB\n' "$option" >&2
                exit 2
            fi
            if [[ $limits == *" $key "* ]]; then
                printf 'Duplicate option %s\n' "$option" >&2
                exit 2
            fi
            limits+=" --ps $key $value" ;;
        *) printf 'Unknown option %s\n' "$option" >&2; exit 2 ;;
    esac
done
if [[ -n $limits && $command != macos-desktop && $command != macos-limits ]]; then
    printf '%s\n' 'Memory limits require macos-desktop or macos-limits' >&2
    exit 2
fi
if [[ $command == macos-limits && ( -z $limits || $cold == true ) ]]; then
    printf '%s\n' 'macos-limits requires a running desktop and at least one limit' >&2
    exit 2
fi
if [[ -n "$trace" && "$command" != darling && "$command" != darling-ipc ]]; then
    printf '%s\n' '--trace applies to darling and darling-ipc' >&2
    exit 2
fi

case "$command" in
    status|cli|memory|darling|darling-ipc|ikernel-host|ikernel-cli|ikernel-gpu|macos-echo|macos-shell|macos-metal|macos-install|macos-desktop|macos-limits|macos-stop) ;;
    *) printf 'Unknown command %s\n' "$command" >&2; exit 2 ;;
esac

hdc=${HDC:-${DEVECO_SDK_HOME:-/apps/harmony/sdk}/default/openharmony/toolchains/hdc}
bundle=app.hackeris.honguo
request="honguo-$(date +%s)-$$"

if "$cold"; then
    timeout 8 "$hdc" -t "$target" shell "aa force-stop $bundle" >/dev/null
fi

launch=$(timeout 8 "$hdc" -t "$target" shell \
    "aa start -a EntryAbility -b $bundle --ps honguoCommand $command --ps honguoRequestId $request$trace$limits")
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
