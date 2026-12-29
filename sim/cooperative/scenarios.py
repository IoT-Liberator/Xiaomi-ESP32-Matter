"""ESP32 C session(s) talking to independently clocked CortexSim controllers."""

import ctypes as c
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

BUILD = Path(os.environ["AIR_BUILD"])
MCU = BUILD / "source/mcu/target"
CONTROLLER = BUILD / "source/sim/cortexsim/target/release/examples/companion"
VALID = 1


def radio(directory):
    # A distinct library instance gives each purifier its own firmware globals.
    lib = c.CDLL(shutil.copy(BUILD / "air.so", directory))
    byte, word, ms = c.c_uint8, c.c_uint16, c.c_uint32

    def declare(function, result, *args):
        function.restype = result
        function.argtypes = args

    declare(lib.radio_start, None, c.c_bool)
    declare(lib.radio_receive, c.c_char_p, c.c_char_p, ms)
    declare(lib.radio_local, c.c_int)
    declare(lib.radio_request_services, None)
    declare(lib.radio_diagnostics_received, c.c_bool)
    declare(lib.miot_uart_test_time, None, ms)
    declare(lib.mcu_link_poll, c.c_bool)
    declare(lib.mcu_link_set_power, c.c_bool, c.c_bool)
    declare(lib.air_bridge_bind, None, byte, byte, c.c_char_p, c.c_size_t)
    declare(lib.air_bridge_unbind, None, byte)
    declare(lib.air_bridge_participate, c.c_bool, c.c_bool)
    declare(lib.air_bridge_present, c.c_bool, byte, byte)
    declare(lib.air_bridge_report, None, byte, byte, c.c_int, word, ms, ms)
    declare(lib.air_pair, None, byte, word, word, ms, ms)
    return lib


class Purifier:
    def __init__(self, check, model):
        self.check = check
        self.model = model
        env = dict(
            os.environ,
            SIM_BOARD=model,
            SIM_FILE=str(MCU / f"pack/{model}.bin"),
            SIM_ELF=str(MCU / model / "thumbv7em-none-eabihf/release/purifier"),
        )
        self.board = subprocess.Popen(
            [CONTROLLER], env=env, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE
        )
        self.check.addCleanup(self.close)
        self.start_radio()
        self.check.assertEqual(self.exchange(), "boot")
        self.negotiate()
        # Explicit test setup. External participation never writes power.
        if self.model == "vb4":
            self.check.assertTrue(self.air.mcu_link_set_power(True))
            self.advance(4500)
        self.check.assertTrue(self.air.mcu_link_poll())
        self.advance(1200)

    def start_radio(self):
        directory = tempfile.TemporaryDirectory(dir=BUILD)
        self.check.addCleanup(directory.cleanup)
        self.air = radio(directory.name)
        self.air.radio_start(self.model == "vb4")
        self.sent = []
        self.send_times = []
        self.lose = None
        self.prefix = None

    def negotiate(self):
        lines = self.advance(5800)
        self.check.assertIn("down get_properties 91 1", lines)
        self.check.assertTrue(any(x.startswith("down get_properties 91 2 ") for x in lines))
        self.check.assertIn("down get_properties 91 50", lines)
        self.check.assertIn("down air_get 91 58", lines)
        self.check.assertEqual(self.page(58)[8:10], bytes([1, 0]), "opt-in was not explicit")

    def close(self):
        if self.board.stdin.closed:
            return
        self.board.stdin.close()
        self.board.stdout.close()
        self.check.assertEqual(self.board.wait(), 0, self.model)

    def receive(self, line):
        if self.lose and line.startswith(f"result 91 {self.lose} "):
            self.lose = None
            return ""
        response = self.air.radio_receive((line + "\r").encode(), self.now)
        if response:
            self.check.assertTrue(response.endswith(b"\r"))
        reply = response.removesuffix(b"\r").decode()
        if line.startswith("result 91 5"):
            self.check.assertEqual(reply, "ok", line)
        if reply.startswith("down ") and reply != "down none":
            self.check.assertEqual(line, "get_down")
            self.sent.append(reply)
            self.send_times.append(self.now)
            if reply.startswith("down air_set "):
                self.prefix = bytes.fromhex(reply.split('"')[1])[:8]
        return reply

    def exchange(self, line=None):
        if line:
            print(line, file=self.board.stdin, flush=True)
        for response in self.board.stdout:
            now, body = response.rstrip().split(" ", 1)
            self.now = int(now)
            if not body.startswith("rx "):
                self.air.miot_uart_test_time(self.now)
                return body
            print(self.receive(body[3:]), file=self.board.stdin, flush=True)
        self.check.fail("CortexSim stopped")

    def advance(self, duration, lose=None):
        first = len(self.sent)
        self.lose = lose
        self.exchange(f"run {duration}")
        self.check.assertIsNone(self.lose, "requested loss was never exercised")
        return self.sent[first:]

    def page(self, piid):
        response = self.exchange(f"read {piid}")
        prefix = f'result 91 {piid} 0 "'
        self.check.assertTrue(response.startswith(prefix) and response.endswith('"'), response)
        payload = bytes.fromhex(response[len(prefix) : -1])
        self.check.assertEqual(payload[:8], self.prefix, "private read cursor")
        return payload

    def effective(self):
        return struct.unpack("<BBHi", self.page(55)[8:])

    def demand(self):
        return struct.unpack("<BHBH", self.page(56)[8:])

    def bind(self, slot, channels, name):
        self.air.air_bridge_bind(slot, channels, name, len(name))

    def local(self):
        reading = self.air.radio_local()
        self.check.assertEqual(reading, int(self.exchange("local")))
        return reading

    def wait_until(self, deadline):
        self.check.assertLess(self.now, deadline)
        self.exchange(f"run {deadline - self.now}")

    def room(self, alp_ttl, peer_ttl, fine=20):
        self.bind(0, 0x31, b"ALPSTUGA")
        self.bind(1, 0x05, b"4 Pro")
        self.air.air_bridge_report(0, 0, VALID, 34, self.now, alp_ttl)
        # Only the synthetic producer vouches for physical PM10 and sample identity.
        self.air.air_pair(1, fine, 80, self.now, peer_ttl)
        self.check.assertTrue(self.air.air_bridge_participate(True))
        start = self.now
        first = len(self.sent)
        sent = self.advance(3400)
        self.check.assertEqual(
            [int(line.split()[3]) for line in sent if "air_set" in line], [51, 51, 52, 52, 57]
        )
        for line, dispatched in zip(sent, self.send_times[first:], strict=True):
            if "air_set 91 52 " in line:
                data = bytes.fromhex(line.split('"')[1])
                source, _, age, remaining = struct.unpack_from("<HHII", data, 8)
                self.check.assertEqual(age, dispatched - start)
                self.check.assertGreater(age, 0)
                self.check.assertEqual(age + remaining, {1: alp_ttl, 2: peer_ttl}[source])
        self.check.assertFalse(any("set_properties" in line for line in sent))
        self.check.assertEqual(self.effective(), (0, 1, 1, 34))
        self.check.assertEqual(self.demand()[:3], (1, 2, 6))
        self.check.assertEqual(self.local(), 12)
        return start


