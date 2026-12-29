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
    parser.add_argument("--cpus", type=int, default=4, choices=range(1, 17))
    parser.add_argument("--faults", action="store_true", help="log fatal Linux signals inside the disposable VM")
    parser.add_argument("--check-panel", action="store_true",
                        help="require a complete non-uniform frame on /mac/panel.sock")
    parser.add_argument("guest", nargs=argparse.REMAINDER, help="-- [ikernel options] /guest/path args...")
    args = parser.parse_args()
    guest = args.guest[1:] if args.guest[:1] == ["--"] else args.guest
    if bool(guest) != bool(args.disk):
        parser.error("--disk requires guest arguments, and vice versa")
    if args.check_panel and not any(guest[i:i+2] == ["--panel-socket", "/mac/panel.sock"]
                                    for i in range(len(guest) - 1)):
        parser.error("--check-panel requires --panel-socket /mac/panel.sock")
    with tempfile.TemporaryDirectory(prefix="honguo-vm-") as tmp:
        root = Path(tmp)
        subprocess.run(["aarch64-linux-gnu-gcc", "-Wall", "-Wextra", "-Werror",
                        "-O2", "-static", "-I", CPP, HERE / "vm_init.c", CPP / "fixtures/ikernel_root.c",
                        CPP / "fixtures/ikernel_guest.S", CPP / "host/ikernel_probe.c",
                        CPP / "host/ikernel_probe_entry.S", "-o", root / "init"], check=True)
        shutil.copy(args.ikernel, root / "ikernel")
        if args.check_panel:
            sdk = Path(os.environ.get("DEVECO_SDK_HOME", "/apps/harmony/sdk"))
            native = Path(os.environ.get("OHOS_SDK_NATIVE", sdk / "default/openharmony/native"))
            subprocess.run([native / "llvm/bin/clang++", "--target=aarch64-linux-ohos",
                            "--sysroot=" + str(native / "sysroot"), "-std=c++20", "-O2", "-static",
                            "-Wall", "-Wextra", "-Werror", "-fno-exceptions", "-fno-rtti",
                            "-I", CPP / "macos", "-I", HERE.parent, HERE / "vm_panel.cpp", "-o", root / "panel"], check=True)
        command = ["qemu-system-aarch64", "-machine", "virt", "-cpu", "max", "-smp", str(args.cpus),
                   "-m", str(args.memory), "-nodefaults", "-nographic", "-serial", "stdio", "-monitor",
                   "none", "-kernel", args.kernel, "-initrd", root / "boot.cpio",
                   "-append", "console=ttyAMA0 quiet panic=-1", "-no-reboot"]
        if args.faults:
            command[command.index("-append")+1] = "console=ttyAMA0 loglevel=7 print-fatal-signals=1 panic=-1"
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
