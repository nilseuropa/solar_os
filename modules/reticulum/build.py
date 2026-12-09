#!/usr/bin/env python3
"""Build the installable Reticulum and LXMF library for ESP32-S3."""

import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ENGINE = HERE / "engine"
RUNTIME = HERE.parent / "espdl"


def prepare(root, environment):
    from solaros_build_lock import acquire_project_build_lock

    sdk = root / ".pio/reticulum-sdk"
    sdk.mkdir(parents=True, exist_ok=True)
    env = {key: value for key, value in os.environ.items() if not key.startswith("SOLAR_OS_")}
    env.update(PLATFORMIO_BUILD_DIR=str(sdk / "build"), SOLAR_OS_FLAVOR="full",
               SOLAR_OS_FLAVOR_FILE=str(root / "flavors/full.toml"), SOLAR_OS_LAYOUT="ota")
    core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    pio = os.environ.get("SOLAROS_PIO") or str(core / "penv/bin/pio")
    log = sdk / "configure.log"
    with log.open("w") as stream:
        result = subprocess.run([pio, "run", "--project-dir", str(root), "-e", environment,
                                 "-t", "envdump"], env=env, stdout=stream, stderr=subprocess.STDOUT)
    if result.returncode:
        raise ValueError(f"SDK configuration failed; see {log}\n{log.read_text()}")
    acquire_project_build_lock(root, "reticulum-library")
    return sdk / "build" / environment


def build(root, sdk, output):
    from fix_frames import fix
    from verify import remove_noop_relocations, verify

    commands = json.loads((sdk / "compile_commands.json").read_text())
    src_commands = {Path(entry["file"]).name: entry for entry in commands
                    if Path(entry["file"]).parent.name == "services"}
    cpp = next(entry for entry in src_commands.values() if entry["file"].endswith(".cpp"))
    cc = next(entry for entry in src_commands.values() if entry["file"].endswith(".c"))
    compiler = shlex.split(cpp["command"])[0]
    if "xtensa-esp32s3-elf-g++" not in compiler:
        raise ValueError("Reticulum requires an ESP32-S3 SDK")
    if subprocess.check_output([compiler, "-dumpfullversion"], text=True).strip() != "14.2.0":
        raise ValueError("Review the Reticulum C++ runtime for this compiler version")
    prefix = compiler[:-3]
    output.mkdir(parents=True, exist_ok=True)

    def run(tool, *args):
        subprocess.run([prefix + tool, *map(str, args)], check=True)

    def compile_source(item):
        index, source = item
        entry = src_commands.get(source.name, cpp if source.suffix == ".cpp" else cc)
        args = shlex.split(entry["command"])
        args[1:1] = ["-I" + str(root / path) for path in ("src/services", "src", "include")]
        args[-1] = str(source)
        obj = output / f"{index}-{source.stem}.o"
        args[args.index("-o") + 1] = str(obj)
        args.extend(["-fPIC", "-fvisibility=hidden", "-DSOLAR_OS_RETICULUM_EXTERNAL=1",
                     "-DUSTORE_USE_UNIVERSALFS=1", "-DRNS_USE_FS=1", "-DRNS_LOG_LEVEL=4",
                     "-DRNS_PERSIST_PATHS=0", "-DRNS_PERSIST_KNOWN_DESTINATIONS=0",
                     "-DRNS_PERSIST_HASHLIST=0", "-DRNS_RESOURCE_MAX_TRANSFER_SIZE=131072",
                     "-I" + str(ENGINE), "-I" + str(root / "src/vendor/microreticulum"),
                     "-I" + str(root / "components/wireguard_lwip/src")])
        subprocess.run(args, cwd=entry["directory"], check=True)
        return obj

    sources = [HERE / "library.cpp", HERE / "port.c"]
    sources.extend(sorted((root / "src/vendor/microreticulum/microReticulum").rglob("*.cpp")))
    sources.extend(sorted((root / "src/vendor/microreticulum/microReticulum").rglob("*.c")))
    sources.extend(root / "src/vendor/meshcore/ed25519" / name for name in (
        "add_scalar.c", "fe.c", "ge.c", "key_exchange.c", "keypair.c", "sc.c",
        "sha512.c", "sign.c", "verify.c"))
    sources.append(root / "components/wireguard_lwip/src/crypto/refc/x25519.c")
    sources.extend(ENGINE / f"solar_os_{name}" for name in (
        "reticulum.cpp", "reticulum_hdlc.c", "reticulum_lora.cpp", "reticulum_lora_frame.c",
        "reticulum_random.c", "reticulum_tcp.cpp", "lxmf.cpp", "lxmf_format.c",
        "lxmf_settings.c", "lxmf_stamp.c"))
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(os.cpu_count() or 1, 12)) as pool:
        objects = list(pool.map(compile_source, enumerate(sources)))
    for name in ("anchor", "weak"):
        obj = output / f"{name}.o"
        run("gcc", "-c", RUNTIME / f"{name}.S", "-o", obj)
        objects.append(obj)
    archives = []
    for name in ("libstdc++.a", "libm.a", "libgcc.a"):
        archive = subprocess.check_output([compiler, "-print-file-name=" + name], text=True).strip()
        private = output / name
        run("objcopy", "--set-section-flags", ".rodata*=alloc,load,data,contents",
            "--set-section-flags", ".gcc_except_table*=alloc,load,data,contents",
            "--set-section-flags", ".eh_frame*=alloc,load,data,contents", archive, private)
        archives.append(private)
    combined = output / "bundle.o"
    local = output / "local.o"
    debug = output / "reticulum.debug.elf"
    run("g++", "-r", "-nostdlib", *objects, "-Wl,--start-group", *archives,
        "-Wl,--end-group", "-o", combined)
    run("objcopy", "--keep-global-symbol=app_main", combined, local)
    run("g++", "-nostartfiles", "-nostdlib", "-shared", "-Wl,-Bsymbolic",
        "-Wl,-T," + str(RUNTIME / "layout.ld"), "-Wl,-e,app_main", local, "-o", debug)
    artifact = output / "reticulum.library.elf"
    shutil.copyfile(debug, artifact)
    remove_noop_relocations(artifact)
    fix(artifact)
    allowed = {"solar_os_native_library_host_v1", "memcpy", "memmove", "memset", "memcmp", "strlen"}
    verify(artifact, allowed)
    run("strip", "--strip-unneeded", "--remove-section=.got.loc", "--remove-section=.dynamic",
        "--remove-section=.xt.lit", "--remove-section=.xt.prop", "--remove-section=.xtensa.info", artifact)
    verify(artifact, allowed)
    print(f"{artifact} ({artifact.stat().st_size} bytes)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--environment", default="thinknode_m9")
    parser.add_argument("--firmware-project", type=Path, default=ROOT)
    parser.add_argument("--sdk-build-dir", type=Path)
    parser.add_argument("--output", type=Path, default=ROOT / ".pio/modules/reticulum")
    options = parser.parse_args()
    root = options.firmware_project.resolve()
    sys.path[:0] = [str(root / "scripts"), str(RUNTIME)]
    sdk = options.sdk_build_dir.resolve() if options.sdk_build_dir else prepare(root, options.environment)
    build(root, sdk, options.output.resolve())
