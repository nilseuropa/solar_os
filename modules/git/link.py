#!/usr/bin/env python3
"""Link the Git app against the versioned native SDK and verify its ELF."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def build(root, compiler, artifact, objects, target):
    sys.path.insert(0, str(root / "scripts"))
    from build_native_component import HOST_IMPORTS, riscv_target_flags, support_module
    from build_riscv_module_runtime import runtime_directory

    verify = support_module("git_elf_verify", root / "scripts/native_module/verify.py")
    prefix = str(compiler).removesuffix("gcc")
    arch = riscv_target_flags(target)
    riscv = bool(arch)
    with tempfile.TemporaryDirectory(prefix=".git-module-", dir=artifact.parent) as temp:
        stage = Path(temp)
        layout = stage / "layout.ld"
        initializers = (". = ALIGN(4); __start_solaros_git_initializers = .; "
                        "KEEP(*(solaros_git_initializers)) __stop_solaros_git_initializers = .;")
        if riscv:
            layout.write_text("SECTIONS { solaros_git_initializers : { " + initializers +
                              " } } INSERT AFTER .data;\n")
        else:
            base_layout = (root / "scripts/native_module/layout.ld").read_text()
            marker = "    *(.solaros_cpp_anchor)"
            assert marker in base_layout
            layout.write_text(base_layout.replace(marker, "    " + initializers + "\n" + marker))
        bundle = stage / "git.o"
        local = stage / "git-local.o"
        archives = ["-lc", "-lm", "-lgcc"]
        if riscv:
            runtime = runtime_directory(compiler)
            helper = stage / "native_riscv_runtime.o"
            run(compiler, *arch, "-Os", "-fPIC", "-fvisibility=hidden", "-fno-builtin",
                "-ffunction-sections", "-fdata-sections", "-c", root / "scripts/native_riscv_runtime.c", "-o", helper)
            objects = [*objects, helper]
            archives = [runtime / name for name in ("libc.a", "libm.a", "libsoftfp.a")] + ["-lgcc"]
        run(compiler, *arch, "-nostdlib", "-r", *objects,
            "-Wl,--start-group", *archives, "-Wl,--end-group", "-o", bundle)
        section_flags = [] if riscv else ["--set-section-flags", ".rodata*=alloc,load,data,contents"]
        run(prefix + "objcopy", "--keep-global-symbol=app_main",
            "--keep-global-symbol=solar_os_native_app_manifest", "--remove-section=.eh_frame*",
            *section_flags, bundle, local)
        elf = stage / "git.app.elf"
        link_flags = ["-Wl,-z,max-page-size=4096,--no-relax"] if riscv else []
        run(compiler, *arch, "-nostdlib", "-nostartfiles", "-shared", *link_flags,
            "-Wl,-Bsymbolic,--gc-sections,-e,app_main",
            "-Wl,--export-dynamic-symbol=app_main,--export-dynamic-symbol=solar_os_native_app_manifest",
            "-Wl,-T," + str(layout), local, "-o", elf)
        strip_flags = ["--remove-section=.riscv.attributes"] if riscv else [
            "--remove-section=.xt.lit", "--remove-section=.xt.prop", "--remove-section=.xtensa.info"]
        run(prefix + "strip", "--strip-unneeded", "--remove-section=.comment", *strip_flags, elf)
        verify.remove_noop_relocations(elf)
        imports = verify.verify(elf, HOST_IMPORTS, machine=243 if riscv else 94)
        if "solar_os_native_host_v1" not in imports:
            raise RuntimeError("Git ELF must import the versioned host ABI")
        checker = stage / "elf-check"
        run("cc", "-std=c11", "-O2", "-include", "stdbool.h",
            "-I" + str(root / "tests/host"), "-I" + str(root / "include"),
            "-I" + str(root / "src/services"), root / "scripts/native_component_check.c",
            root / "src/services/solar_os_native_elf.c", "-o", checker)
        run(checker, elf, "git", "2", "243" if riscv else "94")
        elf.replace(artifact)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--cc", type=Path, required=True)
    parser.add_argument("--target", choices=("esp32s3", "esp32p4", "esp32s31"), default="esp32s3")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("objects", nargs="+", type=Path)
    args = parser.parse_args()
    build(args.firmware.resolve(), args.cc.absolute(), args.output.absolute(), args.objects, args.target)
