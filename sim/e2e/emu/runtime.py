"""One esp-emu process, with a passive BLE controller, a clock and a byte stream on UART1.

The caller supplies the MCU and decides when to advance the ESP32. No Robot Framework,
Renode, MIIO or MCU image is required here. See sim/e2e/README.md for an example.
"""
import importlib.util
import os
from pathlib import Path
import socket
import subprocess
import sys
import threading
import time


# Download tests need the emulator's gateway to reach a loopback HTTP server.
# Without restrict=yes, esp-emu also relays host mDNS. Keep the synthetic
# network off the Mac's LAN, even when actual hosts are advertising services.
_MAC_LOOPBACK = ('(version 1)(allow default)(deny network-bind (local udp "*:5353"))'
                 '(deny network-outbound (require-not (remote ip "localhost:*")))')


def _cosim():
    # Use the wire codec from the pinned emulator source without modifying the caller's import path.
    path = Path(os.environ['ESP_EMU_COSIM']) / 'wire.py'
    spec = importlib.util.spec_from_file_location('esp_emu_wire', path)
    wire = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(wire)
    return wire


def _free_port(kind=socket.SOCK_STREAM):
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


class EspEmu:
    """Use as a context manager, or call start() and close() explicitly.

    By default the guest runs under restrict=yes with no UDP forward. A 3H scenario
    can request a loopback miio_port and open the gateway for HTTP downloads.
    The legacy LAN-only probe uses lockstep=False to let the clock run freely
    without loading wire.py or opening UART and control sockets.
    An optional ble_controller argv starts a test-specific Bumble observer.
    Like the default controller, it must report its loopback port on stdout.
    """

    def __init__(self, esp_emu, flash, efuse, elf, *, log=None, miio_port=None, download=False,
                 ssid='e2e-ap', password='e2e-pass-0001', lockstep=True, ble_controller=None):
        self.command = [str(esp_emu), '--chip', 'esp32', '--firmware', str(flash),
                        '--efuse', str(efuse), '--elf', str(elf)]
        if download and sys.platform == 'darwin':
            self.command = ['/usr/bin/sandbox-exec', '-p', _MAC_LOOPBACK, *self.command]
        net = 'user,net=10.0.2.0/24,' + ('' if download else 'restrict=yes,') + 'dns=127.0.0.1'
        if miio_port is not None:
            net += ',hostfwd=udp:127.0.0.1:%d-:54321' % miio_port
        self.command += ['--net', net, '--wifi-ssid', ssid, '--wifi-password', password,
                         '--wifi-auth', 'wpa2-psk']
        self.lockstep = lockstep
        self.ble_command = (list(ble_controller) if ble_controller is not None else
                            [sys.executable, str(Path(__file__).with_name('ble_controller.py')), '0'])
        self.log_path = log
        self.console = bytearray()
        self.now_ns = 0
        self.emu = self.ble = self.reader = self.log_file = None
        self.cosim = self.uart1 = None

    def start(self):
        self.wire = _cosim() if self.lockstep else None
        try:
            self._launch()
        except BaseException:
            self.close()
            raise
        return self

    __enter__ = start

    def __exit__(self, *exc):
        self.close()

    def _launch(self):
        self.ble = subprocess.Popen(self.ble_command, stdout=subprocess.PIPE)
        # Bumble reports its actual listening port once ready, including on slow hosts.
        ready = self.ble.stdout.readline()
        if not ready:
            raise RuntimeError('BLE controller exited before listening')
        ble_port = int(ready.rsplit(b':', 1)[1])
        args = self.command + ['--ble-hci', 'tcp:127.0.0.1:%d' % ble_port]
        if self.lockstep:
            cosim_port, uart_port, self.control_port = _free_port(), _free_port(), _free_port()
            # Service emulated peripherals more often inside each grant. At the 50,000
            # instruction default we saw missed Wi-Fi beacons and lost LAN replies on 3H.
            args += ['--batch-size', '5000', '--uart1-tcp', '127.0.0.1:%d' % uart_port,
                     '--cosim-tcp', '127.0.0.1:%d' % cosim_port,
                     '--control-tcp', '127.0.0.1:%d' % self.control_port]
        if self.log_path:
            self.log_file = open(self.log_path, 'wb')
        self.emu = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    env=dict(os.environ, RUST_LOG='info'))
        self.reader = threading.Thread(target=self._read_log, daemon=True)
        self.reader.start()
        if not self.lockstep:
            return
        wire = self.wire
        try:
            self.cosim = wire.connect(cosim_port)
        except SystemExit as exc:
            raise RuntimeError('%s\n%s' % (exc, self.console[-800:].decode(errors='replace'))) from exc
        wire.send(self.cosim, wire.register('e2e', wire.time_claim()))
        # Drain the initial TimeWaiting, so advance() always observes its own grant.
        self._wait_for_clock()
        self.uart1 = self._connect(uart_port, 300)
        self.uart1.setblocking(False)

    def _connect(self, port, attempts):
        for _ in range(attempts):
            try:
                return socket.create_connection(('127.0.0.1', port), timeout=5)
            except OSError:
                if self.emu.poll() is not None:
                    raise RuntimeError('esp-emu ended: ' + self.console[-800:].decode(errors='replace'))
                time.sleep(0.1)
        raise ConnectionError('no connection to esp-emu on port %d' % port)

    def _read_log(self):
        for line in self.emu.stdout:
            self.console.extend(line)
            if self.log_file:
                self.log_file.write(line)
                self.log_file.flush()

    def close(self):
        for proc in (self.emu, self.ble):
            if proc is not None:
                proc.terminate()
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        if self.reader is not None:
            self.reader.join()
        for resource in (self.cosim, self.uart1, self.log_file,
                         self.emu and self.emu.stdout, self.ble and self.ble.stdout):
            if resource is not None:
                resource.close()
        self.emu = self.ble = self.reader = self.log_file = None
        self.cosim = self.uart1 = None

    def reset(self):
        """Reset the ESP32, preserving its flash."""
        with self._connect(self.control_port, 50) as control:
            control.sendall(b'reset\n')
            with control.makefile() as response:
                answer = response.readline().strip()
        if answer.lower().startswith('err'):
            raise RuntimeError('reset refused: ' + answer)
        return answer

    def _wait_for_clock(self):
        while True:
            topic, payload = self.wire.recv(self.cosim)
            if topic is None:
                raise ConnectionError('esp-emu closed the co-simulation socket')
            reached = self.wire.time_waiting(payload)
            if reached is not None:
                self.now_ns = reached
                return

    def advance(self, ms):
        """Grant milliseconds of virtual time and wait for the ESP32 to use them."""
        ns = int(ms * 1_000_000)
        if ns == 0:  # esp_cosim.proto: a grant of no time is not answered.
            return
        self.wire.send(self.cosim, self.wire.time_grant(ns))
        self._wait_for_clock()

    def send(self, data):
        """MCU to ESP32, including any delimiters chosen by the caller."""
        self.uart1.sendall(data)

    def recv(self):
        """Return all currently available ESP32 bytes, possibly part of a frame, or b''."""
        data = bytearray()
        while True:
            try:
                chunk = self.uart1.recv(65536)
            except BlockingIOError:
                return bytes(data)
            if not chunk:
                raise ConnectionError('esp-emu closed UART1')
            data.extend(chunk)
