"""Use the firmware's cJSON source or the explicit CI checkout."""
import os
from pathlib import Path

IDF = Path(os.environ.get('IDF_PATH', str(Path.home() / '.platformio/packages/framework-espidf')))
ROOT = Path(__file__).resolve().parents[1]
# IDF 6.x moves cJSON to the espressif__cjson managed component; prefer a
# checkout the firmware already fetched, then the framework component.
MANAGED = ROOT / 'managed_components/espressif__cjson/cJSON'
if MANAGED.is_dir() and (MANAGED / 'cJSON.c').is_file():
    CJSON = MANAGED
else:
    CJSON = Path(os.environ.get('CJSON_DIR', str(IDF / 'components/json/cJSON')))
