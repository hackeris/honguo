#!/usr/bin/env bash
set -euo pipefail

app_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sandbox="$app_dir/../.temp/sandbox"
revision=62bf1aec2d58622ef53a5a16853484f864fe4465
source_dir=entry/src/main/cpp/sandbox
output="$app_dir/.local/darling-memory-probe/sandbox"
mkdir -p "$output"

for file in guest_memory.c guest_memory.h host_syscall.h; do
    git -C "$sandbox" show "$revision:$source_dir/$file" > "$output/$file.part"
    mv -- "$output/$file.part" "$output/$file"
done
git -C "$sandbox" show "$revision:LICENSE" > "$output/LICENSE"
printf '%s\n' "$revision" > "$output/revision"
printf 'Prepared Sandbox %s memory primitives in %s\n' "$revision" "$output"
