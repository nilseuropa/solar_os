#!/usr/bin/env python3
"""Build the C robot library against an existing ESP32-S3 firmware SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def prepare(environment):
    build_root = ROOT / ".pio/robot-sdk/build"
    env = {k: v for k, v in os.environ.items() if not k.startswith("SOLAR_OS_")}
    env.update(PLATFORMIO_BUILD_DIR=str(build_root), SOLAR_OS_FLAVOR="full",
               SOLAR_OS_FLAVOR_FILE=str(ROOT / "flavors/full.toml"), SOLAR_OS_LAYOUT="ota")
    pio = os.environ.get("SOLAROS_PIO", str(Path.home() / ".platformio/penv/bin/pio"))
    log = ROOT / ".pio/robot-sdk/configure.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("w") as stream:
        subprocess.run([pio, "run", "--project-dir", str(ROOT), "-e", environment, "-t", "envdump"],
                       env=env, stdout=stream, stderr=subprocess.STDOUT, check=True)
    return build_root / environment


def build(sdk, output, target="esp32s3", compiler=None):
    sys.path.insert(0, str(ROOT / "scripts"))
    from solaros_build_lock import acquire_project_build_lock
    from pack_native_sdk import pack_elf
    from build_native_component import riscv_target_flags
    from build_riscv_module_runtime import runtime_directory
    acquire_project_build_lock(ROOT, "robot-library")
    arch = riscv_target_flags(target)
    riscv = bool(arch)
    if riscv:
        compiler = str(compiler)
    else:
        commands = json.loads((sdk / "compile_commands.json").read_text())
        template = next(c for c in commands if c["file"].endswith("/src/services/solar_os_motor.c"))
        base = shlex.split(template["command"])
        compiler = base[0]
        if "xtensa-esp32s3-elf-gcc" not in compiler:
            raise ValueError("robot requires an ESP32-S3 SDK")
    prefix = compiler[:-3]
    output.mkdir(parents=True, exist_ok=True)
    objects = []
    for source in (HERE / "main/robot.c", HERE / "main/model.c", HERE / "main/transform.c",
                   HERE / "main/library.c"):
        obj = output / (source.stem + ".o")
        flags = ["-O2", "-fPIC", "-fvisibility=hidden", "-Dmain=app_main",
                 "-I" + str(ROOT / "include"), "-I" + str(ROOT / "src/services")]
        if riscv:
            args = [compiler, *arch, *flags, "-ffunction-sections", "-fdata-sections",
                    "-c", str(source), "-o", str(obj)]
            subprocess.run(args, check=True)
        else:
            args = list(base)
            args[args.index("-o") + 1] = str(obj)
            args[-1] = str(source)
            subprocess.run(args + flags, cwd=template["directory"], check=True)
        objects.append(obj)
    link_flags = []
    if riscv:
        runtime = runtime_directory(compiler)
        helper = output / "native_riscv_runtime.o"
        subprocess.run([compiler, *arch, "-Os", "-fPIC", "-fvisibility=hidden", "-fno-builtin",
                        "-ffunction-sections", "-fdata-sections", "-c", ROOT / "scripts/native_riscv_runtime.c",
                        "-o", helper], check=True)
        objects.append(helper)
        archives = [runtime / name for name in ("libm.a", "libc.a", "libsoftfp.a")] + ["-lgcc"]
        link_flags = ["-Wl,--gc-sections,-u,app_main"]
    else:
        archives = [subprocess.check_output([compiler, "-print-file-name=" + a], text=True).strip()
                    for a in ("libm.a", "libgcc.a")]
    subprocess.run([compiler, *arch, "-r", "-nostdlib", *link_flags, *map(str, objects), "-Wl,--start-group", *archives,
                    "-Wl,--end-group", "-o", str(output / "bundle.o")], check=True)
    subprocess.run([prefix + "objcopy", "--keep-global-symbol=app_main", str(output / "bundle.o"), str(output / "local.o")], check=True)
    layout = ["-Wl,-z,max-page-size=4096,--no-relax,--gc-sections"] if riscv else ["-Wl,-T," + str(ROOT / "scripts/native_module/layout.ld")]
    debug = output / "robot.debug.elf"
    subprocess.run([compiler, *arch, "-nostartfiles", "-nostdlib", "-shared", "-Wl,-Bsymbolic",
                    *layout, "-Wl,-e,app_main", str(output / "local.o"), "-o", str(debug)], check=True)
    sys.path.insert(0, str(ROOT / "scripts/native_module"))
    from verify import remove_noop_relocations, verify
    artifact = output / "robot.library.elf"
    shutil.copyfile(debug, artifact)
    remove_noop_relocations(artifact)
    imports = verify(artifact, {"solar_os_native_library_host_v1", "memcpy", "memmove", "memset", "memcmp", "strlen"}, machine=243 if riscv else 94)
    strip_flags = ["--remove-section=.riscv.attributes"] if riscv else []
    subprocess.run([prefix + "strip", "--strip-unneeded", *strip_flags, str(artifact)], check=True)
    artifact.write_bytes(pack_elf(artifact.read_bytes(), HERE / "module.toml", ROOT / "include"))
    verify(artifact, set(imports), machine=243 if riscv else 94)
    report = {"artifact_bytes": artifact.stat().st_size, "sha256": hashlib.sha256(artifact.read_bytes()).hexdigest(), "imports": imports}
    (output / "build.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--environment", default="esp32_s3_devkitc1_n16r8")
    parser.add_argument("--firmware-project", type=Path, default=ROOT)
    parser.add_argument("--sdk-build-dir", type=Path)
    parser.add_argument("--target", choices=("esp32s3", "esp32p4", "esp32s31"), default="esp32s3")
    parser.add_argument("--cc", type=Path)
    parser.add_argument("--output", type=Path, default=ROOT / ".pio/modules/robot")
    args = parser.parse_args()
    ROOT = args.firmware_project.resolve()
    sdk = None
    if args.target == "esp32s3":
        sdk = (args.sdk_build_dir or prepare(args.environment)).resolve()
    elif not args.cc:
        parser.error("--cc is required for RISC-V targets")
    build(sdk, args.output.resolve(), args.target, args.cc)
