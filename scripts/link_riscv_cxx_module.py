#!/usr/bin/env python3
"""Link an RV32 native component with its private PIC C++ runtime."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import tomllib

from build_native_component import riscv_target_flags, support_module
from build_riscv_module_runtime import runtime_directory
from pack_native_sdk import pack_elf


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def build(root, compiler, artifact, manifest, target, objects, math_only=False):
    arch = riscv_target_flags(target)
    if not arch:
        raise ValueError(f"expected an ESP32 RISC-V target: {target}")
    package = tomllib.loads(manifest.read_text())
    expected = "solar_os_native_" + ("" if package["type"] == "app" else package["type"] + "_") + "host_v1"
    allowed = {expected, "memcpy", "memmove", "memcmp", "memset", "strlen", "setjmp", "longjmp"}
    verify = support_module("riscv_cxx_verify", root / "scripts/native_module/verify.py")
    gcc = compiler.with_name("riscv32-esp-elf-gcc")
    runtime = runtime_directory(gcc, cxx=not math_only)
    names = ("libm.a", "libsoftfp.a") if math_only else ("libstdc++.a", "libunwind_pic.a", "libm.a", "libc.a", "libsoftfp.a")
    archives = [runtime / name for name in names]
    prefix = str(gcc).removesuffix("gcc")
    artifact.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".riscv-cxx-", dir=artifact.parent) as temp:
        stage = Path(temp)
        helper = stage / "native_riscv_runtime.o"
        weak = stage / "weak.o"
        run(gcc, *arch, "-Os", "-fPIC", "-fvisibility=hidden", "-fno-builtin", "-ffunction-sections",
            "-fdata-sections", "-c", root / "scripts/native_riscv_runtime.c", "-o", helper)
        run(gcc, *arch, "-c", root / "scripts/native_module/weak.S", "-o", weak)
        bundle = stage / "bundle.o"
        local = stage / "local.o"
        run(gcc, *arch, "-r", "-nostdlib", "-Wl,--whole-archive", *objects,
            "-Wl,--no-whole-archive", helper, weak, "-Wl,--start-group", *archives,
            "-lgcc", "-Wl,--end-group", "-o", bundle)
        exports = ["--keep-global-symbol=app_main"]
        manifest_flags = []
        if package["type"] == "app" and package["lifecycle_abi"] == 2:
            exports.append("--keep-global-symbol=solar_os_native_app_manifest")
            manifest_flags.append("-Wl,--undefined=solar_os_native_app_manifest")
        run(prefix + "objcopy", *exports, bundle, local)
        elf = stage / artifact.name
        layout = [] if math_only else ["-Wl,-T," + str(root / "scripts/native_module/riscv_layout.ld")]
        run(gcc, *arch, "-nostdlib", "-nostartfiles", "-shared", "-Wl,-Bsymbolic,--gc-sections,-e,app_main",
            "-Wl,-z,max-page-size=4096,--no-relax", *manifest_flags,
            *layout, local, "-o", elf)
        run(prefix + "strip", "--strip-unneeded", "--remove-section=.riscv.attributes", elf)
        verify.remove_noop_relocations(elf)
        imports = verify.verify(elf, allowed, machine=243)
        if expected not in imports:
            raise ValueError(f"module did not import {expected}")
        if package.get("sdk", {}).get("headers"):
            elf.write_bytes(pack_elf(elf.read_bytes(), manifest, root / "include"))
        check = stage / "elf-check"
        run("cc", "-std=c11", "-O2", "-include", "stdbool.h", "-I" + str(root / "tests/host"),
            "-I" + str(root / "include"), "-I" + str(root / "src/services"),
            root / "scripts/native_component_check.c", root / "src/services/solar_os_native_elf.c", "-o", check)
        run(check, elf, package["id"], str(package["lifecycle_abi"]), "243")
        elf.replace(artifact)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--cc", type=Path, required=True)
    parser.add_argument("--target", choices=("esp32p4", "esp32s31"), required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--math-only", action="store_true", help="module supplies its own C and C++ runtime")
    parser.add_argument("objects", nargs="+", type=Path)
    args = parser.parse_args()
    build(args.firmware.resolve(), args.cc.resolve(), args.output.resolve(), args.manifest.resolve(),
          args.target, args.objects, args.math_only)
