"""An MCU joined to the real ESP32 image, running in Espressif's esp-emu (sim/e2e/emu/runtime.py).

  * UART: the MCU's bytes go to esp-emu's UART1 and the other way round.
  * Clock: this side holds esp-emu's clock through its co-simulation socket. Every step of virtual time on the
    MCU is followed by a grant of the same length to the ESP32.
  * Network: user-mode. `restrict=yes` stops connections to the outside, and `dns=127.0.0.1` directs lookups
    to loopback. Download tests omit restrict to reach the gateway. The one UDP forward is MIIO LAN to
    127.0.0.1; files are served from the host's loopback, which is the emulated gateway.
  * What the ESP32 does is read from its log (the console, UART0) and from MIIO LAN.
"""
import functools
import hashlib
import http.server
import json
from pathlib import Path
import socket
import sys
import threading
import time

from sim.cortexsim.lockstep import Lockstep, QUANTUM_MS, REPO

sys.path.insert(0, str(REPO / 'tools'))
from sim.e2e.emu import identity  # noqa: E402
from sim.e2e.emu.runtime import EspEmu, _free_port  # noqa: E402
import miio_lan  # noqa: E402

# The unit remembers 64 request ids for 120 s (main/xiaomi_policy.h, MIIO_REPLAY_SLOTS): a job is read at most
# every 5 s of virtual time, so a long one stays well inside it.
POLL_MS = 5000


class LanUnit(miio_lan.Unit):
    """Takes only the datagram that decrypts to the id of the request for its answer. Hellos are repeated on the
    host's clock, so on a slow host the unit answers them late too, any number of them. The request is sent once.
    What was not taken is named when no answer comes."""

    def exchange_text(self, packet):
        limit = self.socket.gettimeout()
        end = time.monotonic() + limit
        others = []
        self.socket.sendto(packet, self.peer)
        try:
            while (left := end - time.monotonic()) > 0:
                self.socket.settimeout(left)
                try:
                    answer, sender = self.socket.recvfrom(4096)
                except TimeoutError:
                    break
                if sender[0] != self.peer[0]:
                    continue
                try:
                    text = miio_lan.decode(self.token, self.device_id, answer)
                    if json.loads(text)['id'] == self.request_id:
                        return text
                    others.append(text)
                except (miio_lan.MiioError, ValueError, KeyError, TypeError) as error:
                    others.append('%d bytes %s (%s)' % (len(answer), answer[:32].hex(), error))
        finally:
            self.socket.settimeout(limit)
        raise miio_lan.MiioError('No answer to request %d; other datagrams: %s' % (self.request_id, others))


