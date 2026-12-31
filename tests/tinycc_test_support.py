"""Optional compiler integration for firmware ABI tests."""
import importlib.util
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from solaros_tinycc import tinycc_checkout

TINYCC = tinycc_checkout(ROOT)
CACHE = TINYCC / ".pio/tinycc"


def builtin_headers(source):
    spec = importlib.util.spec_from_file_location("tinycc_sdk_inventory", TINYCC / "compiler/sdk_inventory.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.sdk_headers(ROOT, source)