class CooperativeAuto(unittest.TestCase):
    def test_pair_expires_first_then_both_return_and_the_radio_restarts(self):
        h = Purifier(self, "mb3")
        start = h.room(16000, 8000)
        self.assertTrue(h.air.air_bridge_present(1, 0))
        h.advance(850)
        self.assertEqual(h.exchange("compare"), "ok")
        self.assertTrue(h.air.air_bridge_present(0, 0))
        h.advance(850)
        h.wait_until(start + 8200)
        self.assertEqual(h.effective(), (0, 1, 1, 34))
        self.assertEqual(h.demand()[:3], (1, 1, 0))
        h.wait_until(start + 16200)
        self.assertEqual(h.effective(), (0, 1, 0, 12))

        h.air.air_bridge_report(0, 0, VALID, 34, h.now, 60000)
        h.air.air_pair(1, 20, 80, h.now, 60000)
        sent = h.advance(7000, lose=52)
        self.assertEqual(sent[1], "down air_get 91 58")
        self.assertEqual(h.effective(), (0, 1, 1, 34))
        # Advance the private cursor only at the end of the session. This
        # test observer owns the last transaction until the disconnect.
        session, txn = struct.unpack_from("<II", h.page(58))
        select = struct.pack("<IIBBB", session, txn + 1, 3, 0, 6).hex()
        self.assertEqual(h.exchange(f"coarse {select}"), "result 91 53 0")
        h.prefix = bytes.fromhex(select)[:8]
        self.assertEqual(h.effective(), (6, 1, 2, 39))
        h.exchange("disconnect")
        h.start_radio()
        h.negotiate()
        self.assertEqual(struct.unpack_from("<I", h.page(58))[0], session + 1)
        self.assertEqual(h.effective(), (0, 1, 0, 12))

    def test_radio_lost_with_unconfirmed_measurement(self):
        h = Purifier(self, "mb3")
        h.room(60000, 60000)
        session = struct.unpack_from("<I", h.page(58))[0]
        h.air.air_bridge_report(0, 0, VALID, 150, h.now, 60000)
        # The MCU applies this value but the radio loses the result. Cut the
        # link before the four-second timeout can resolve the transaction.
        commands = h.advance(900, lose=52)
        self.assertEqual(len(commands), 1)
        self.assertIn("air_set 91 52", commands[0])
        h.exchange("disconnect")
        h.start_radio()
        h.negotiate()
        self.assertEqual(struct.unpack_from("<I", h.page(58))[0], session + 1)
        self.assertEqual(h.effective(), (0, 1, 0, 12))

    def test_two_purifiers_lose_the_common_maximum(self):
        h = Purifier(self, "mb3")
        pro = Purifier(self, "vb4")
        self.assertEqual((h.local(), pro.local()), (12, 20))
        self.assertEqual(pro.exchange("word 11"), "80")
        self.assertEqual(pro.exchange("word 15"), "39")
        start_h = h.room(8000, 20000, pro.local())
        pro.bind(0, 0x31, b"ALPSTUGA")
        pro.bind(1, 1, b"3H")
        start_pro = pro.now
        pro.air.air_bridge_report(0, 0, VALID, 34, start_pro, 8000)
        pro.air.air_bridge_report(1, 0, VALID, h.local(), start_pro, 20000)
        self.assertTrue(pro.air.air_bridge_participate(True))
        pro.advance(3600)
        self.assertEqual(pro.effective(), (0, 1, 1, 34))
        pro_demand, h_demand = pro.demand(), h.demand()
        self.assertEqual(pro_demand[:3], (1, 0, 6), "local H44 index")
        self.assertEqual(h_demand[:3], (1, 2, 6), "external qualified pair")
        self.assertNotEqual(pro_demand[3], h_demand[3])
        print(f"Pre-ramp demand in RPM: 3H {h_demand[3]}, 4 Pro {pro_demand[3]}")
        self.assertEqual((h.local(), pro.local()), (12, 20))
        h.wait_until(start_h + 8200)
        pro.wait_until(start_pro + 8200)
        self.assertEqual(h.effective(), (0, 1, 2, 20))
        self.assertEqual(pro.effective(), (0, 1, 0, 20))
        self.assertEqual(h.demand()[:3], (1, 2, 6))
        pro.close()
        h.wait_until(start_h + 20200)
        self.assertEqual(h.effective(), (0, 1, 0, 12))

    def test_busy_uart_serves_controls_and_eight_six_channel_sources(self):
        h = Purifier(self, "mb3")
        start = h.now
        for slot in range(8):
            h.bind(slot, 0x3F, f"Birou {slot + 1}".encode())
            for channel, value in enumerate((70 + slot, 6, 100, 450, 230, 480)):
                h.air.air_bridge_report(slot, channel, VALID, value, start, 90000)
        self.assertTrue(h.air.air_bridge_participate(True))
        h.air.radio_request_services()
        first = len(h.sent)
        commands = h.advance(40000)
        self.assertTrue(h.air.radio_diagnostics_received())
        self.assertEqual(h.effective(), (0, 1, 8, 77))
        self.assertEqual(h.demand()[2], 0, "combined asynchronous channels")
        self.assertEqual(h.page(58)[12:], bytes(8), "MCU rejected a private write")
        for piid, count in [(51, 8), (52, 48), (57, 1)]:
            self.assertEqual(sum(f"air_set 91 {piid} " in cmd for cmd in commands), count)
        times = h.send_times[first:]
        services = ["get_properties 91 40", "set_properties 91 20", "set_properties 91 21"]
        for operation in services:
            indices = [i for i, line in enumerate(commands) if operation in line]
            self.assertTrue(indices, f"missing {operation}")
            index = indices[0]
            self.assertLess(index, len(commands) - 1)
            print(f"{operation}: dispatched after {times[index] - start} ms")
        print(f"8 sources, 48 observations, participation: {times[-1] - start} ms")

    def test_separate_reports_do_not_make_a_pair(self):
        h = Purifier(self, "mb3")
        h.bind(0, 5, b"4 Pro")
        h.air.air_bridge_report(0, 0, VALID, 20, h.now, 60000)
        h.air.air_bridge_report(0, 2, VALID, 80, h.now, 60000)
        self.assertTrue(h.air.air_bridge_participate(True))
        h.advance(2800)
        self.assertEqual(h.effective(), (0, 1, 1, 20))
        self.assertEqual(h.demand()[2], 0)
        h.air.air_pair(0, 20, 80, h.now, 60000)
        h.advance(850)
        self.assertEqual(h.demand()[:3], (1, 1, 6))
        h.air.air_bridge_report(0, 0, VALID, 21, h.now, 60000)
        h.advance(850)
        self.assertEqual(h.demand()[2], 0)
        h.air.air_bridge_unbind(0)
        h.advance(850)
        self.assertEqual(h.effective(), (0, 1, 0, 12))


if __name__ == "__main__":
    unittest.main()
