#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 ]]; then
    printf 'Usage: %s <ARM64 Linux CMake toolchain file> <new-output-directory>\n' "$0" >&2
    exit 2
fi

port_dir=$(cd -- "$(dirname -- "$0")" && pwd -P)
toolchain=$(realpath -- "$1")
mkdir -- "$2"
work=$(realpath -- "$2")
darling_revision=816cea6490d93886e2d4eb54b8c026c48e58bab5
server_revision=7b5ea10ddb86e32d1f03fad23b4ab81976349e8d

checkout() {
    local repo=$1 revision=$2 directory=$3
    git init --quiet "$directory"
    git -C "$directory" remote add origin "https://github.com/darlinghq/$repo.git"
    git -C "$directory" fetch --depth 1 origin "$revision"
    GIT_LFS_SKIP_SMUDGE=1 git -C "$directory" checkout --detach "$revision"
}

checkout darling "$darling_revision" "$work/darling"
checkout darlingserver "$server_revision" "$work/darlingserver"
GIT_LFS_SKIP_SMUDGE=1 git -C "$work/darling" submodule update --init --depth 1 -- \
    src/external/bootstrap_cmds src/external/libpthread src/external/xnu
git -C "$work/darling" apply "$port_dir/mldr-bootstrap-inline.patch"
git -C "$work/darling" apply "$port_dir/mldr-main-stack.patch"
git -C "$work/darling" apply "$port_dir/mldr-s2c-memory.patch"
git -C "$work/darling" apply "$port_dir/launcher-shellspawn-socket.patch"
git -C "$work/darlingserver" apply "$port_dir/darlingserver-bootstrap-inline.patch"
git -C "$work/darlingserver" apply "$port_dir/darlingserver-s2c-memory.patch"
git -C "$work/darlingserver" apply "$port_dir/darlingserver-microthread-migration.patch"

mkdir -- "$work/cmake" "$work/bin"
cp -- "$port_dir/arm64-bootstrap/CMakeLists.txt" "$work/cmake/"
ln -s -- "$work/darling/tests" "$work/cmake/tests"
cmake -S "$work/cmake" -B "$work/build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
    -DDARLING_SOURCE="$work/darling" -DDSERVER_SOURCE="$work/darlingserver" \
    -DGIT_COMMIT_HASH="${darling_revision:0:12}"
cmake --build "$work/build" --target mldr darlingserver darling
install -m 0755 "$work/build/src/startup/mldr/mldr" "$work/bin/mldr"
install -m 0755 "$work/build/src/external/darlingserver/darlingserver" "$work/bin/darlingserver"
install -m 0755 "$work/build/src/startup/darling" "$work/bin/darling"
sha256sum "$work/bin/mldr" "$work/bin/darlingserver" "$work/bin/darling"