class EspSide(Lockstep):
    def __init__(self):
        super().__init__()
        self.esp = self.http = None
        self.heard = bytearray()   # what the ESP32 has sent on UART1 since the last mark
        self.miio_port = None
        self.http_requests = []
        self.download = False

    def start_esp_emu(self, esp_emu, flash, efuse, elf, log=None, download=False):
        """Starts the ESP32 image of `flash` (4 MB, sim/e2e/emu/unit.py make_flash) and holds its clock. The image
        is copied: the unit writes to its own. `download`: the firmware may open connections to the emulated
        gateway, where `serve` puts files. Other tests use `restrict=yes`."""
        copies = []
        for path in (flash, efuse):
            copies.append(Path(self.scratch.name) / ('unit-' + Path(path).name))
            copies[-1].write_bytes(Path(path).read_bytes())
        self.miio_port = _free_port(socket.SOCK_DGRAM)
        self.esp = EspEmu(esp_emu, *copies, elf, log=log, miio_port=self.miio_port, download=download)
        self.esp.start()
        self.download = download
        if not download:
            return
        self.serve_dir = Path(self.scratch.name) / 'serve'
        self.serve_dir.mkdir()
        requests = self.http_requests

        class Quiet(http.server.SimpleHTTPRequestHandler):
            def log_message(self, fmt, *args):
                requests.append(fmt % args)

        self.http = http.server.ThreadingHTTPServer(
            ('127.0.0.1', 0), functools.partial(Quiet, directory=str(self.serve_dir)))
        threading.Thread(target=self.http.serve_forever, daemon=True).start()

    def serve(self, path, name):
        """Puts a file where the firmware can fetch it; returns its URL (the emulated gateway is the host's
        loopback) and its SHA-256, which is what a request to the unit names."""
        content = Path(path).read_bytes()
        (self.serve_dir / name).write_bytes(content)
        return 'http://10.0.2.1:%d/%s' % (self.http.server_address[1], name), hashlib.sha256(content).hexdigest()

    def esp32_restarts(self):
        """Power cut or restart of the ESP32: its RAM is gone, its flash is not."""
        print('ESP32 reset at %.3f s: %s' % (self.now_ms / 1000, self.esp.reset()), flush=True)

    def close(self):
        try:
            if self.esp:
                self.esp.close()
            if self.http:
                self.http.shutdown()
                self.http.server_close()
        finally:
            self.esp = self.http = None
            super().close()

    # ------------------------------------------------------------------ the wire and the clock
    def exchange(self, ms, received):
        if received:
            self.esp.send(received)
        self.esp.advance(ms)
        answer = self.esp.recv()
        self.heard += answer
        return answer, bool(received and answer)

    def mark(self):
        super().mark()
        self.heard.clear()

    def names(self):
        values, lazy = super().names()
        lazy.update(heard=lambda: bytes(self.heard), esp=lambda: bytes(self.esp.console).decode(errors='replace'))
        return values, lazy

    def log_end(self):
        return bytes(self.esp.console[-1500:]).decode(errors='replace')

    def situation(self):
        return '%s; the ESP32 last sent %r; its log ends:\n%s' % (
            super().situation(), bytes(self.heard[-160:]), self.log_end())

    # ------------------------------------------------------------------ MIIO LAN, with the clock running
    def miio_call(self, method, params=None, limit_ms=120000):
        """One MIIO LAN request to the unit through the UDP forward, while virtual time runs. The hello is
        repeated until the unit answers (it has no station until it has associated); the request itself is
        sent once. The answer is returned; an error answer or none raises."""
        outcome = {}
        stop = threading.Event()

        def ask():
            unit = None
            try:
                unit = LanUnit('127.0.0.1', bytes.fromhex(identity.SYNTHETIC_TOKEN),
                               port=self.miio_port, timeout=1.5)
                while not stop.is_set():
                    try:
                        unit.hello()
                        break
                    except miio_lan.MiioError:
                        continue
                if stop.is_set():
                    return
                unit.socket.settimeout(60)
                outcome['result'] = unit.call(method, params)
            except Exception as error:  # noqa: BLE001  (handed to the test's thread)
                outcome['error'] = error
            finally:
                if unit is not None:
                    unit.close()

        thread = threading.Thread(target=ask, daemon=True)
        thread.start()
        end = self.now_ms + limit_ms
        while thread.is_alive() and self.now_ms < end:
            self.step(QUANTUM_MS)
        stop.set()
        thread.join(timeout=5)
        if 'error' in outcome:
            raise AssertionError('MIIO LAN %s: %r' % (method, outcome['error']))
        assert 'result' in outcome, 'MIIO LAN %s: no answer within %d ms of virtual time; the ESP32 log ends:\n%s' % (
            method, limit_ms, self.log_end())
        return outcome['result']

    def miio_ota_job_should_finish(self, limit_ms=300000):
        """Reads `miIO.get_ota_state` every five seconds of virtual time until the job is over; returns the final
        state. `failed` raises, with what `mcu.get_update` says."""
        end = self.now_ms + limit_ms
        while self.now_ms < end:
            state = self.miio_call('miIO.get_ota_state')
            state = state[0] if isinstance(state, list) else state
            if state == 'failed':
                raise AssertionError('the update job failed: %s; the host served %s' % (
                    self.miio_call('mcu.get_update'), self.http_requests))
            if state not in ('downloading', 'installing'):
                return state
            self.run_ms(POLL_MS)
        raise AssertionError('the update job did not finish within %d ms' % limit_ms)

    def check_emulated_network(self):
        """The configured user network, as the emulator reports it. Its log is not a trace of every connection."""
        restrict = 'false' if self.download else 'true'
        expected = 'DNS forwarder upstream [127.0.0.1:53], restrict=' + restrict
        assert expected in self.esp.console.decode(errors='replace'), 'user-net did not report ' + expected
        print('%s. Local HTTP requests: %s' % (expected, self.http_requests), flush=True)
