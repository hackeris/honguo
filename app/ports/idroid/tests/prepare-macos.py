#!/usr/bin/env python3
"""Prepare an isolated VM regression disk source. The HAP installs an IPSW directly."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

PORT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PORT))
import upstream
BASELINE = json.loads((PORT / "macos.json").read_text())
CACHE_DIR = Path("System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld")


def validate(root):
    identity = dict(line.split("=", 1) for line in
                    (root / "System/Library/Caches/idroid/identity").read_text().splitlines() if "=" in line)
    for key, field in [("machine", "machine"), ("os_version", "version"), ("os_build", "build")]:
        if identity.get(key) != BASELINE[field]:
            raise ValueError(f"wrong firmware identity: {key}")
    for required in ["usr/lib/dyld", "bin/echo", "sbin/launchd", ".system-volume", "private/var/.data-volume"]:
        path = root / required
        if not path.resolve().is_relative_to(root) or not path.is_file():
            raise ValueError(f"missing guest file: {required}")
    with (root / CACHE_DIR / "dyld_shared_cache_arm64e").open("rb") as cache:
        header = cache.read(0x68)
    if not header.startswith(b"dyld_v1") or header[0x58:0x68].hex() != BASELINE["cacheUUID"]:
        raise ValueError("wrong arm64e shared cache")


def install(ipsw, dest):
    if dest.exists() or dest.is_symlink():
        raise ValueError(f"destination already exists: {dest}")
    if not ipsw.is_file() or ipsw.stat().st_size != BASELINE["size"]:
        raise ValueError(f"expected {BASELINE['ipsw']} ({BASELINE['size']} bytes)")
    src = upstream.resolve(PORT, upstream.DEFAULT_STORE)
    tool = src / "build/host/fwprep"
    if not tool.is_file():
        subprocess.run(["sh", src / "scripts/build-fwprep.sh", "host"], check=True)
    dest.parent.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(dest.parent).free < 35 * 1024**3:
        raise ValueError("insufficient disk space for the macOS system")
    with ipsw.open("rb") as image:
        print("Verifying IPSW", flush=True)
        if hashlib.file_digest(image, "sha256").hexdigest() != BASELINE["sha256"]:
            raise ValueError("IPSW digest mismatch")
        image.seek(0)
        # fwprep replaces its root. It only receives a new path in our private staging area.
        with tempfile.TemporaryDirectory(prefix=".honguo-", dir=dest.parent) as work:
            stage = Path(work) / "macos"
            stage.mkdir(mode=0o700)
            command = [tool, "install", "-local-ipsw", "-device", BASELINE["machine"], "-native-mac-cache",
                       "-firmware", Path(work) / "firmware", "-root", stage / "root",
                       "-ikernel", src.parent / "build" / src.name / "ikernel"]
            subprocess.run(command, stdin=image, check=True)
            validate(stage / "root")
            manifest = {**BASELINE, "format": 1, "upstream": upstream.inputs(PORT)[0],
                        "port": src.name, "cache": "native-arm64e"}
            (stage / "honguo.json").write_text(json.dumps(manifest, indent=2) + "\n")
            if dest.exists() or dest.is_symlink():
                raise ValueError(f"destination appeared during preparation: {dest}")
            stage.rename(dest)
    print(f"Prepared {dest}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ipsw", type=Path)
    parser.add_argument("destination", type=Path, help="new macos directory under private local storage")
    args = parser.parse_args()
    os.umask(0o022)
    install(args.ipsw, args.destination.absolute())


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"macOS: {error}")
