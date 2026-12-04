#!/usr/bin/env bash
set -euo pipefail

app=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
reference=${1:-$app/../.temp/sandbox}
revision=62bf1aec2d58622ef53a5a16853484f864fe4465
patches=("$app/ports/sandbox/darling-proc-compat.patch" "$app/ports/sandbox/darling-socket-compat.patch"
    "$app/ports/sandbox/darling-macho-compat.patch" "$app/ports/sandbox/sandbox-s2c-memory.patch"
    "$app/ports/sandbox/sandbox-clock-nanosleep.patch")
output=$app/.local/darling-sandbox
mkdir -p "$output"
staging=$(mktemp -d "$output/prepare.XXXXXX")
trap 'rm -rf -- "$staging"' EXIT

git -C "$reference" archive "$revision" LICENSE entry/src/main/cpp \
    | tar -x -C "$staging"
(
    cd -- "$staging"
    GIT_CEILING_DIRECTORIES="$output" git apply --no-index \
        --include='entry/src/main/cpp/*' "${patches[@]}"
)

cpp=$staging/entry/src/main/cpp
python3 - "$cpp/CMakeLists.txt" <<'PY'
from pathlib import Path
import sys

file = Path(sys.argv[1])
source = file.read_text()
engine_end = 'target_link_libraries(sandbox_engine PUBLIC libhilog_ndk.z.so)'
if source.count(engine_end) != 1:
    raise SystemExit('Could not identify the pinned Sandbox engine target')
file.write_text(source[:source.index(engine_end) + len(engine_end)] + '\n')
PY
printf '%s\n' "$revision" > "$staging/revision"
sha256sum "${patches[@]}" > "$staging/patch.sha256"

mkdir -p "$output/engine"
cp -a "$staging/." "$output/engine/"
printf '%s\n' "$output/engine"
