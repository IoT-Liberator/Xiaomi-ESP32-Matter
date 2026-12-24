"""Small MIIO controller peer for ESP32 tests. No network, motor or time driver.

Keep the test oracle independent of ESP32 constants. See the pinned Embassy
repository's docs/LINK_SERVICE.md, docs/MIIO_PARITY.md and profiles/src/wire.rs.
"""

from collections import deque
from dataclasses import dataclass
import json


@dataclass(frozen=True)
class Product:
    model: str
    name: str
    ble: int | None
    favorite: tuple[int, int]
    levels: int


PRODUCTS = {
    "mb3": Product("zhimi.airpurifier.mb3", "Mi Air Purifier 3H", 1182, (10, 10), 15),
    "meb1": Product("zhimi.airp.meb1", "Xiaomi Purifier Elite", 7979, (14, 1), 15),
    "mb5": Product("zhimi.airp.mb5", "Xiaomi Smart Purifier 4", 5318, (9, 5), 12),
    "vb4": Product("zhimi.airp.vb4", "Xiaomi Purifier 4 Pro", 4589, (9, 5), 12),
    "za1": Product("zhimi.airpurifier.za1", "Smartmi Air Purifier", None, (10, 10), 15),
}


def application_name(profile, variant):
    """Select the supplied ESP firmware. Candidate runs use the actual OTA application."""
    if variant == "all":  # one image for the five models (docs/UNIFIED_IMAGE.md)
        return "airpurifier_matter"
    if profile == "mb3":
        return "airpurifier_3h_matter"
    suffix = {"sim": "sim", "candidate": "matter"}[variant]
    return f"airpurifier_{profile}_{suffix}"


def startup(profile, digits="0900"):
    product = PRODUCTS[profile]
    model = f"model {product.model}"
    version = f"mcu_version {digits}"
    ble = f"ble_config set {product.ble} {digits}"
    if profile == "mb3":
        return [model, ble, version]
    lines = ["echo off"] if profile == "meb1" else []
    return lines + [model, version] + ([ble] if product.ble else [])


