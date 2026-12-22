"""The real ESP32 image, running in Espressif's esp-emu, joined to the simulated MCU: the unit's two processors
with their own firmware and no host stand-in for either side of the UART. The MCU's bootloader and stock
application are STAND-INS (sim/standin of the MCU repository); the ESP32's identity and network are synthetic
(sim/e2e/emu/identity.py), with a loopback MIIO forward.

The scenarios of sim/e2e/e2e_emu.robot, with their names, checks and limits. sim/cortexsim/run-emu.sh builds
the inputs.
"""
import collections
import os
from pathlib import Path
import subprocess
import sys
import unittest

from sim.cortexsim.esp_side import EspSide, POLL_MS
from sim.cortexsim.lockstep import REPO
from sim.cortexsim.unit_3h import FLAG, Unit3H

INSTALL_STOCK = {'image': 'stock'}
INSTALL_APP = {'image': 'app'}


class EmuUnit(Unit3H, EspSide):
    """The 3H: both processors, and the MCU update over MIIO LAN."""

    def __init__(self, log, download):
        super().__init__()
        self.trace = collections.deque(maxlen=40)
        try:
            self.prepare_images_from_environment()
            self.start_esp_emu(os.environ['ESP_EMU'], os.environ['E2E_FLASH'], os.environ['E2E_EFUSE'],
                               os.environ['E2E_ESP_ELF'], log=log, download=download)
        except BaseException:
            self.close()
            raise

    def exchange(self, ms, received):
        answer, flowing = super().exchange(ms, received)
        self.trace.extend((self.now_ms, who, content) for who, content in (('MCU', received), ('ESP', answer)) if content)
        return answer, flowing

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
        return signed

    def store_image(self, path, name, kind, install):
        """A controller on the LAN hands the unit an MCU image (`miIO.ota` with `mcu_url`)."""
        url, sha = self.serve(path, name)
        self.miio_call('miIO.ota', {'mcu_url': url, 'file_sha256': sha, 'mcu_kind': kind, 'install': install})

    def store_stock_backup(self):
        """The backup of the MCU's stock firmware (here the stand-in slot)."""
        self.store_image(self.stock_slot, 'stock.slot.bin', 'stock', 0)
        self.miio_ota_job_should_finish()

    def store_this_firmware(self, install=0, slot=None):
        self.store_image(slot or os.environ['E2E_APP_SLOT'], 'app.slot.bin', 'app', install)

    def mcu_job_should_end_with(self, result, limit_ms=300000):
        """Until `mcu.get_update` reports `result` (docs/MIIO_LAN.md has the table) for a job that is over."""
        end = self.now_ms + limit_ms
        while self.now_ms < end:
            status = self.miio_call('mcu.get_update')
            if status.get('state') in ('idle', 'failed') and status.get('result') == result:
                return
            self.run_ms(POLL_MS)
        raise AssertionError('the MCU job did not end with result %d within %d ms: %s' % (result, limit_ms, status))

    def mcu_update_should_be_confirmed(self, limit_ms=600000, boot=4):
        """Reads `mcu.get_update` every five seconds of virtual time until the job is done and the ESP32 has
        drawn its conclusion about what runs: `boot` 4, this project's firmware reporting the length, CRC and
        version it was sent; 3, a firmware that answers and reports nothing (the stock one, on the way back)."""
        end = self.now_ms + limit_ms
        while self.now_ms < end:
            status = self.miio_call('mcu.get_update')
            if status.get('state') == 'idle' and status.get('result') == 0 and status.get('boot') == boot:
                return
            # `result` of the previous job stays in the answer while the next one runs; only `failed` ends this one.
            assert status.get('state') != 'failed', \
                'the MCU update failed at %d ms: %s; the flag byte is %#x; the last exchanges on the UART:\n%s' % (
                    self.now_ms, status, self.mcu.byte(FLAG),
                    '\n'.join('%8d ms %s %r' % (at, who, content[:120]) for at, who, content in self.trace))
            self.run_ms(POLL_MS)
        raise AssertionError('the MCU update was not confirmed within %d ms: %s' % (limit_ms, status))


