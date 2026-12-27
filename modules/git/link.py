#!/usr/bin/env python3
"""Link the Git app against the versioned native SDK and verify its ELF."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def build(root, compiler, artifact, objects):
    sys.path.insert(0, str(root / "scripts"))
    from build_native_component import HOST_IMPORTS, support_module

    verify = support_module("git_elf_verify", root / "modules/espdl/verify.py")
    prefix = str(compiler).removesuffix("gcc")
    with tempfile.TemporaryDirectory(prefix=".git-module-", dir=artifact.parent) as temp:
        stage = Path(temp)
        layout = stage / "layout.ld"
        base_layout = (root / "modules/espdl/layout.ld").read_text()
        marker = "    *(.solaros_cpp_anchor)"
        assert marker in base_layout
        layout.write_text(base_layout.replace(marker,
            "    . = ALIGN(4); __start_solaros_git_initializers = .; "
            "KEEP(*(solaros_git_initializers)) __stop_solaros_git_initializers = .;\n" + marker))
        bundle = stage / "git.o"
        local = stage / "git-local.o"
        run(compiler, "-nostdlib", "-r", *objects,
            "-Wl,--start-group", "-lc", "-lm", "-lgcc", "-Wl,--end-group", "-o", bundle)
        run(prefix + "objcopy", "--keep-global-symbol=app_main",
            "--keep-global-symbol=solar_os_native_app_manifest", "--remove-section=.eh_frame*",
            "--set-section-flags", ".rodata*=alloc,load,data,contents", bundle, local)
        elf = stage / "git.app.elf"
        run(compiler, "-nostdlib", "-nostartfiles", "-shared",
            "-Wl,-Bsymbolic,--gc-sections,-e,app_main",
            "-Wl,--export-dynamic-symbol=app_main,--export-dynamic-symbol=solar_os_native_app_manifest",
            "-Wl,-T," + str(layout), local, "-o", elf)
        run(prefix + "strip", "--strip-unneeded", "--remove-section=.comment",
            "--remove-section=.xt.lit", "--remove-section=.xt.prop",
            "--remove-section=.xtensa.info", elf)
        verify.remove_noop_relocations(elf)
        imports = verify.verify(elf, HOST_IMPORTS)
        if "solar_os_native_host_v1" not in imports:
            raise RuntimeError("Git ELF must import the versioned host ABI")
        checker = stage / "elf-check"
        run("cc", "-std=c11", "-O2", "-include", "stdbool.h",
            "-I" + str(root / "tests/host"), "-I" + str(root / "include"),
            "-I" + str(root / "src/services"), root / "scripts/native_component_check.c",
            root / "src/services/solar_os_native_elf.c", "-o", checker)
        run(checker, elf, "git", "2")
        elf.replace(artifact)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--cc", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("objects", nargs="+", type=Path)
    args = parser.parse_args()
    build(args.firmware.resolve(), args.cc.absolute(), args.output.absolute(), args.objects)
