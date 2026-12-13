"""Check the FULL robot app and its Matter OTA header against the shared release."""

import os
from pathlib import Path
import sys
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
CHIP = Path(os.environ["ESP_MATTER_PATH"]) / "connectedhomeip/connectedhomeip"
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(CHIP / "src/app"))

import ota_image_tool as ota  # noqa: E402
from release_policy import app_descriptor, repository_version  # noqa: E402


def main(build):
    version, number = repository_version()
    project = "robot_rvc_matter"
    if app_descriptor((build / f"{project}.bin").read_bytes()) != (project, version):
        raise SystemExit(f"Expected {project} {version} in the ESP32 app descriptor")
    image = SimpleNamespace(image_file=build / f"{project}-ota.bin")
    _, _, _, header = ota.parse_header(image)
    if (header[ota.HeaderTag.VERSION_STRING], header[ota.HeaderTag.VERSION]) != (version, number):
        raise SystemExit(f"Expected {version} / {number} in the Matter OTA header")
    print(f"PASS {project} app and OTA release {version} / {number}")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
