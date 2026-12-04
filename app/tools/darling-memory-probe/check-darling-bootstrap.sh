#!/usr/bin/env bash
set -euo pipefail

probe_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
app_dir=$(cd -- "$probe_dir/../.." && pwd)
darling="$app_dir/../.temp/darling"
base=559cc9ce01192cc1b24d37ae3cd08118fb2ea621
server_revision=3604875f2d3fa46985e914650d23ce124f99ac27
work="$app_dir/.local/darling-memory-probe/bootstrap"
server="$work/darlingserver"
mldr="$work/darling"
generated="$work/generated"
mkdir -p "$server/"{scripts,src,include/darlingserver} "$mldr/src/startup/mldr/resources" "$generated"

for file in scripts/generate-rpc-wrappers.py src/call.cpp include/darlingserver/rpc-supplement.h; do
    curl -fsSL --max-time 20 "https://raw.githubusercontent.com/darlinghq/darlingserver/$server_revision/$file" \
        -o "$server/$file"
done
for file in src/startup/mldr/mldr.c src/startup/mldr/resources/dserver-rpc-defs.h src/startup/rtsig.c; do
    git -C "$darling" show "$base:$file" > "$mldr/$file"
done

generate() {
    local output=$1
    python3 "$server/scripts/generate-rpc-wrappers.py" "$output/darlingserver/rpc.h" \
        "$output/darlingserver/rpc.internal.h" "$output/rpc.c" '<darlingserver/rpc.h>'
}

generate "$work/unpatched"
git -C "$server" apply "$app_dir/ports/darling/darlingserver-vchroot-path-inline.patch"
git -C "$mldr" apply "$app_dir/ports/darling/mldr-vchroot-path-inline.patch"
generate "$generated"

python3 - "$work/unpatched/darlingserver/rpc.h" "$generated/darlingserver/rpc.h" <<'PY'
import re
import sys
from pathlib import Path

def numbers(path):
    return dict(re.findall(r'^\s*(dserver_callnum_\w+) = ([^,]+),$', Path(path).read_text(), re.M))

original, patched = map(numbers, sys.argv[1:])
assert patched.pop('dserver_callnum_vchroot_path_inline')
assert original == patched, 'existing RPC numbers changed'
PY

awk '/^void DarlingServer::Call::VchrootPathInline::processCall\(\) \{/ { reading=1 }
     reading { print }
     reading && /^};$/ { exit }' "$server/src/call.cpp" > "$generated/vchroot_handler.inc"
test -s "$generated/vchroot_handler.inc"
cc "$mldr/src/startup/rtsig.c" -o "$generated/rtsig"
"$generated/rtsig" "$generated/rtsig.h"
cc -D_GNU_SOURCE -isystem "$generated" -I"$server/include" \
    -include "$mldr/src/startup/mldr/resources/dserver-rpc-defs.h" \
    -c "$generated/rpc.c" -o "$generated/rpc.o"
c++ -std=c++17 -Wall -Wextra -Werror -isystem "$generated" -iquote "$generated" "$probe_dir/bootstrap_main.cpp" \
    "$generated/rpc.o" -o "$generated/bootstrap-test"
"$generated/bootstrap-test"
