#!/usr/bin/env python3
"""Verify one signed purifier candidate, its Matter payload and Xiaomi package."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

from release_policy import check_artifacts, repository_version
from size_budget import budget, linked_symbols, parse_size_summary
from storage_layout import (
    APPLICATION_HEALTH_SYMBOLS,
    EXTERNAL_SYMBOLS,
    LAYOUT,
    STOCK_TABLE,
    app_slot_bytes,
    boot_confirmation_problems,
    config_problems,
    parse_binary,
    parse_csv,
)
from xiaomi_ota import write_xiaomi

REPO = Path(__file__).resolve().parents[1]
MODELS = {
    "meb1": "zhimi.airp.meb1",
    "mb5": "zhimi.airp.mb5",
    "vb4": "zhimi.airp.vb4",
    "za1": "zhimi.airpurifier.za1",
}
# One image for the five models (docs/UNIFIED_IMAGE.md).
UNIFIED = ("zhimi.airpurifier.mb3", *MODELS.values())


def verify(profile, build, key):
    version, number = repository_version()
    unified = profile == "all"
    models = UNIFIED if unified else (MODELS[profile],)
    project = "airpurifier_matter" if unified else f"airpurifier_{profile}_matter"
    app = build / f"{project}.bin"
    ota = build / f"{project}-ota.bin"
    signed = app.read_bytes()
    config = (build / "sdkconfig.validated").read_text()
    for setting in (
        "SECURE_SIGNED_ON_UPDATE",
        "SECURE_SIGNED_APPS_ECDSA_SCHEME",
        "ENABLE_OTA_REQUESTOR",
        "CHIP_OTA_IMAGE_BUILD",
        "MCU_MIIO_EXT",
    ):
        if f"CONFIG_{setting}=y\n" not in config:
            raise ValueError(f"Missing firmware configuration: {setting}")
    if "CONFIG_PARTITION_TABLE_MD5=y\n" in config:
        raise ValueError("The application would refuse a partition table without an MD5 entry")
    if any(model.encode() + b"\0" not in signed for model in models):
        raise ValueError("Missing selected model identity")
    if not unified and (profile.upper() + " candidate").encode() + b"\0" not in signed:
        raise ValueError("Missing candidate hardware identity")
    table = parse_binary((build / "partition_table/partition-table.bin").read_bytes())
    if table != STOCK_TABLE or table != parse_csv((REPO / LAYOUT.table).read_text()):
        raise ValueError("Unexpected OTA partition layout")
    slot = app_slot_bytes(table)
    if len(signed) > slot:
        raise ValueError("Signed application exceeds the OTA slot")
    map_text = (build / f"{project}.map").read_text(errors="replace")
    checked = set(APPLICATION_HEALTH_SYMBOLS + EXTERNAL_SYMBOLS)
    problems = config_problems(LAYOUT, config)
    problems += boot_confirmation_problems(linked_symbols(map_text, checked))
    if problems:
        raise ValueError("\n".join(problems))
    subprocess.run(
        ["espsecure.py", "verify_signature", "--version", "1", "--keyfile", str(key.resolve()), str(app)],
        check=True,
        capture_output=True,
    )
    sys.path.insert(0, str(Path(os.environ["ESP_MATTER_PATH"]) / "connectedhomeip/connectedhomeip/src/app"))
    import ota_image_tool

    _, _, _, header = ota_image_tool.parse_header(SimpleNamespace(image_file=ota))
    envelope = ota.read_bytes()
    identity = check_artifacts(
        signed, envelope, header, version, number, expected_project=project
    )
    sizes = parse_size_summary((build / "size.txt").read_text())
    return {
        **identity,
        "model": ", ".join(models),
        "project": project,
        "profile": profile,
        "partition_table": LAYOUT.table,
        "signed_app_bytes": len(signed),
        "ota_slot_bytes": slot,
        "slot_free_bytes": slot - len(signed),
        **sizes,
        **budget(len(signed), sizes["raw_image_bytes"]),
        "signature": "valid",
        "ota_payload": "matches signed app",
        "app_sha256": hashlib.sha256(signed).hexdigest(),
        "ota_sha256": hashlib.sha256(envelope).hexdigest(),
        **write_xiaomi(app),
        "hardware_validation": "not performed",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", choices=(*MODELS, "all"), required=True)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--key", type=Path, required=True)
    args = parser.parse_args()
    try:
        report = verify(args.profile, args.build, args.key)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    text = json.dumps(report, indent=2)
    (args.build / "verification.json").write_text(text + "\n")
    print(text)


if __name__ == "__main__":
    main()
