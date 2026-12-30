"""Locate the optional, separately maintained SolarOS C compiler checkout."""
import os
from pathlib import Path


def tinycc_checkout(firmware: Path) -> Path:
    configured = os.environ.get("SOLAROS_TINYCC_DIR")
    return Path(configured).resolve() if configured else firmware.resolve().parent / "solaros-tinycc"


def tinycc_manifests(firmware: Path) -> tuple[Path, ...]:
    if os.environ.get("SOLAROS_TINYCC_DIR") == "":
        return ()
    checkout = tinycc_checkout(firmware)
    paths = (checkout / "packages/cc/module.toml", checkout / "packages/tinycc/module.toml")
    return tuple(path for path in paths if path.is_file())
