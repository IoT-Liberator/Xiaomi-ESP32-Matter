"""Synthetic Amicro state and CR-delimited MIIO frames for the robot ESP32."""

# Property values follow robot/main/rvc_model.c. All state is synthetic.
NAMES = {1: "Idle", 2: "Running", 3: "Paused", 4: "Error", 5: "Charging", 6: "SeekingCharger"}
STATE, FAULT, MODE, WATER, FAN, BATTERY, CHARGE, MOP = (
    (2, 1),
    (2, 2),
    (2, 4),
    (2, 5),
    (2, 6),
    (3, 1),
    (3, 2),
    (16, 1),
)
NOTIFIED = (STATE, FAULT, MODE, WATER, FAN, BATTERY, CHARGE, MOP)
ALARM, VOLUME, LANGUAGE, DND = (4, 1), (4, 2), (12, 1), (12, 2)
WRITABLE = {
    MODE: range(1, 4),
    WATER: range(1, 4),
    FAN: range(4),
    ALARM: range(2),
    VOLUME: range(101),
    LANGUAGE: range(9),
    DND: range(2),
}
REFUSED = -4003
# Same active transaction budget as MIOT_RPC_MS in main/miot_protocol.h.
RPC_SECONDS = 4.0


class Amicro:
    def __init__(self, *, battery=75, mop=False, idle=False, return_s=12, reject_mode=False):
        self.p = {
            STATE: 1 if idle else 5,
            FAULT: 0,
            MODE: 1,
            WATER: 2,
            FAN: 1,
            BATTERY: battery,
            CHARGE: 0 if idle else (2 if battery == 100 else 1),
            MOP: int(mop),
            # Additional properties are read back on demand. Keep totals and
            # consumable counters in their original MIoT units.
            ALARM: 1,
            VOLUME: 60,
            LANGUAGE: 0,
            DND: 0,
            (9, 1): 42,
            (9, 2): 53,
            (9, 3): 101230,
            (9, 4): 125060,
            (9, 5): 2410,
            (11, 1): 80,
            (11, 2): 14400,
            (14, 1): 70,
            (14, 2): 12600,
            (15, 1): 60,
            (15, 2): 5400,
        }
        self.return_s = return_s
        self.arrival = None
        self.reject_mode = reject_mode
        self.identifies = 0
        self.version_requests = 0
        self.buf = bytearray()
        self.dirty = True
        self.next_poll = 0
        self.awaiting_until = 0
        self.sent_result = False
        self.polls = self.gets = self.sets = self.actions = self.reports = self.acks = 0
        self.trace = lambda line: None

    def summary(self):
        p = self.p
        op = "Docked" if p[STATE] == 5 and p[CHARGE] == 2 else NAMES[p[STATE]]
        return (
            f"{op} mode={p[MODE]} fan={p[FAN]} water={p[WATER]} mop={p[MOP]} "
            f"battery={p[BATTERY]}% charging={p[CHARGE]} fault={p[FAULT]} identify={self.identifies}"
        )

    def change(self, status, charge=0, fault=0):
        self.p[STATE], self.p[CHARGE], self.p[FAULT] = status, charge, fault
        self.dirty = True
        self.arrival = None

    def _act(self, key, now):
        status = self.p[STATE]
        if key == (6, 1):
            self.identifies += 1
        elif key == (2, 1) and status != 4:
            self.change(2)
        elif key == (2, 2) and status in (2, 3):
            # Working assumption: 2.2 pauses a running task and ends a paused task.
            self.change(3 if status == 2 else 1)
        elif key == (13, 1) and status != 5:
            self.change(6)
            self.arrival = now + self.return_s
        elif key == (13, 2) and status == 6:
            self.change(3)
        else:
            return REFUSED
        return 0

    def command(self, line, now):
        """At most one result for a downstream command, without CR."""
        words = line.split()
        if len(words) < 4 or words[0] != "down":
            return None
        op, fields = words[1], words[2:]
        numbers = []
        for i, v in enumerate(fields):
            is_value = op == "set_properties" and i % 3 == 2
            if is_value and tuple(numbers[-2:]) in (ALARM, DND) and v in ("true", "false"):
                numbers.append(int(v == "true"))
            elif v.isascii() and v.isdecimal() and len(v) <= (10 if is_value else 5):
                numbers.append(int(v))
            else:
                return None
        if op == "action" and len(numbers) == 2:
            self.actions += 1
            code = self._act(tuple(numbers), now)
            return f"result {numbers[0]} {numbers[1]} {code}"
        if op not in ("get_properties", "set_properties"):
            return None
        write = op == "set_properties"
        stride = 3 if write else 2
        if len(numbers) % stride:
            return None
        out = ["result"]
        self.gets += int(not write)
        self.sets += int(write)
        for i in range(0, len(numbers), stride):
            key = tuple(numbers[i : i + 2])
            s, p = key
            out.extend((str(s), str(p)))
            if write:
                value = numbers[i + 2]
                if value not in WRITABLE.get(key, ()) or (self.reject_mode and key == MODE):
                    out.append(str(REFUSED))
                else:
                    self.p[key] = value
                    if key in NOTIFIED:
                        self.dirty = True
                    out.append("0")
            elif key in self.p:
                out.extend(("0", str(self.p[key])))
            else:
                out.append(str(REFUSED))
        return " ".join(out)

    def report(self):
        self.dirty = False
        self.reports += 1
        return "properties_changed " + " ".join(f"{s} {p} {self.p[s, p]}" for s, p in NOTIFIED)

    def _tx(self, text):
        self.trace("MCU > " + text)
        return text.encode("ascii") + b"\r"

    def feed(self, chunk, now):
        """Reassemble ASCII frames and report changes only after the result is acknowledged."""
        self.buf.extend(chunk)
        reply = bytearray()
        while b"\r" in self.buf:
            frame, _, self.buf = self.buf.partition(b"\r")
            try:
                line = frame.decode("ascii").strip()
            except UnicodeDecodeError:
                continue
            start = len(reply)
            if line in ("ok", "error") or line.startswith("down "):
                self.awaiting_until = 0
            if line == "ok":
                self.acks += 1
                self.trace("ESP > ok")
                if self.sent_result and self.dirty:
                    reply.extend(self._tx(self.report()))
                self.sent_result = False
            elif line == "down none" or line.startswith("down MIIO_net_change "):
                self.trace(
                    "ESP > " + ("down none" if line == "down none" else "down MIIO_net_change")
                )
                self.sent_result = False
                if self.dirty:
                    reply.extend(self._tx(self.report()))
            elif line == "down MIIO_mcu_version_req":
                # This unsolicited request belongs to the purifier's profile.
                self.version_requests += 1
                self.trace("ESP > down MIIO_mcu_version_req")
            elif line == "error":
                self.trace("ESP > error")
                self.sent_result = False
            else:
                result = self.command(line, now)
                if result:
                    self.trace("ESP > " + line)
                    self.sent_result = True
                    reply.extend(self._tx(result))
            # A delayed response may span multiple 500 ms poll periods. A
            # second get_down during an active result elicits an unrelated
            # error, which would then consume the result's acknowledgement.
            if len(reply) != start:
                self.awaiting_until = now + RPC_SECONDS
        return bytes(reply)

    def tick(self, now):
        """Poll at 500 ms intervals using the caller’s monotonic seconds."""
        if self.arrival is not None and now >= self.arrival:
            self.change(5, 2 if self.p[BATTERY] == 100 else 1)
        if now < self.next_poll or now < self.awaiting_until:
            return b""
        self.next_poll = now + 0.5
        self.awaiting_until = now + RPC_SECONDS
        self.polls += 1
        return self._tx("get_down")
