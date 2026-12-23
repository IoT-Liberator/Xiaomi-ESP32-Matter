"""The 3H's MCU joined to the ESP32's update code as a host process (sim/e2e/update_host.c)."""
import os
import subprocess

from sim.cortexsim.lockstep import Lockstep
from sim.cortexsim.unit_3h import Unit3H

# stm32_update_link_phase_t and stm32_update_phase_t, as the process prints them.
LINK_PHASE = ('idle', 'handover', 'transfer', 'ended', 'refused')
# miot_ext_state_t: the probe of service 91 (docs/MIIO_EXTENSIONS.md section 2).
EXT_STATE = ('unknown', 'probing', 'armed', 'absent')
# stm32_update_boot_t: what the ESP32 concludes about the MCU after a transfer.
BOOT = ('not-run', 'waiting', 'not-seen', 'observed', 'confirmed', 'mismatch')
SENDER_PHASE = ('wait-poll', 'offered', 'blocks', 'ending', 'sent', 'stopped')
SENDER_ERROR = ('ok', 'no-poll', 'not-accepted', 'cancelled', 'no-reply', 'source', 'not-confirmed', 'timeout')
# Fields the process prints as text: 91:4 (`<len>,<crc>`, `-` first while unread) and 91:5.
TEXT_FIELDS = ('image', 'version')


class HostUnit(Unit3H, Lockstep):
    def __init__(self):
        super().__init__()
        self.host = None
        self.status = {}
        try:
            self.prepare_images_from_environment()
            # The key: the public half of the one the image is signed with, as the ESP32's firmware has it.
            self.host = subprocess.Popen(
                [os.environ['E2E_HOST'], os.environ['E2E_APP_SLOT'], str(self.stock_slot), os.environ['E2E_APP_KEY']],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        except BaseException:
            self.close()
            raise

    def _ask(self, line):
        self.host.stdin.write(line + '\n')
        self.host.stdin.flush()
        answer = self.host.stdout.readline()
        assert answer, 'the ESP32-side process ended'
        return answer.strip()

    def exchange(self, ms, received):
        answer, *fields = self._ask('step %d %s' % (self.now_ms, received.hex() or '-')).split()
        pairs = (field.split('=', 1) for field in fields)
        self.status = {key: value if key in TEXT_FIELDS else int(value) for key, value in pairs}
        answer = b'' if answer == '-' else bytes.fromhex(answer)
        # Blocks are flowing when the sender has just answered the receiver.
        return answer, bool(received and answer) and SENDER_PHASE[self.status['sender']] == 'blocks'

    def names(self):
        values, lazy = super().names()
        s = self.status
        values.update(
            s, link=LINK_PHASE[s['phase']], sender=SENDER_PHASE[s['sender']], error=SENDER_ERROR[s['error']],
            probe=EXT_STATE[s['ext']], verdict=BOOT[s['boot']])
        return values, lazy

    def situation(self):
        shown = {k: v for k, v in self.names()[0].items() if isinstance(v, (int, str))}
        return '%s; state %s' % (super().situation(), shown)

    # ------------------------------------------------------------------ what happens to the ESP32
    def request_install(self, what):
        """What `mcu.install` does once the job has the image verified: ask for the UART."""
        answer = self._ask('install %s %d' % (what, self.now_ms))
        assert answer == 'ok', 'the update was not started: ' + answer

    def install_should_be_refused(self, what):
        """`mcu.install` finds nothing to offer: the UART is never asked for."""
        answer = self._ask('install %s %d' % (what, self.now_ms))
        assert answer == 'refused', 'the update was started: ' + answer

    def esp32_restarts(self):
        """Power cut or restart of the ESP32: its RAM is gone, its image store is not."""
        assert self._ask('restart %d' % self.now_ms) == 'ok'

    def esp32_trusts_another_key(self):
        """The ESP32 restarts with a firmware built with another MCU signing key: the image in its store is no
        longer signed by a key it trusts."""
        assert self._ask('rekey %d' % self.now_ms) == 'ok'

    def close(self):
        try:
            self._stop_host()
        finally:
            super().close()

    def _stop_host(self):
        host, self.host = self.host, None
        if host is None:
            return
        try:
            host.stdin.write('quit\n')
            host.stdin.close()
            code = host.wait(timeout=10)
        except (OSError, subprocess.TimeoutExpired):
            host.kill()
            code = host.wait()
        host.stdout.close()
        # Built with the address and undefined-behaviour sanitizers: their findings end here.
        assert code == 0, 'the ESP32-side process ended with %d' % code
