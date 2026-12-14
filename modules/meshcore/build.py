#!/usr/bin/env python3
"""Build the installable MeshCore library for ESP32-S3."""

import argparse
import concurrent.futures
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

VENDOR_SOURCES = (
    "Dispatcher.cpp", "Identity.cpp", "Mesh.cpp", "Packet.cpp", "Utils.cpp",
    "helpers/AdvertDataHelpers.cpp", "helpers/BaseChatMesh.cpp", "helpers/TxtDataHelpers.cpp",
    "crypto/AESEsp32.cpp", "crypto/BlockCipher.cpp", "crypto/Crypto.cpp", "crypto/Hash.cpp",
    "crypto/SHA256.cpp", "ed25519/add_scalar.c", "ed25519/fe.c", "ed25519/ge.c",
    "ed25519/key_exchange.c", "ed25519/keypair.c", "ed25519/sc.c", "ed25519/sha512.c",
    "ed25519/sign.c", "ed25519/verify.c",
)


def source_command(root, vendor, entry, source, obj):
    args = shlex.split(entry["command"])
    args[1:1] = ["-I" + str(path) for path in
                 (HERE, ENGINE, root / "src/services", root / "src", root / "include",
                  vendor, vendor / "crypto", vendor / "ed25519")]
    args[args.index("-o") + 1] = str(obj)
    args[-1] = str(source)
    args.extend(["-fPIC", "-fvisibility=hidden", "-fno-unwind-tables",
                 "-fno-asynchronous-unwind-tables", "-DSOLAR_OS_MESHCORE_EXTERNAL=1",
                 "-DMAX_CONTACTS=32", "-DMAX_CONNECTIONS=16", "-DMAX_GROUP_CHANNELS=8",
                 "-DMESHCORE_SOLAROS=1", "-DMESH_DEBUG=0", "-DMESH_PACKET_LOGGING=0"])
    if source.suffix == ".cpp":
        args.extend(["-fno-exceptions", "-fno-rtti"])
    return args


def build(root, sdk, output):
    from verify import remove_noop_relocations, verify

    from build_sdk import service_commands

    _, c, cpp = service_commands(sdk)
    templates = {".c": c, ".cpp": cpp}
    compiler = shlex.split(templates[".cpp"]["command"])[0]
    if "xtensa-esp32s3-elf-g++" not in compiler:
        raise ValueError("MeshCore requires an ESP32-S3 SDK")
    prefix = compiler[:-3]
    output.mkdir(parents=True, exist_ok=True)
    vendor = root / "src/vendor/meshcore"

    def run(tool, *args):
        subprocess.run([prefix + tool, *map(str, args)], check=True)

    def compile_source(item):
        index, source = item
        entry = templates[source.suffix]
        obj = output / f"{index}-{source.stem}.o"
        args = source_command(root, vendor, entry, source, obj)
        subprocess.run(args, cwd=entry["directory"], check=True)
        return obj

    sources = [HERE / "library.c", HERE / "port.c", HERE / "runtime.cpp"]
    sources.extend(sorted(path for path in ENGINE.iterdir() if path.suffix in templates))
    sources.extend(vendor / name for name in VENDOR_SOURCES)
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(os.cpu_count() or 1, 12)) as pool:
        objects = list(pool.map(compile_source, enumerate(sources)))

    weak = output / "weak.o"
    run("gcc", "-c", RUNTIME / "weak.S", "-o", weak)
    combined = output / "bundle.o"
    local = output / "local.o"
    debug = output / "meshcore.debug.elf"
    run("g++", "-r", "-nostdlib", *objects, weak, "-lm", "-lgcc", "-o", combined)
    run("objcopy", "--keep-global-symbol=app_main",
        "--remove-section=.eh_frame",
        "--set-section-flags", ".rodata*=alloc,load,data,contents", combined, local)
    run("g++", "-nostartfiles", "-nostdlib", "-shared", "-Wl,-Bsymbolic",
        "-Wl,-T," + str(RUNTIME / "layout.ld"), "-Wl,-e,app_main", local, "-o", debug)
    artifact = output / "meshcore.library.elf"
    shutil.copyfile(debug, artifact)
    remove_noop_relocations(artifact)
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
    parser.add_argument("--output", type=Path, default=ROOT / ".pio/modules/meshcore")
    options = parser.parse_args()
    root = options.firmware_project.resolve()
    sys.path[:0] = [str(root / "scripts"), str(RUNTIME)]
    from build_sdk import prepare

    sdk = options.sdk_build_dir.resolve() if options.sdk_build_dir else prepare(root, options.environment, "meshcore")
    build(root, sdk, options.output.resolve())
