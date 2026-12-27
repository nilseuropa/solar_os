"""Configure an ESP-IDF SDK for an external native library."""

import os
from pathlib import Path
import subprocess


def check_private_cxx_runtime(compiler):
    """Keep the bundled GCC/Newlib runtime on verified toolchain releases."""
    version = subprocess.check_output([compiler, "-dumpfullversion"], text=True).strip()
    if version not in {"14.2.0", "15.2.0"}:
        raise ValueError(f"Review the private C++ runtime for GCC {version}")


def prepare(root, environment, module):
    from solaros_build_lock import acquire_project_build_lock

    sdk = root / ".pio" / f"{module}-sdk"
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
    acquire_project_build_lock(root, f"{module}-library")
    return sdk / "build" / environment


def service_commands(sdk):
    """Use the firmware component's definitions and include paths for module sources."""
    import json
    import shlex

    entries = json.loads((sdk / "compile_commands.json").read_text())
    services = {Path(entry["file"]).name: entry for entry in entries
                if Path(entry["file"]).parent.name == "services"}
    c = next(entry for entry in services.values() if entry["file"].endswith(".c"))
    cpp = next((entry for entry in services.values() if entry["file"].endswith(".cpp")), None)
    if cpp is None:
        # Externalizing a module can leave the firmware component with only C
        # files. Reuse its flags and switch to the SDK's C++ compiler options.
        command = shlex.split(c["command"])
        command[0] = command[0].removesuffix("gcc") + "g++"
        command = [arg.removesuffix("/cflags") + "/cxxflags"
                   if arg.startswith("@") and arg.endswith("/cflags") else arg
                   for arg in command if arg != "-Wno-old-style-declaration"]
        index = next(i for i, arg in enumerate(command) if arg.startswith("-std="))
        command[index:index + 1] = ["-std=gnu++2b", "-fexceptions", "-fuse-cxa-atexit"]
        cpp = {**c, "command": shlex.join(command)}
    return services, c, cpp
