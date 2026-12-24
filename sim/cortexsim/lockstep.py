"""The wire and the clock between a simulated MCU and the ESP32's side.

The MCU is a board of `cortexsim-cosim` (the CortexSim checkout pinned by cortexsim-revision.txt), driven
through that checkout's own Python client. What answers on the other end of its UART is up to a subclass:
the host process of the 3H's update sender (host_side.py) or the ESP32 image itself in esp-emu (esp_side.py).

One step: the MCU runs, what it sent goes to the ESP32's side, that side runs for the same time, and its
answer reaches the MCU at the start of the next step. Neither side is ever more than one step ahead.
"""
import os
from pathlib import Path
import sys
import tempfile
import time

REPO = Path(__file__).resolve().parents[2]
MCU_ROOT = Path(os.environ.get('MCU_ROOT', REPO.parent / 'Xiaomi-STM32-Embassy'))
CORTEXSIM_ROOT = Path(os.environ.get('CORTEXSIM_ROOT', REPO / '.cortexsim'))
sys.path.insert(0, str(CORTEXSIM_ROOT / 'tools'))
from cortexsim_cosim import Cosim, CosimError  # noqa: E402

# While blocks flow, a short step: the receiver answers within a tick or two. Otherwise a long one, still
# well inside the 100 ms a poll waits for its reply.
QUANTUM_MS = 20
TRANSFER_QUANTUM_MS = 2


class _Names(dict):
    """The names of a condition. A value given as a `lazy` function is computed only when the condition asks."""

    def __init__(self, values, lazy):
        super().__init__(values)
        self.lazy = lazy

    def __missing__(self, name):
        self[name] = self.lazy[name]()   # a KeyError here is a NameError of the condition
        return self[name]


class Lockstep:
    """One MCU and one ESP32 side on one clock. Use `close()` (or `with`) at the end."""

    def __init__(self):
        self.mcu = None
        self.uart = None               # the MCU's UART that leads to the ESP32
        self.flowing = False           # blocks of an update are being exchanged
        self.now_ms = 0
        self.sent = bytearray()        # everything the MCU has sent since the last mark
        self.cost = {}                 # host time per kind of work: [calls, seconds]
        self.scratch = tempfile.TemporaryDirectory(prefix='cortexsim-e2e-')

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    # ------------------------------------------------------------------ the MCU
    def open_mcu(self, board, image, *, start=None, link_uart=None, rx_fifo=None, after_reset=None):
        """Puts `image` on `board` and holds it at power-on. The clock of the pair starts here. `after_reset`:
        'boot' for an application without its loader that has to start again after a reset of its own."""
        self.mcu = Cosim(os.environ['CORTEXSIM_COSIM'])
        boards = [known['name'] for known in self.mcu.server['boards']]
        if board not in boards:
            raise AssertionError('the pinned cortexsim-cosim has no board %r, only: %s' % (board, ', '.join(boards)))
        opened = self.mcu.open(board, image, start=start, rx_fifo=rx_fifo, after_reset=after_reset)
        self.uart = opened['link_uart']
        assert link_uart in (None, self.uart), '%s: the ESP32 is on USART%s here, not on USART%s' % (
            board, self.uart, link_uart)

    def mcu_loses_power(self):
        """Power is cut and returns: flash and EEPROM keep what they hold, RAM and peripherals start over."""
        self.mcu.power_cut()
        print('MCU power cut at %.3f s' % (self.now_ms / 1000), flush=True)

    def trapped(self):
        """How often the MCU has been held at a write to an address given to `mcu.trap`."""
        return len(self.mcu.traps)

    # ------------------------------------------------------------------ the wire and the clock
    def exchange(self, ms, received):
        """Gives the ESP32's side what the MCU sent, lets it run for `ms`; returns (its bytes, whether blocks flow)."""
        raise NotImplementedError

    def _timed(self, kind, work, *args):
        started = time.perf_counter()
        try:
            return work(*args)
        finally:
            cost = self.cost.setdefault(kind, [0, 0.0])
            cost[0] += 1
            cost[1] += time.perf_counter() - started

    def step(self, ms=None):
        if ms is None:
            ms = TRANSFER_QUANTUM_MS if self.flowing else QUANTUM_MS
        self._timed('mcu', self.mcu.run_ms, ms)
        self.now_ms += ms
        received = self.mcu.take(self.uart)
        self.sent += received
        answer, self.flowing = self._timed('esp32', self.exchange, ms, received)
        if answer:
            self.mcu.send(self.uart, answer)

    def run_ms(self, ms):
        end = self.now_ms + ms
        while self.now_ms < end:
            self.step()

    def mark(self):
        """Forgets what has been sent so far."""
        self.sent.clear()

    # ------------------------------------------------------------------ conditions
    def names(self):
        """What a condition can use: (values, functions that compute a value)."""
        values = dict(now=self.now_ms, word=self.mcu.word, byte=self.mcu.byte, trapped=self.trapped)
        lazy = dict(sent=lambda: bytes(self.sent), polls=lambda: self.sent.count(b'get_down\r'))
        return values, lazy

    def holds(self, condition):
        """`condition` is a Python expression over `names()`. They are written as in the Robot suites these
        scenarios come from, so that the two can be compared line by line."""
        return eval(condition, {}, _Names(*self.names()))

    def situation(self):
        """For a failure's message."""
        return 'at %.3f s; the MCU last sent %r' % (self.now_ms / 1000, bytes(self.sent[-160:]))

    def state_should_be(self, condition):
        if not self.holds(condition):
            raise AssertionError('%s does not hold %s' % (condition, self.situation()))

    def run_until(self, condition, limit_ms):
        end = self.now_ms + limit_ms
        while self.now_ms < end:
            self.step()
            if self.holds(condition):
                return
        raise AssertionError('not reached within %d ms: %s; %s' % (limit_ms, condition, self.situation()))

    # ------------------------------------------------------------------ the end
    def close(self):
        if self.mcu is not None:
            self.mcu.close()
            self.mcu = None
        if self.cost:
            print('%.1f s of virtual time; host time: %s' % (self.now_ms / 1000, ', '.join(
                '%s %d steps %.1f s' % (kind, calls, seconds) for kind, (calls, seconds) in self.cost.items())), flush=True)
            self.cost = {}
        self.scratch.cleanup()


__all__ = ['Cosim', 'CosimError', 'Lockstep', 'MCU_ROOT', 'QUANTUM_MS', 'REPO', 'TRANSFER_QUANTUM_MS']
