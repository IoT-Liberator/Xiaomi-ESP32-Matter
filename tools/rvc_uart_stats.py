"""Read numeric UART activity from a single enrolled MJSTG1 diagnostic build."""

import argparse
from contextlib import closing
from datetime import datetime
import getpass
import ipaddress
import json
import sys
import time

if __package__:
    from .miio_lan import MiioError, Unit
else:
    from miio_lan import MiioError, Unit

# Leave room for other requests in the shared LAN replay history.
INTERVAL_SECONDS = 3

FIELDS = (
    "rx_lines",
    "tx_lines",
    "polls",
    "reports",
    "events",
    "rx_errors",
    "fifo_overflow",
    "buffer_full",
    "parity_errors",
    "frame_errors",
    "breaks",
    "malformed",
    "abandoned",
    "refused",
    "readback_seen",
    "age_ms",
    "have",
    "queue_depth",
    "completions",
    "last_op",
    "last_outcome",
    "siid",
    "iid",
)


# Firmware up to 0.8.1 has no retained watchdog report.
WATCHDOG_FIELDS = ("reset_reason", "wdt_tasks", "wdt_age_ms", "wdt_timeout_ms")


def sample(device):
    data = device.call("rvc.get_uart_stats", [])
    if not isinstance(data, dict) or any(
        type(data.get(name)) is not int for name in FIELDS
    ):
        raise ValueError("Invalid UART statistics")
    fields = FIELDS
    if any(name in data for name in WATCHDOG_FIELDS):
        if any(type(data.get(name)) is not int for name in WATCHDOG_FIELDS):
            raise ValueError("Invalid watchdog report")
        fields += WATCHDOG_FIELDS
    return {name: data[name] for name in fields}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--address", type=ipaddress.IPv4Address, required=True)
    parser.add_argument(
        "--watch",
        action="store_true",
        help="one sample every three seconds until Ctrl-C",
    )
    args = parser.parse_args()
    if (
        args.address.is_multicast
        or args.address.is_unspecified
        or int(args.address) == 0xFFFFFFFF
    ):
        parser.error("Provide the IPv4 address of one enrolled device")
    if not sys.stdin.isatty():
        parser.error("The LAN token must be entered in an interactive terminal")
    try:
        key = bytes.fromhex(getpass.getpass("LAN token (hidden): "))
        if len(key) != 16:
            raise ValueError
        with closing(Unit(str(args.address), key)) as device:
            while True:
                data = sample(device)
                print(
                    json.dumps(
                        {"time": datetime.now().astimezone().isoformat(), **data}
                    ),
                    flush=True,
                )
                if not args.watch:
                    break
                time.sleep(INTERVAL_SECONDS)
    except KeyboardInterrupt:
        return 0
    except MiioError as error:
        print(
            "UART diagnostics unavailable"
            if error.code == -32601
            else "LAN request failed",
            file=sys.stderr,
        )
        return 1
    except (OSError, EOFError, ValueError):
        print(
            "Check the LAN connection, local input and diagnostic build",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
