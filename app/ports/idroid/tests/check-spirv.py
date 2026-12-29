#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare native Int64 and lowered SPIR-V on host Vulkan with buffer device addresses."""

import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def run(*args, **kwargs):
    subprocess.run(args, cwd=HERE, check=True, **kwargs)


def main(directory):
    rust = ["rustc", "+stable", "--edition=2021", "-Dwarnings"]
    run(*rust, "--test", "spirv.rs", "-o", directory / "unit")
    run(directory / "unit")
    lower = directory / "lower"
    run(*rust, "spirv.rs", "-o", lower)
    compare = directory / "compare"
    cxx = os.environ.get("CXX", "c++")
    sdk = Path(os.environ.get("DEVECO_SDK_HOME", "/apps/harmony/sdk"))
    native = Path(os.environ.get("OHOS_SDK_NATIVE", sdk / "default/openharmony/native"))
    run(cxx, "-std=c++17", "-Wall", "-Wextra", "-Wno-missing-field-initializers",
        "-idirafter", native / "sysroot/usr/include", "address.cpp", "-l:libvulkan.so.1", "-o", compare)
    env = os.environ.copy()
    # Some cross-build machines also provide target Wayland libraries in /usr/local.
    multiarch = subprocess.check_output([cxx, "-dumpmachine"], text=True).strip()
    libdir = Path("/usr/lib") / multiarch
    if (libdir / "libvulkan.so.1").exists():
        env["LD_LIBRARY_PATH"] = str(libdir) + os.pathsep + env.get("LD_LIBRARY_PATH", "")
    icds = sorted(Path("/usr/share/vulkan/icd.d").glob("lvp*json"))
    if icds and "VK_ICD_FILENAMES" not in env:
        env.setdefault("VK_DRIVER_FILES", str(icds[0]))

    raw = directory / "raw.spv"
    optimized = directory / "optimized.spv"
    run("glslangValidator", "-V", "--target-env", "vulkan1.2", "address.comp", "-o", raw)
    run("spirv-opt", "--target-env=vulkan1.2", "-O", raw, "-o", optimized)
    for source in [raw, optimized]:
        destination = directory / "lowered.spv"
        with source.open("rb") as src, destination.open("wb") as dst:
            run(lower, stdin=src, stdout=dst)
        run("spirv-val", "--target-env", "vulkan1.2", destination)
        disassembly = subprocess.check_output(["spirv-dis", destination], text=True)
        if "OpCapability Int64" in disassembly or "OpTypeInt 64" in disassembly:
            raise RuntimeError("an Int64 instruction escaped lowering")
        again = subprocess.check_output([lower], input=destination.read_bytes())
        if again != destination.read_bytes():
            raise RuntimeError("modified a module without Int64")
        run(compare, source, destination, env=env)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="honguo-spirv-") as folder:
        main(Path(folder))