class EndToEndEmulation(unittest.TestCase):
    def prepare_unit(self, download=True):
        """`download`: the firmware reaches the host's loopback through the emulated gateway; DNS stays there."""
        log = Path(os.environ['E2E_RESULTS']) / ('esp-emu-%s.log' % self._testMethodName.removeprefix('test_'))
        self.unit = EmuUnit(log, download)
        self.addCleanup(self.unit.close)
        return self.unit

    # ------------------------------------------------------------------ what the scenarios share
    def stock_application_should_be_running(self):
        u = self.unit
        u.mark()
        u.run_until('polls >= 3 and word(0xE000ED08) == APP_VECTORS', 60000)
        u.slot_should_hold('primary', 'stock')
        u.state_should_be('byte(FLAG) == 0')

    def this_firmware_should_be_running(self):
        """This project's firmware: its vector table is the slot's and it polls the ESP32, which answers."""
        u = self.unit
        u.mark()
        u.run_until('polls >= 3 and heard', 60000)
        u.slot_should_hold('primary', 'app')
        u.state_should_be('byte(FLAG) == 0')

    # ------------------------------------------------------------------ scenarios
    def test_the_image_boots_and_both_processors_talk_over_the_uart(self):
        """The first checkpoint of the whole arrangement: the ESP32 image starts from its own bootloader, its MIIO
        LAN answers through the one UDP forward, and the MCU, started from the stock stand-in, is polled over the
        UART by the ESP32's firmware, not by a stand-in."""
        u = self.prepare_unit(download=False)
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        # The ESP32's own firmware answers the MCU's poll: bytes came back over UART1.
        u.state_should_be("b'down' in heard")
        self.assertEqual(u.miio_call('miIO.info')['model'], 'zhimi.airpurifier.mb3')
        u.check_emulated_network()

    def test_upgrade_from_the_stock_application_to_this_firmware(self):
        """A controller on the LAN stores the stock application's backup, then hands the unit this project's MCU
        image (`miIO.ota` with `mcu_url`); the firmware downloads and verifies it, answers the stock application's
        poll with the offer, and the stock bootloader takes the image."""
        u = self.prepare_unit()
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.store_stock_backup()
        u.store_this_firmware(install=1)
        u.mcu_update_should_be_confirmed()
        u.slot_should_hold('primary', 'app')
        u.check_emulated_network()

    def test_downgrade_from_this_firmware_to_the_stock_application(self):
        """The way back, the stock way too: the stored backup is offered, the firmware stops the fan and resets into
        the bootloader, which takes the stock image. A firmware that answers and reports no image is "seen, not
        confirmed" (`boot` 3)."""
        u = self.prepare_unit()
        u.power_on_with('app')
        self.this_firmware_should_be_running()
        u.store_stock_backup()
        u.miio_call('mcu.install', INSTALL_STOCK)
        u.mcu_update_should_be_confirmed(boot=3)
        self.stock_application_should_be_running()
        u.slot_should_hold('primary', 'stock')
        u.slot_should_hold('staging', 'stock')
        u.bootloader_sectors_should_be_untouched()
        u.check_emulated_network()

    def test_round_trip_without_a_power_cycle(self):
        """Both directions on one unit, one after the other."""
        u = self.prepare_unit()
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.store_stock_backup()
        u.store_this_firmware(install=1)
        u.mcu_update_should_be_confirmed()
        u.miio_call('mcu.install', INSTALL_STOCK)
        u.mcu_update_should_be_confirmed(boot=3)
        self.stock_application_should_be_running()
        u.miio_call('mcu.install', INSTALL_APP)
        u.mcu_update_should_be_confirmed()
        u.slot_should_hold('primary', 'app')
        u.bootloader_sectors_should_be_untouched()
        u.check_emulated_network()

    def test_an_image_signed_with_another_key_is_refused_before_anything_is_erased(self):
        """docs/MCU_UPDATE.md, "Who made the image": the ESP32 image trusts one key. An image signed with another is
        not stored (`result` 13); the MCU is sent nothing but the answers to its polls, its bootloader opens no
        session and nothing on it is erased or written."""
        u = self.prepare_unit()
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.store_stock_backup()
        other = u.image_signed_with_another_key(os.environ['E2E_APP_UNSIGNED'])
        u.mark()
        u.store_this_firmware(install=1, slot=other)
        u.mcu_job_should_end_with(13)
        u.run_until('polls >= 5', 5000)
        u.state_should_be("b'result' not in sent and byte(FLAG) == 0")
        self.stock_application_should_be_running()
        u.slot_should_hold('primary', 'stock')
        u.bootloader_sectors_should_be_untouched()
        u.check_emulated_network()

    def test_mcu_power_cut_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds(self):
        """docs/MCU_UPDATE.md, "MCU loses power during the transfer": the sender runs out of retries (`result` 11),
        the bootloader's window reopens because the flag is still set, closes, and the old firmware starts. A
        repeat of the offer then goes through."""
        u = self.prepare_unit()
        u.power_on_with('app')
        self.this_firmware_should_be_running()
        u.store_stock_backup()
        u.mark()
        u.miio_call('mcu.install', INSTALL_STOCK)
        # About a third of the stock stand-in's image (4,900 bytes) has gone over the UART.
        u.run_until('len(heard) > 1700', 120000)
        u.mcu_loses_power()
        u.state_should_be('byte(FLAG) == 0xFF')
        u.mcu_job_should_end_with(11)
        u.run_until('byte(FLAG) == 0', 60000)
        self.this_firmware_should_be_running()
        u.state_should_be("not slot('staging', 'stock')")
        # docs/MIIO_LAN.md, result 8: a transfer cut short less than 90 s ago is not repeated before they have passed.
        u.run_ms(90000)
        u.miio_call('mcu.install', INSTALL_STOCK)
        u.mcu_update_should_be_confirmed(boot=3)
        self.stock_application_should_be_running()
        u.bootloader_sectors_should_be_untouched()
        u.check_emulated_network()

    def test_esp32_restart_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds(self):
        """docs/MCU_UPDATE.md, "Transfer breaks off": the receiver gives up after 32 waits, goes back to polling, its
        window closes and the old firmware starts. The restarted ESP32 still has the stored image."""
        u = self.prepare_unit()
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.store_stock_backup()
        u.store_this_firmware()
        u.miio_ota_job_should_finish()
        u.mark()
        u.miio_call('mcu.install', INSTALL_APP)
        u.run_until('len(heard) > 40000', 300000)
        u.esp32_restarts()
        u.mark()
        u.run_until("sent.count(b'\\x18') >= 3", 60000)
        u.run_until('byte(FLAG) == 0', 60000)
        self.stock_application_should_be_running()
        u.state_should_be("not slot('staging', 'app')")
        # The unit is back (its MIIO LAN answers) and the image it stored is still there.
        u.miio_call('mcu.install', INSTALL_APP)
        u.mcu_update_should_be_confirmed()
        u.slot_should_hold('primary', 'app')
        u.bootloader_sectors_should_be_untouched()
        u.check_emulated_network()


if __name__ == '__main__':
    unittest.main()
