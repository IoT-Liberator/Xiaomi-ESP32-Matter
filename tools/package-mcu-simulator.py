#!/usr/bin/env python3
"""Package the four simulator controller transfers with the ESP32 release identity."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tomllib
import zipfile


def run(argv):
    subprocess.run(argv, check=True, stdout=subprocess.DEVNULL)


def main(args):
    source = args.source.resolve()
    inputs = args.input.resolve()
    output = args.output.resolve()
    version = tomllib.loads((source / "mcu/Cargo.toml").read_text())["workspace"]["package"]["version"]
    if version != "0.9.1":
        raise ValueError("Pinned controller source is not 0.9.1")
    sys.path.insert(0, str(source / "tools"))
    from product_transfer import fingerprint
    key_id = fingerprint(str(args.public_key.resolve()))
    if key_id != "730649fe5b36":
        raise ValueError("Release signer differs from requested 0.9.1 identity")
    output.mkdir(parents=True, exist_ok=True)
    records = {}
    for board in ("meb1", "mb5", "vb4", "za1"):
        transfer = inputs / f"{board}.sim.bin"
        manifest = inputs / f"{board}.sim.json"
        if not transfer.is_file() or not manifest.is_file():
            raise ValueError(f"Missing native input for {board}")
        signature = output / f"{board}.sim.sig"
        run(["openssl", "dgst", "-sha256", "-sign", str(args.key.resolve()),
             "-out", str(signature), str(manifest)])
        for file in (transfer, manifest):
            shutil.copyfile(file, output / file.name)
        run([sys.executable, "-B", str(source / "tools/product_transfer.py"),
             "verify", board, str(output), "--public-key", str(args.public_key.resolve())])
        # The name dates from the first simulator and stays, like the format inside.
        matter = output / f"{board}.renode-mcu.ota"
        run([sys.executable, "-B", str(source / "tools/product_matter.py"),
             "pack", board, str(matter), "--native", str(output),
             "--public-key", str(args.public_key.resolve()), "--chip-tool", str(args.chip_tool)])
        run([sys.executable, "-B", str(source / "tools/product_matter.py"),
             "verify", board, str(matter), "--native", str(output),
             "--public-key", str(args.public_key.resolve())])
        records[board] = {file.name: hashlib.sha256(file.read_bytes()).hexdigest()
                          for file in (output / transfer.name, output / manifest.name, signature, matter)}
    shutil.copyfile(args.public_key, output / "esp32-signing-public.pem")
    (output / "README.md").write_text(
        "# Controller 0.9.1 transfers for the simulator only\n\n"
        "The native Xiaomi transfer files and the Matter OTA envelopes contain "
        "controller images for Elite, 4, 4 Pro and Smartmi. Their manifests are "
        "signed with the ESP32 OTA key identified by 730649fe5b36. The Matter "
        "containers use test VID 0xFFF4 and simulator PIDs 0xC101 through 0xC104. "
        "No physical MCU updater or bootloader path is available for these four "
        "boards. Do not send these files to a physical appliance.\n\n"
        "Verify with the included public key and the product_transfer.py and "
        "product_matter.py tools from the pinned Xiaomi-STM32-Embassy source.\n"
    )
    (output / "verification.json").write_text(json.dumps({
        "version": version, "scope": "simulator only", "key_id": key_id,
        "hardware_ota_supported": False, "boards": records}, indent=2) + "\n")
    files = sorted(p for p in output.iterdir() if p.is_file() and p.suffix != ".zip")
    sums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in files)
    (output / "SHA256SUMS").write_text(sums)
    archive = output / f"mcu-simulator-{version}.zip"
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as z:
        for path in sorted(p for p in output.iterdir() if p.is_file() and p != archive):
            z.write(path, path.name)
    with zipfile.ZipFile(archive) as z:
        if z.testzip() is not None:
            raise ValueError("MCU archive integrity check failed")
    print(archive.name, hashlib.sha256(archive.read_bytes()).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--key", type=Path, required=True)
    parser.add_argument("--public-key", type=Path, required=True)
    parser.add_argument("--chip-tool", type=Path, required=True)
    opts = parser.parse_args()
    main(opts)
