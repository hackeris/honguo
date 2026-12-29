#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the pinned iDroid guest artifact and package only macOS components."""

import argparse
import hashlib
import io
import json
from pathlib import Path
import sys
import tarfile
import tempfile
import zipfile

PORT = Path(__file__).resolve().parent
ARCHIVE = PORT.parents[1] / ".generated/idroid/guest.zip"

# See scripts/build-apk.sh and app/src/dev/idroid/panel/{Gpu,GuestFiles}.java.
FILES = {
    "guest-dns/idroid-dns-mac": "usr/libexec/idroid-dns",
    "guest-installer/idroid-mac-input": "usr/libexec/idroid-mac-input",
    "guest-location/idroid-location-mac": "usr/libexec/idroid-location",
}
for src, dst, bundle, binary in (
        ("guest-audio-mac", "Library/Audio/Plug-Ins/HAL", "iDroidAudio.driver", "iDroidAudio"),
        ("gpu/bundle-mac", "System/Library/Extensions", "reims-graphics.bundle", "reims-graphics")):
    parts = ["Info.plist", "MacOS/" + binary, "_CodeSignature/CodeResources"]
    if binary == "reims-graphics":
        parts.append("Resources/wire-version-3")
    for part in parts:
        FILES[f"{src}/{bundle}/Contents/{part}"] = f"{dst}/{bundle}/Contents/{part}"


def components(data):
    selected = {}
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        if archive.namelist() != ["ios.tar"] or archive.getinfo("ios.tar").file_size > 96 << 20:
            raise ValueError("expected the iDroid ios artifact")
        payload = archive.read("ios.tar")
    with tarfile.open(fileobj=io.BytesIO(payload), mode="r:") as archive:
        for item in archive:
            target = FILES.get(item.name)
            if not target:
                continue
            if target in selected or not item.isfile() or item.size < 0 or item.size > 32 << 20:
                raise ValueError(f"invalid guest entry {item.name}")
            if not item.size and not target.endswith("/wire-version-3"):
                raise ValueError(f"empty guest entry {item.name}")
            with archive.extractfile(item) as src:
                selected[target] = src.read()
    if set(selected) != set(FILES.values()):
        raise ValueError("incomplete macOS guest archive")
    return selected


def verify(source):
    lock = json.loads((PORT / "guest.lock").read_text())
    if (PORT / "upstream.lock").read_text().strip() != lock["commit"]:
        raise ValueError("update guest.lock with upstream.lock")
    if source.stat().st_size > 96 << 20:
        raise ValueError("oversized guest artifact")
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != lock["sha256"]:
        raise ValueError("guest archive does not match guest.lock")
    return data, components(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--archive", type=Path, help="stage a verified guest.zip for HAP builds")
    group.add_argument("--extract", type=Path, help="new embedding directory in a disposable fwprep module")
    args = parser.parse_args()
    data, items = verify(args.archive or ARCHIVE)
    if args.archive:
        ARCHIVE.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ARCHIVE.parent) as temp:
            pending = Path(temp) / ARCHIVE.name
            pending.write_bytes(data)
            pending.replace(ARCHIVE)
    else:
        args.extract.mkdir()
        for name, content in items.items():
            path = args.extract / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
    print(f"verified {len(items)} macOS guest files ({sum(map(len, items.values()))} bytes)")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, tarfile.TarError, zipfile.BadZipFile) as error:
        sys.exit(f"guest: {error}")
