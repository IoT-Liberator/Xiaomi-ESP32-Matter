"""Observe the MJSTG1's legacy advertising at Bumble's virtual HCI boundary."""

import asyncio
from pathlib import Path
import sys

# Keep these expectations independent of the product headers.
NAME = b"Mi Robot Vacuum-Mop Essential"
COMPLETE_NAME = bytes((len(NAME) + 1, 0x09)) + NAME


def matter_service(data):
    """Match Service Data with the Matter UUID in a length-prefixed AD element."""
    pos = 0
    while pos < len(data):
        size = data[pos]
        end = pos + 1 + size
        if not size or end > len(data):
            break
        # Type, 16-bit UUID (little-endian), then the Matter identification data.
        if size >= 11 and data[pos + 1 : pos + 4] == b"\x16\xf6\xff":
            return True
        pos = end
    return False


def advertising_verdict(data, response):
    service = matter_service(data)
    name = response == COMPLETE_NAME
    return f"service={int(service)} name={int(name)}"


def main(result):
    # The host-only tests run before the Bumble environment is installed.
    from sim.e2e.emu import ble_controller

    class Observer(ble_controller.Controller):
        def on_hci_le_set_advertising_enable_command(self, command):
            reply = super().on_hci_le_set_advertising_enable_command(command)
            if command.advertising_enable and reply.status == 0:
                # Check the two payloads *together* when advertising starts.
                # Only verdicts leave the controller, never raw packets.
                adv = self.le_legacy_advertiser
                verdict = advertising_verdict(
                    adv.advertising_data, adv.scan_response_data
                )
                with result.open("a", encoding="ascii") as output:
                    print(verdict, file=output)
            return reply

    asyncio.run(ble_controller.main(0, controller_class=Observer))


if __name__ == "__main__":
    main(Path(sys.argv[1]))
