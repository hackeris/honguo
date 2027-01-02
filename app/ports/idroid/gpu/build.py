#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the GPU runtime from iDroid's two pinned GPU trees and Honguo's patches."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import upstream

STORE = upstream.DEFAULT_STORE / "gpu"
TARGET = "aarch64-unknown-linux-ohos"
LIB = "libreims_vgpu.so"
REPOS = ("reims-vgpu", "metal2vulkan")
SPIRV = HERE / "spirv.rs"


def inputs():
    trees = json.loads((HERE / "trees.json").read_text())
    if set(trees) != set(REPOS):
        raise ValueError("expected reims-vgpu and metal2vulkan")
    digest = hashlib.sha256()
    patches = {}
    for path in (Path(__file__), SPIRV, HERE / "trees.json", HERE.parent / "upstream.lock"):
        digest.update(path.read_bytes())
    for name in REPOS:
        for side in ("idroid", "honguo"):
            if not upstream.COMMIT.fullmatch(trees[name][side]):
                raise ValueError(f"invalid {name} {side} tree")
        folder = HERE / "patches" / name
        series = (folder / "series").read_text().splitlines() if folder.exists() else []
        if (len(set(series)) != len(series) or set(series) != {p.name for p in folder.glob("*.patch")}
                or any(not upstream.PATCH_NAME.fullmatch(n) for n in series)):
            raise ValueError(f"invalid GPU patch series for {name}")
        digest.update(name.encode())
        patches[name] = [folder / n for n in series]
        for patch in patches[name]:
            if not patch.is_file() or patch.is_symlink():
                raise ValueError(f"invalid GPU patch {patch}")
            digest.update(patch.name.encode() + b"\0" + hashlib.sha256(patch.read_bytes()).digest())
    return trees, patches, digest.hexdigest()


def check(stage, trees):
    for name in REPOS:
        path = stage / name
        if (upstream.oid(path, "rev-parse", "HEAD^{tree}") != trees[name]["idroid"] or
                upstream.oid(path, "write-tree") != trees[name]["honguo"] or
                upstream.git(path, "diff", "--name-only") or upstream.git(path, "ls-files", "-o", "--exclude-standard")):
            raise ValueError(f"GPU source mismatch in {path}")


def prepare(sources, stage, trees, patches):
    if not stage.exists():
        if not all((sources / r / ".git").exists() for r in REPOS):
            src = subprocess.check_output([sys.executable, HERE.parent / "upstream.py", "resolve"], text=True)
            subprocess.run(["bash", Path(src.strip()) / "scripts/gpu-sources.sh", *REPOS],
                           env={**os.environ, "IDROID_GPU_SRC": str(sources)}, check=True)
        with tempfile.TemporaryDirectory(dir=STORE, prefix="gpu-") as temp:
            temp = Path(temp) / "tree"
            temp.mkdir()
            for name in REPOS:
                repo = sources / name
                if upstream.oid(repo, "rev-parse", "HEAD^{tree}") != trees[name]["idroid"]:
                    raise ValueError(f"refresh {name} with the pinned iDroid gpu-sources.sh")
                upstream.checkout(repo, temp / name, upstream.oid(repo, "rev-parse", "HEAD"))
                upstream.apply(temp / name, patches[name])
            check(temp, trees)
            temp.rename(stage)
    check(stage, trees)


def build(stage, native, key):
    tools = native / "llvm/bin"
    clang = TARGET + "-clang"
    env = {
        **os.environ, "PATH": str(tools) + os.pathsep + os.environ["PATH"],
        "CARGO_TARGET_DIR": str(STORE / "target"),
        "HONGUO_SPIRV": str(SPIRV),
        "CARGO_BUILD_JOBS": os.environ.get("CARGO_BUILD_JOBS", "6"),
        "CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_LINKER": clang,
        "CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_RUSTFLAGS": "--cfg aes_armv8",
        "CC_" + TARGET.replace("-", "_"): clang,
        "CXX_" + TARGET.replace("-", "_"): clang + "++",
        "AR_" + TARGET.replace("-", "_"): "llvm-ar",
    }
    # No Android window, desktop SDL, alternate ICD or separate compiler process.
    subprocess.run(["cargo", "+stable", "rustc", "--locked", "--manifest-path",
                    stage / "reims-vgpu/Cargo.toml", "--release", "--target", TARGET,
                    "-p", "reims-vgpu-c", "--lib", "--crate-type", "cdylib", "--no-default-features",
                    "--", "-C", f"link-arg=-Wl,-soname,{LIB}", "-C", "link-arg=-lnative_buffer", "-C", "link-arg=-lnative_window"], cwd=HERE, env=env, check=True)
    src = STORE / "target" / TARGET / "release/libreims_vgpu_c.so"
    with tempfile.TemporaryDirectory(dir=STORE, prefix="publish-") as temp:
        tmp = Path(temp) / LIB
        subprocess.run([tools / "llvm-strip", "--strip-unneeded", "-o", tmp, src], check=True)
        dynamic = subprocess.check_output([tools / "llvm-readelf", "-d", tmp], text=True)
        if f"Library soname: [{LIB}]" not in dynamic or any(s in dynamic for s in ("libSDL", "libandroid.so")):
            raise ValueError("unexpected GPU library dependencies")
        trees, _, after = inputs()
        if after != key:
            raise ValueError("GPU inputs changed while building")
        check(stage, trees)
        record = {"key": key, "library": hashlib.sha256(tmp.read_bytes()).hexdigest()}
        stamp = Path(temp) / "active"
        stamp.write_text(json.dumps(record) + "\n")
        tmp.replace(stage / LIB)
        stamp.replace(STORE / "active")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("build", "prepare", "resolve"), nargs="?", default="build")
    parser.add_argument("--sources", type=Path, default=STORE / "src")
    args = parser.parse_args()
    trees, patches, key = inputs()
    stage = STORE / key
    if args.action == "resolve":
        record = json.loads((STORE / "active").read_text())
        if (record["key"] != key or hashlib.sha256((stage / LIB).read_bytes()).hexdigest() != record["library"]):
            raise ValueError("run gpu/build.py to update the GPU library")
        check(stage, trees)
    else:
        STORE.mkdir(parents=True, exist_ok=True)
        prepare(args.sources.resolve(), stage, trees, patches)
        if args.action == "build":
            sdk = Path(os.environ.get("DEVECO_SDK_HOME", "/apps/harmony/sdk"))
            build(stage, Path(os.environ.get("OHOS_SDK_NATIVE", sdk / "default/openharmony/native")), key)
    print(stage)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(f"gpu: {error}")
