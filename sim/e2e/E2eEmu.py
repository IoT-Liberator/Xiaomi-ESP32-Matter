"""Robot library of e2e_emu.robot: the real ESP32 image in esp-emu, joined to the simulated MCU.

Same arrangement as E2eUpdate.py (the MCU is the Renode machine, its USART1 is a Renode socket
terminal, this library is the wire and the clock), but the ESP32's side is not a host process built
from the firmware's sources: it is the firmware image itself, running in Espressif's esp-emu
(sim/e2e/README.md).

  * UART: the MCU's USART1 bytes go to esp-emu's UART1 (`--uart1-tcp`, which esp-emu serves) and the
    other way round.
  * Clock: this library holds esp-emu's clock through the co-simulation socket (`--cosim-tcp`,
    `time_claim`): every step of virtual time is `emulation RunFor` on the MCU and a `time_grant` of
    the same length on the ESP32, so neither side runs ahead of the other.
  * Network: user-mode. `restrict=yes` stops connections to the outside, and `dns=127.0.0.1`
    directs lookups to loopback. Download tests omit restrict to reach the gateway. The
    one UDP forward is MIIO LAN to 127.0.0.1; the MCU image is served from the host's loopback,
    which is the emulated gateway.
  * What the ESP32 does is read from its log (the console, UART0) and from MIIO LAN. The status the
    host process printed is not there: conditions use `esp` (the log so far), `sent`, `polls`, and the
    MCU's memory and flash, as in E2eUpdate.
"""
import collections
import functools
import http.server
import os
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

from robot.api import logger

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
MCU_ROOT = Path(os.environ.get('MCU_ROOT', REPO.parent / 'Xiaomi-STM32-Embassy'))
sys.path.insert(0, str(REPO / 'tools'))
sys.path.insert(0, str(REPO))
sys.path.insert(0, str(MCU_ROOT / 'sim/renode/tests'))
from E2eUpdate import E2eUpdate, QUANTUM_MS, TRANSFER_QUANTUM_MS  # noqa: E402

from sim.e2e.emu import identity  # noqa: E402
from sim.e2e.emu.runtime import EspEmu, _free_port  # noqa: E402
import miio_lan  # noqa: E402

# The unit remembers 64 request ids for 120 s (main/xiaomi_policy.h, MIIO_REPLAY_SLOTS): a job is read at most
# every 5 s of virtual time, so a long one stays well inside it.
POLL_MS = 5000


