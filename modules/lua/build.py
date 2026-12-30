#!/usr/bin/env python3
"""Build the Lua application with the repository's public C SDK."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib


MODULE = Path(__file__).resolve().parent


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def build(root, output, compiler, target):
    sys.path.insert(0, str(root / "scripts"))
    from build_native_component import HOST_IMPORTS, riscv_target_flags, support_module
    from build_riscv_module_runtime import runtime_directory

    verify = support_module("lua_elf_verify", root / "scripts/native_module/verify.py")
    package = tomllib.loads((MODULE / "module.toml").read_text())
    vendor = root / "components/lua"
    lua = vendor / "lua/src"
    sdk = root / "include"
    arch = riscv_target_flags(target)
    riscv = bool(arch)
    flags = [*arch,
        "-std=gnu11", "-Os", "-fPIC", "-fvisibility=hidden", "-ffunction-sections",
        "-fdata-sections", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
        "-I" + str(lua), "-I" + str(sdk), "-include", MODULE / "lua_platform.h",
    ]
    bin_prefix = str(compiler).removesuffix("gcc")
    sources = sorted(MODULE.glob("*.c"))
    sources.extend(lua / name for name in (vendor / "sources.txt").read_text().splitlines() if name)
    overrides = {
        "lauxlib.c": "-DluaL_loadfilex=solar_os_lua_unused_stdio_loader",
        "ldblib.c": "-Dfgets=solar_os_lua_console_fgets",
    }
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".lua-", dir=output) as staging:
        stage = Path(staging)
        objects = []
        for source in sources:
            obj = stage / (source.stem + ".o")
            warnings = ("-Wall", "-Wextra", "-Werror") if source.parent == MODULE else ("-Wno-format",)
            override = (overrides[source.name],) if source.name in overrides else ()
            run(compiler, *flags, *warnings, *override, "-c", source, "-o", obj)
            objects.append(obj)

        bundle = stage / "lua.o"
        local = stage / "lua-local.o"
        libraries = ["-lm", "-lc", "-lgcc"]
        if riscv:
            runtime = runtime_directory(compiler)
            helper = stage / "native_riscv_runtime.o"
            run(compiler, *arch, "-Os", "-fPIC", "-fvisibility=hidden", "-fno-builtin",
                "-ffunction-sections", "-fdata-sections", "-c", root / "scripts/native_riscv_runtime.c", "-o", helper)
            objects.append(helper)
            libraries = [runtime / name for name in ("libm.a", "libc.a", "libsoftfp.a")] + ["-lgcc"]
        run(compiler, *arch, "-nostdlib", "-r", "-Wl,--gc-sections,-u,app_main,-u,solar_os_native_app_manifest",
            *objects, "-Wl,--start-group", *libraries, "-Wl,--end-group", "-o", bundle)
        # The vendor math/library archives contain fixed-address rodata
        # relocations. The ELF loader applies them to its private data image.
        section_flags = [] if riscv else ["--set-section-flags", ".rodata*=alloc,load,data,contents"]
        run(bin_prefix + "objcopy", "--keep-global-symbol=app_main",
            "--keep-global-symbol=solar_os_native_app_manifest", "--remove-section=.eh_frame*",
            *section_flags, bundle, local)
        artifact = stage / package["artifact"]
        layout = ["-Wl,-z,max-page-size=4096,--no-relax"] if riscv else ["-Wl,-T," + str(root / "scripts/native_module/layout.ld")]
        run(compiler, *arch, "-nostdlib", "-nostartfiles", "-shared", "-Wl,-Bsymbolic,--gc-sections,-e,app_main",
            "-Wl,--export-dynamic-symbol=app_main,--export-dynamic-symbol=solar_os_native_app_manifest",
            *layout, local, "-o", artifact)
        strip_flags = ["--remove-section=.riscv.attributes"] if riscv else []
        run(bin_prefix + "strip", "--strip-unneeded", *strip_flags, artifact)
        verify.remove_noop_relocations(artifact)
        imports = verify.verify(artifact, HOST_IMPORTS, machine=243 if riscv else 94)
        if "solar_os_native_host_v1" not in imports:
            raise RuntimeError("Lua did not import the versioned host ABI")

        check = stage / "elf-check"
        run("cc", "-std=c11", "-O2", "-include", "stdbool.h",
            "-I" + str(root / "tests/host"), "-I" + str(sdk), "-I" + str(root / "src/services"),
            root / "scripts/native_component_check.c", root / "src/services/solar_os_native_elf.c",
            "-o", check)
        run(check, artifact, package["id"], str(package["lifecycle_abi"]), "243" if riscv else "94")
        artifact.replace(output / artifact.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", type=Path, default=MODULE.parents[1])
    parser.add_argument("--cc", type=Path, required=True)
    parser.add_argument("--target", choices=("esp32s3", "esp32p4", "esp32s31"), default="esp32s3")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.firmware.resolve(), args.output.resolve(), args.cc.absolute(), args.target)
