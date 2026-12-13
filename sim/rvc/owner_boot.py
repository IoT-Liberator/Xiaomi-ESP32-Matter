"""Boot the signed MJSTG1 owner profile without a phone, MCU or external network."""

import argparse
import os
from pathlib import Path
import re
import sys
import tempfile

from sim.e2e.emu import identity, runtime, unit
from sim.rvc.run import APP, MODEL, check_layout, console_messages, diagnostics

START = ["owner accepted", "open configured", "station joined", "UDP ready"]
AP_EVENT = re.compile(
    rb"^(?:[DIWE] \(\d+\) rvc: )?SoftAP (owner accepted|open configured|station joined|"
    rb"UDP ready|UDP unavailable|closed|setup session|router accepted|staged|"
    rb"committed|rolled back|refused)\r?$",
    re.MULTILINE,
)


def checks(console, hci, configured):
    rows, errors = diagnostics(console)
    events = [s.decode("ascii") for s in AP_EVENT.findall(console_messages(console))]
    verdict = {
        "one_boot": sum(r.startswith("RVC-B9 MJSTG1 reset=") for r in rows) == 1,
        "endpoint": any(r.startswith("RVC-B9 matter_ep1 ") for r in rows),
        "healthy": not errors,
    }
    if configured:
        verdict["station"] = "RVC-B9 got_ipv4" in rows
        verdict["softap_closed"] = not events
    else:
        verdict["no_station"] = not {
            "RVC-B9 got_ipv4",
            "RVC-B9 sta_connected=1",
        }.intersection(rows)
        verdict["softap_ready"] = events == START
        verdict["ble"] = "RVC-B9 ble_advertising=1" in rows
        verdict["hci"] = bool(hci) and all(line == "service=1 name=1" for line in hci)
    return verdict


def run(build, configured):
    app = build / f"{APP}.bin"
    table = build / "partition_table/partition-table.bin"
    check_layout(table, app)
    with tempfile.TemporaryDirectory() as work:
        flash, efuse = Path(work) / "flash.bin", Path(work) / "unit.efuse"
        result = Path(work) / "advertising.txt"
        # No account, fabrics or LAN token. Only the control has a saved station.
        station = (unit.SSID, unit.PASSWORD) if configured else ("", "")
        unit.make_flash(
            bootloader=build / "bootloader/bootloader.bin",
            partitions=table,
            otadata=build / "ota_data_initial.bin",
            app=app,
            flash=flash,
            efuse=efuse,
            minvs_bytes=identity.minvs_image(*station, token="", model=MODEL),
        )
        esp = runtime.EspEmu(
            os.environ["ESP_EMU"],
            flash,
            efuse,
            build / f"{APP}.elf",
            ble_controller=[
                sys.executable,
                "-B",
                "-m",
                "sim.rvc.owner_ble",
                str(result),
            ],
        )
        esp.command.extend(["--wifi-fw-ap-password", ""])
        if sys.platform == "darwin":
            esp.command[:0] = ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]
        label = "saved" if configured else "unowned"
        try:
            with esp:
                for _ in range(48):
                    esp.advance(250)
                    esp.recv()  # Drain the MCU UART without attaching any peer.
        except (OSError, RuntimeError) as error:
            # The runtime may include raw guest output in the exception.
            print(label, "emulator failed", type(error).__name__)
            return False
        hci = result.read_text(encoding="ascii").splitlines() if result.exists() else []
        verdict = checks(bytes(esp.console), hci, configured)
        print(label, verdict, hci, flush=True)
        if not all(verdict.values()):
            rows, errors = diagnostics(bytes(esp.console))
            events = AP_EVENT.findall(console_messages(bytes(esp.console)))
            print(label, "AP events", events, "errors", errors, "markers", rows)
        return all(verdict.values())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    args = parser.parse_args()
    outcomes = [run(args.build, saved) for saved in (False, True)]
    return 0 if all(outcomes) else 1


if __name__ == "__main__":
    sys.exit(main())