class E2eEmu(E2eUpdate):
    ROBOT_LIBRARY_SCOPE = 'TEST'

    def __init__(self):
        super().__init__()
        self.esp = self.http = None
        self.heard = bytearray()   # what the ESP32 has sent on UART1 since the last mark
        self.miio_port = None
        self.http_port = None
        self.http_requests = []

    # ------------------------------------------------------------------ set-up
    def start_esp_emu(self, esp_emu, flash, efuse, elf, log=None, download=False):
        """Starts the ESP32 image of `flash` (a 4 MB image, sim/e2e/emu/unit.py make-flash), holds its
        clock, and waits for its UART1 to be connected. A directory of this test is served over HTTP on
        the host's loopback, where the firmware finds it at 10.0.2.1 (see `serve`). `download`: the firmware may open connections to the emulated gateway, which is the host's loopback
        and where the image is served. Other tests use `restrict=yes`."""
        self.miio_port = _free_port(socket.SOCK_DGRAM)
        self.esp = EspEmu(esp_emu, flash, efuse, elf, log=log, miio_port=self.miio_port, download=download)
        self.esp.start()
        self.trace = collections.deque(maxlen=400)
        self.download = download
        if not download:
            return
        self.serve_dir = Path(self.scratch.name) / 'serve'
        self.serve_dir.mkdir()

        requests = self.http_requests = []

        class Quiet(http.server.SimpleHTTPRequestHandler):
            def log_message(self, fmt, *args):
                requests.append(fmt % args)

        self.http = http.server.ThreadingHTTPServer(
            ('127.0.0.1', 0), functools.partial(Quiet, directory=str(self.serve_dir)))
        self.http_port = self.http.server_address[1]
        threading.Thread(target=self.http.serve_forever, daemon=True).start()

    def esp32_restarts(self):
        """Power cut or restart of the ESP32: its RAM is gone, its flash is not."""
        logger.info('ESP32 reset at %.3f s: %s' % (self.now_ms / 1000, self.esp.reset()))

    def image_signed_with_another_key(self, unsigned_slot):
        """The MCU image of this build, signed with a key the ESP32 image does not trust (drawn now, thrown away
        with the test). Returns the path."""
        directory = Path(self.scratch.name)
        key, signed = directory / 'other.pem', directory / 'other.signed.slot.bin'
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', str(key)],
                       check=True, stderr=subprocess.DEVNULL)
        subprocess.run([sys.executable, str(REPO / 'tools/sign-mcu-image.py'), 'sign', '--key', str(key),
                        '--version', '0.0.0+2', str(unsigned_slot), str(signed)], check=True, stdout=subprocess.DEVNULL)
        key.unlink()
        return str(signed)

    def serve(self, path, name=None):
        """Puts a file where the firmware can fetch it; returns its URL (the emulated gateway is the host's
        loopback) and its SHA-256, which is what a request to the unit names."""
        import hashlib
        data = Path(path).read_bytes()
        name = name or Path(path).name
        (self.serve_dir / name).write_bytes(data)
        return 'http://10.0.2.1:%d/%s' % (self.http_port, name), hashlib.sha256(data).hexdigest()

    def stop_esp_emu(self):
        if self.esp:
            self.esp.close()
        if self.http:
            self.http.shutdown()
            self.http.server_close()
        self.stop_esp32_side()

    def stop_esp32_side(self):
        # E2eUpdate's own ending: the report, the UART terminal, the scratch directory (no host process here).
        self.host = None
        super().stop_esp32_side()

    # ------------------------------------------------------------------ the wire and the clock
    def _quantum(self, ms=None):
        if ms is None:
            ms = TRANSFER_QUANTUM_MS if self.flowing else QUANTUM_MS
        self._renode('emulation RunFor "%.6f"' % (ms / 1000), quiet=True)
        self.now_ms += ms
        started = time.perf_counter()
        received = self._from_mcu()
        self._spent('wire', started)
        self.sent += received
        if received:
            self.trace.append((self.now_ms, 'MCU', received))
            self.esp.send(received)
        started = time.perf_counter()
        self.esp.advance(ms)
        self._spent('esp32', started)
        answer = self.esp.recv()
        self.heard += answer
        if answer:
            self.trace.append((self.now_ms, 'ESP', answer))
            self.link.sendall(answer)
        self.flowing = bool(received) and bool(answer)

    def _namespace(self):
        return dict(
            sent=bytes(self.sent), heard=bytes(self.heard), polls=bytes(self.sent).count(b'get_down\r'),
            esp=bytes(self.esp.console).decode(errors='replace'), now=self.now_ms,
            word=self.mcu_word, byte=self.mcu_byte, slot=self.slot_holds, trapped=self.trapped)

    def mark(self):
        self.sent.clear()
        self.heard.clear()

    def state_should_be(self, condition):
        if not eval(condition, {}, self._namespace()):
            raise AssertionError('%s does not hold; the MCU last sent %r; the ESP32 last sent %r; its log ends:\n%s'
                                 % (condition, bytes(self.sent[-160:]), bytes(self.heard[-160:]),
                                    bytes(self.esp.console[-1500:]).decode(errors='replace')))

    def run_until(self, condition, limit_ms, quantum_ms=None):
        quantum = None if quantum_ms is None else float(quantum_ms)
        end = self.now_ms + float(limit_ms)
        while self.now_ms < end:
            self._quantum(quantum)
            if eval(condition, {}, self._namespace()):
                logger.info('%s after %.1f s' % (condition, self.now_ms / 1000))
                return
        raise AssertionError('not reached within %s ms: %s; the MCU last sent %r; the ESP32 last sent %r; '
                             'its log ends:\n%s' % (limit_ms, condition, bytes(self.sent[-64:]),
                                                    bytes(self.heard[-64:]),
                                                    bytes(self.esp.console[-1500:]).decode(errors='replace')))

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
                unit = miio_lan.Unit('127.0.0.1', bytes.fromhex(identity.SYNTHETIC_TOKEN),
                                     port=self.miio_port, timeout=1.5)
                while not stop.is_set():
                    try:
                        unit.hello()
                        break
                    except miio_lan.MiioError:
                        continue
                if stop.is_set():
                    return
                if method == 'hello':
                    outcome['result'] = unit.device_id
                    return
                unit.socket.settimeout(60)
                outcome['result'] = unit.call(method, params)
            except Exception as error:  # noqa: BLE001  (handed to the test thread)
                outcome['error'] = error
            finally:
                if unit is not None:
                    unit.close()

        thread = threading.Thread(target=ask, daemon=True)
        thread.start()
        end = self.now_ms + float(limit_ms)
        started = self.now_ms
        while thread.is_alive() and self.now_ms < end:
            self._quantum(QUANTUM_MS)
        stop.set()
        thread.join(timeout=5)
        if 'error' in outcome:
            raise AssertionError('MIIO LAN %s: %r' % (method, outcome['error']))
        assert 'result' in outcome, 'MIIO LAN %s: no answer within %s ms of virtual time; the ESP32 log ends:\n%s' % (
            method, limit_ms, bytes(self.esp.console[-1500:]).decode(errors='replace'))
        logger.info('MIIO LAN %s answered after %.1f s of virtual time' % (method, (self.now_ms - started) / 1000))
        return outcome['result']

    def miio_ota_job_should_finish(self, limit_ms=300000):
        """Reads `miIO.get_ota_state` every five seconds of virtual time until the job is over; returns the final
        state. `failed` raises, with what `mcu.get_update` says."""
        end = self.now_ms + float(limit_ms)
        while self.now_ms < end:
            state = self.miio_call('miIO.get_ota_state')
            state = state[0] if isinstance(state, list) else state
            if state not in ('downloading', 'installing'):
                if state == 'failed':
                    raise AssertionError('the update job failed: %s; the host served %s' % (
                        self.miio_call('mcu.get_update'), self.http_requests))
                return state
            self.run_ms(POLL_MS)
        raise AssertionError('the update job did not finish within %s ms' % limit_ms)

    def esp_log_should_not_mention(self, text):
        assert text not in bytes(self.esp.console).decode(errors='replace'), 'the ESP32 log mentions %r' % text

    def check_emulated_network(self):
        """Report the configured user network and the requests seen by our HTTP server.
        The emulator log is not a trace of every successful connection."""
        text = self.esp.console.decode(errors='replace')
        restrict = 'false' if self.download else 'true'
        expected = 'DNS forwarder upstream [127.0.0.1:53], restrict=' + restrict
        assert expected in text, 'user-net did not report ' + expected
        logger.info('%s. Local HTTP requests: %s' % (expected, self.http_requests))

    def mcu_job_should_end_with(self, result, limit_ms=300000):
        """Until `mcu.get_update` reports `result` (docs/MIIO_LAN.md has the table) for a job that is over."""
        end = self.now_ms + float(limit_ms)
        while self.now_ms < end:
            status = self.miio_call('mcu.get_update')
            if status.get('state') in ('idle', 'failed') and status.get('result') == int(result):
                return status
            self.run_ms(POLL_MS)
        raise AssertionError('the MCU job did not end with result %s within %s ms: %s' % (result, limit_ms, status))

    def mcu_update_should_be_confirmed(self, limit_ms=600000, boot=4):
        """Reads `mcu.get_update` every five seconds of virtual time until the job is done and the ESP32 has
        drawn its conclusion about what runs: `boot` 4, this project's firmware reporting the length, CRC and
        version it was sent; 3, a firmware that answers and reports nothing (the stock one, on the way back)."""
        end = self.now_ms + float(limit_ms)
        while self.now_ms < end:
            status = self.miio_call('mcu.get_update')
            if status.get('state') == 'idle' and status.get('result') == 0 and status.get('boot') == int(boot):
                return status
            # `result` of the previous job stays in the answer while the next one runs; only `failed` ends this one.
            assert status.get('state') != 'failed', \
                'the MCU update failed at %.0f ms: %s; the flag byte is %#x; the last exchanges on the UART:\n%s' % (
                    self.now_ms, status, self.mcu_byte(0x08008000), '\n'.join('%8.0f ms %s %r' % (t, who, bytes(b[:120])) for t, who, b in list(self.trace)[-40:]))
            self.run_ms(POLL_MS)
        raise AssertionError('the MCU update was not confirmed within %s ms: %s' % (limit_ms, status))