class Peer:
    """One outstanding frame, 200 ms virtual poll cadence and typed MIIO replies."""

    def __init__(self, profile, curve=False):
        self.profile = profile
        self.product = PRODUCTS[profile]
        self.modern = profile in ("meb1", "mb5", "vb4")
        self.power = (2, 2) if profile == "mb3" else (2, 1)
        self.fault = (2, 1) if profile == "mb3" else (2, 2)
        self.mode = (2, 4) if self.modern else (2, 5)
        self.pm = (3, 4) if self.modern else (3, 6)
        self.lock = (8, 1) if self.modern else (7, 1)
        self.buzzer = (6, 1) if self.modern else (5, 1)
        self.light = (13, 2) if self.modern else (6, 1)
        self.manual = (2, 5) if self.modern else (2, 4)
        self.values = {
            self.power: False,
            self.fault: 0,
            self.mode: 0,
            self.product.favorite: 4,
            self.pm: 23,
            (3, 1) if self.modern else (3, 7): 47,
            (3, 7) if self.modern else (3, 8): 22.5,
            self.buzzer: True,
            self.lock: False,
            self.light: 1,
        }
        self.writes = {
            self.power: bool,
            self.mode: range(3 if profile == "za1" else 4),
            self.product.favorite: range(self.product.levels),
            self.buzzer: bool,
            self.lock: bool,
            self.light: range(3),
        }
        self.aliases = {}
        if profile != "za1":
            self.values[self.manual] = 1
            self.writes[self.manual] = range(1, 4)
        if profile == "mb3":
            self.values.update(
                {
                    (4, 3): 73,
                    (4, 5): 93,
                    (10, 8): 0,
                    (10, 9): 0,
                    (15, 5): False,
                    (15, 6): 0,
                    (15, 12): 0,
                }
            )
            self.writes[13, 9] = range(65535)
        elif profile == "za1":
            self.values.update({(10, 11): 0, (3, 1): 72, (15, 13): True, (16, 1): 1})
            self.writes.update({(15, 13): bool, (16, 1): range(1, 3)})
        else:
            units = (15, 1) if profile == "meb1" else (14, 1)
            self.values.update({(9, 1): 0, (2, 6): False, units: 1})
            self.writes.update({(2, 6): bool, units: range(1, 3)})
            if profile in ("meb1", "vb4"):
                self.values.update({(3, 8): 37, (3, 9): 3})
            if profile == "meb1":
                self.values[2, 7] = False
                self.writes[2, 7] = bool
            else:
                self.values.update({(9, 4): 0, (9, 6): False})
                self.aliases[9, 9] = self.manual
                if profile == "vb4":
                    self.aliases[15, 1] = self.product.favorite

        self.extension = {
            (91, 1): 1,
            (91, 2): 97,
            (91, 3): 0,
            (91, 5): "0.9.0+00000000",
        }
        self.curves = {}
        if curve:  # what the MCU publishes decides, not the model
            self.extension[91, 2] |= 2
            self.extension[91, 30] = "0,0,1,0,0,0,100,0,5,0,100,0,5,-,0,0"
        self.filters = {(4, 1), (4, 3)} if self.modern else {(4, 3), (4, 5)}
        self.start = deque(startup(profile))
        self.buffer = bytearray()
        self.pending = None
        self.next_poll = 0
        self.dirty = True
        self.announced = self.reports = self.gets = self.sets = self.actions = 0
        self.read_ids = set()
        self.written = set()

    def _set(self, key, value):
        if key in ((91, 20), (91, 21)):
            return 0 if type(value) is (str if key[1] == 20 else int) else -4005
        if key == (91, 31) and (91, 30) in self.extension:
            which, *values = value.split(",")
            fields = self.extension[91, 30].split(",")
            fields[5 + 4 * int(which) : 9 + 4 * int(which)] = values
            self.extension[91, 30] = ",".join(fields)
            self.curves[int(which)] = values
            return 0
        choices = self.writes.get(key)
        if choices is None:
            return -4002 if key in self.values or key in self.filters else -4003
        valid = (
            type(value) is bool
            if choices is bool
            else type(value) is int and value in choices
        )
        if not valid:
            return -4005
        self.values[key] = value
        self.written.add(key)
        self.dirty = True
        return 0

    def command(self, line):
        if line == "down none" or line.startswith("down MIIO_net_change "):
            return None
        if line == "down MIIO_mcu_version_req":
            return "mcu_version 0900"
        if line == "down MIIO_model_req":
            return f"model {self.product.model}"
        prefix, op, *items = line.split()
        if prefix != "down":
            raise ValueError("unexpected UART direction")
        if op == "action" and len(items) == 2:
            self.actions += 1
            toggle = (2, 1) if self.modern else (8, 1)
            key = tuple(map(int, items))
            code = -4003
            if key == toggle and self.profile != "za1":
                code = self._set(self.power, not self.values[self.power])
            return f"result {items[0]} {items[1]} {code}"
        if op not in ("get_properties", "set_properties"):
            raise ValueError("unrecognized MIIO command")
        write = op == "set_properties"
        # Pairing strings may contain spaces. Never log or retain their contents.
        if write and items[:2] == ["91", "20"]:
            items = line.split(maxsplit=4)[2:]
        step = 3 if write else 2
        if not items or len(items) % step or len(items) > 32 * step:
            raise ValueError("bad MIIO batch")
        self.sets += int(write)
        self.gets += int(not write)
        reply = ["result"]
        for pos in range(0, len(items), step):
            address = int(items[pos]), int(items[pos + 1])
            key = self.aliases.get(address, address)
            reply.extend(items[pos : pos + 2])
            if write:
                reply.append(str(self._set(key, json.loads(items[pos + 2]))))
            else:
                self.read_ids.add(address)
                source = self.extension if key[0] == 91 else self.values
                if key in source:
                    reply.extend(("0", json.dumps(source[key])))
                elif key in self.filters or key[0] == 91:
                    reply.append("-4004")
                else:
                    raise ValueError(f"unmapped read {address}")
        return " ".join(reply)

    def report(self):
        # Smartmi supports explicit reads of Favorite, but does not notify it.
        items = [
            f"{s} {p} {json.dumps(value)}"
            for (s, p), value in self.values.items()
            if (s, p) != (13, 9)
            and not (self.profile == "za1" and (s, p) == self.product.favorite)
        ]
        return "properties_changed " + " ".join(items)

    def tick(self, now_ms):
        if self.pending:
            if now_ms - self.sent_ms > 1000:
                raise TimeoutError("UART timeout during " + self.pending)
            return b""
        if self.start:
            command = self.start.popleft()
            self.pending = "startup"
        elif self.dirty:
            command = self.report()
            self.dirty = False
            self.pending = "report"
        elif now_ms >= self.next_poll:
            command = "get_down"
            self.next_poll = now_ms + 200
            self.pending = "poll"
        else:
            return b""
        self.sent_ms = now_ms
        return (command + "\r").encode("ascii")

    def feed(self, chunk, now_ms):
        self.buffer.extend(chunk)
        if b"\r" not in self.buffer:
            return b""
        frame, _, self.buffer = self.buffer.partition(b"\r")
        if self.buffer or len(frame) > 511 or any(not 32 <= c <= 126 for c in frame):
            raise ValueError("unexpected UART framing")
        line = frame.decode("ascii")
        if self.pending == "poll":
            response = self.command(line)
            if response:
                self.pending = "result"
                self.sent_ms = now_ms
                return (response + "\r").encode("ascii")
        elif not self.pending or line != "ok":
            raise ValueError(f"unexpected UART ACK during {self.pending}")
        else:
            self.announced += int(self.pending == "startup")
            self.reports += int(self.pending == "report")
        self.pending = None
        return b""
