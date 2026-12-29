#!/usr/bin/env python3
"""Exercise ikernel without a device. An optional ext4 disk is always used in snapshot mode."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from threading import Timer

HERE = Path(__file__).resolve().parent
CPP = HERE.parents[2] / "entry/src/main/cpp"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", required=True, type=Path, help="Linux arm64 Image with virtio PCI")
    parser.add_argument("--ikernel", required=True, type=Path)
    parser.add_argument("--disk", type=Path, help="ext4 with fwprep system at /root")
    parser.add_argument("--module", type=Path, help="virtio_blk.ko matching the Linux kernel")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--memory", type=int, default=4096)
    parser.add_argument("guest", nargs=argparse.REMAINDER, help="-- [ikernel options] /guest/path args...")
    args = parser.parse_args()
    guest = args.guest[1:] if args.guest[:1] == ["--"] else args.guest
    if bool(guest) != bool(args.disk):
        parser.error("--disk requires guest arguments, and vice versa")
    with tempfile.TemporaryDirectory(prefix="honguo-vm-") as tmp:
        root = Path(tmp)
        subprocess.run(["aarch64-linux-gnu-gcc", "-Wall", "-Wextra", "-Werror",
                        "-O2", "-static", "-I", CPP, HERE / "vm_init.c", CPP / "fixtures/ikernel_root.c",
                        CPP / "fixtures/ikernel_guest.S", CPP / "host/ikernel_probe.c",
                        CPP / "host/ikernel_probe_entry.S", "-o", root / "init"], check=True)
        shutil.copy(args.ikernel, root / "ikernel")
        command = ["qemu-system-aarch64", "-machine", "virt", "-cpu", "max", "-smp", "4",
                   "-m", str(args.memory), "-nodefaults", "-nographic", "-serial", "stdio", "-monitor",
                   "none", "-kernel", args.kernel, "-initrd", root / "boot.cpio",
                   "-append", "console=ttyAMA0 quiet panic=-1", "-no-reboot"]
        if args.disk:
            if args.module:
                shutil.copy(args.module, root / "virtio_blk.ko")
            encoded = b"".join(os.fsencode(arg) + b"\0" for arg in guest)
            if len(encoded) > 4096 or len(guest) > 72:
                parser.error("guest argument list too large")
            (root / "guest-args").write_bytes(encoded)
            disk = str(args.disk.resolve()).replace(",", ",,")
            command += ["-drive", f"if=none,id=mac,file={disk},format=raw,snapshot=on",
                        "-device", "virtio-blk-pci,drive=mac"]
        files = "".join(file.name + "\n" for file in root.iterdir())
        with (root / "boot.cpio").open("wb") as out:
            subprocess.run(["cpio", "-o", "-H", "newc", "--quiet", "--owner", "0:0"],
                           cwd=root, input=files.encode(), stdout=out, check=True)
        with subprocess.Popen(command, stdout=subprocess.PIPE) as vm:
            timer = Timer(args.timeout, vm.kill)
            timer.start()
            passed = False
            try:
                for line in vm.stdout:
                    sys.stdout.buffer.write(line)
                    sys.stdout.buffer.flush()
                    if line.startswith(b"HONGUO_VM="):
                        passed = line.strip() == b"HONGUO_VM=PASS"
                code = vm.wait()
            finally:
                timer.cancel()
                if vm.poll() is None:
                    vm.kill()
            if code or not passed:
                raise SystemExit(f"VM failed (QEMU status {code})")


if __name__ == "__main__":
    main()
