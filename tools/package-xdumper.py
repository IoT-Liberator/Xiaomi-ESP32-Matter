#!/usr/bin/env python3
"""Package the full-backup XDUMPER companion with the Matter release signer."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

from release_policy import app_descriptor, check_artifacts, repository_version


def package(unsigned, output):
    version, number = repository_version()
    raw = unsigned.read_bytes()
    if app_descriptor(raw) != ("xdumper-matter", version):
        raise ValueError("Expected the matching Matter companion, never the Xiaomi OTA package")
    if len(raw) % 16 or len(raw) + 68 > 0x160000 or hashlib.sha256(raw[:-32]).digest() != raw[-32:]:
        raise ValueError("Unexpected ESP image length or digest")
    tool = Path(os.environ["ESP_MATTER_PATH"]) / "connectedhomeip/connectedhomeip/src/app"
    sys.path.insert(0, str(tool))
    import ota_image_tool

    output.mkdir(parents=True, exist_ok=True)
    app = output / "xdumper-matter.bin"
    ota = output / "xdumper-matter-ota.bin"
    key = os.environ["OTA_SIGNING_KEY"]
    cmd = ["--version", "1", "--keyfile", key]
    subprocess.run(["espsecure.py", "sign_data", *cmd, "--output", str(app), str(unsigned)],
                   check=True, capture_output=True)
    subprocess.run(["espsecure.py", "verify_signature", *cmd, str(app)],
                   check=True, capture_output=True)
    signed = app.read_bytes()
    if len(signed) != len(raw) + 68 or signed[:-68] != raw:
        raise ValueError("Unexpected IDF v1 signature layout")
    subprocess.run([sys.executable, str(tool / "ota_image_tool.py"), "create",
                    "-v", "0xFFF2", "-p", "0x8001", "-vn", str(number), "-vs", version,
                    "-da", "sha256", str(app), str(ota)], check=True)
    _, _, _, header = ota_image_tool.parse_header(SimpleNamespace(image_file=ota))
    envelope = ota.read_bytes()
    identity = check_artifacts(signed, envelope, header, version, number,
                               expected_project="xdumper-matter")
    report = {
        **identity,
        "scope": "complete post-restoration SPI flash plus readable eFuse RDATA",
        "signature": "valid",
        "ota_payload": "matches signed app",
        "unsigned_sha256": hashlib.sha256(raw).hexdigest(),
        "app_sha256": hashlib.sha256(signed).hexdigest(),
        "ota_sha256": hashlib.sha256(envelope).hexdigest(),
    }
    (output / "xdumper-verification.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("unsigned", type=Path)
    parser.add_argument("--out", type=Path, default=Path("build-xdumper"))
    args = parser.parse_args()
    package(args.unsigned, args.out)
