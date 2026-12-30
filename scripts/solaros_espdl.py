"""Locate the optional ESP-DL inference provider checkout."""
import os
from pathlib import Path


def espdl_checkout(firmware: Path) -> Path | None:
    configured = os.environ.get("SOLAROS_ESPDL_DIR")
    if configured == "":
        return None
    return Path(configured).resolve() if configured else firmware.resolve().parent / "solaros-espdl"


def espdl_build_inputs(firmware: Path) -> tuple[Path, ...]:
    checkout = espdl_checkout(firmware)
    if checkout is None:
        return ()
    paths = (checkout / "schema/CMakeLists.txt", checkout / "scripts/patch_espdl.py",
             checkout / "scripts/espdl/worker_runtime.inc")
    return tuple(path for path in paths if path.is_file())
