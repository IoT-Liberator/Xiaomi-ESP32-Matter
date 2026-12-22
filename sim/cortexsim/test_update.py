"""The MCU's update end to end: the ESP32's own update code (sim/e2e/update_host.c names the sources) drives
the simulated MCU over its UART, through the application's update entry and a bootloader, to the new image
running. The bootloader and the stock application are STAND-INS (sim/standin of the MCU repository).

The scenarios of e2e_update.robot of the MCU repository, with their names, checks and limits. A limit that
spans the bootloader's copy is longer by the copy (unit_3h.py). sim/cortexsim/run.sh builds the inputs.
"""
import unittest

from sim.cortexsim.host_side import HostUnit
from sim.cortexsim.unit_3h import COPY_MIDDLE, ERASES_MS


class EndToEndUpdate(unittest.TestCase):
    def setUp(self):
        self.unit = HostUnit()
        self.addCleanup(self.unit.close)

    # ------------------------------------------------------------------ what the scenarios share
    def stock_application_should_be_running(self, copied=False):
        """The stand-in stock application: it polls and never answers service 91, so the ESP32 stays on plain
        MIIO with it. `copied`: the bootloader has to put it in the primary slot first."""
        u = self.unit
        u.mark()
        u.run_until('polls >= 3 and word(0xE000ED08) == APP_VECTORS', 3000 + (u.copy_ms('stock') if copied else 0))
        u.state_should_be("probe != 'armed' and b'properties_changed 91' not in sent")
        u.slot_should_hold('primary', 'stock')
        u.state_should_be('byte(FLAG) == 0')

    def this_firmware_should_be_running(self, copied=False):
        """This project's firmware: it answers the ESP32's probe of 91:1, which arms service 91, and reports its
        version (91:5) and capabilities (91:2, bit 1: the pairing code on the panel)."""
        u = self.unit
        u.mark()
        u.run_until("probe == 'armed' and version != '-'", 15000 + (u.copy_ms('app') if copied else 0))
        u.state_should_be('caps & 1')
        u.slot_should_hold('primary', 'app')
        u.state_should_be('byte(FLAG) == 0')

    def transfer_should_complete(self):
        self.unit.run_until("link == 'ended'", 90000)
        self.unit.state_should_be("sender == 'sent' and error == 'ok' and started == 1 and percent == 100")

    # ------------------------------------------------------------------ scenarios
    def test_upgrade_from_the_stock_application_to_this_firmware(self):
        """First installation: a stock MCU on MIIO. The sender answers its poll with the offer; the application
        enters its bootloader; the bootloader takes the image, copies it and starts it."""
        u = self.unit
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.mark()
        u.request_install('app')
        self.transfer_should_complete()
        # The offer went out twice: to the application, then to the bootloader it restarted into.
        u.state_should_be("sent.count(b'result ') == 2 and sent.count(b'C') >= 1")
        self.this_firmware_should_be_running(copied=True)
        # The new firmware reports the image it runs (91:4, 91:5): the ESP32 confirms it is the one it sent.
        u.run_until("verdict == 'confirmed'", 15000)
        u.slot_should_hold('staging', 'app')
        u.bootloader_sectors_should_be_untouched()

    def test_downgrade_from_this_firmware_to_the_stock_application(self):
        """The way back, the stock way too: the sender answers a poll with `down update_fw`, the firmware stops the
        fan, writes the flag and resets, and the bootloader takes the stored stock image."""
        u = self.unit
        u.power_on_with('app')
        self.this_firmware_should_be_running()
        u.mark()
        u.request_install('stock')
        u.run_until("link == 'transfer'", 10000)
        # The UART has changed hands; the firmware has not written the flag yet or is about to.
        u.run_until('byte(FLAG) != 0', 2000)
        self.transfer_should_complete()
        # This firmware says nothing after `down update_fw`: the one `result` is the bootloader's.
        u.state_should_be("sent.count(b'result ') == 1")
        self.stock_application_should_be_running(copied=True)
        # A firmware answers that does not report an image: seen, not confirmed.
        u.run_until("verdict == 'observed'", 15000)
        u.slot_should_hold('staging', 'stock')
        u.bootloader_sectors_should_be_untouched()

    def test_round_trip_without_a_power_cycle(self):
        """Both directions on one unit, one after the other."""
        u = self.unit
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.request_install('app')
        self.transfer_should_complete()
        self.this_firmware_should_be_running(copied=True)
        u.request_install('stock')
        self.transfer_should_complete()
        self.stock_application_should_be_running(copied=True)
        u.request_install('app')
        self.transfer_should_complete()
        self.this_firmware_should_be_running(copied=True)
        u.bootloader_sectors_should_be_untouched()

    def test_an_image_signed_with_another_key_is_refused_before_anything_is_erased(self):
        """docs/MCU_UPDATE.md, "Who made the image": the ESP32 restarts with a firmware that trusts another key
        than the one the stored image is signed with. The image is not offered: the MCU is sent nothing but the
        answer to its polls, its bootloader opens no session and nothing on it is erased or written."""
        u = self.unit
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.esp32_trusts_another_key()
        u.install_should_be_refused('app')
        u.mark()
        u.run_until('polls >= 5', 5000)
        u.state_should_be("link == 'idle' and b'result' not in sent and byte(FLAG) == 0")
        self.stock_application_should_be_running()
        u.slot_should_be_erased('staging')
        u.bootloader_sectors_should_be_untouched()

    def test_mcu_power_cut_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds(self):
        """docs/MCU_UPDATE.md, "MCU loses power during the transfer": the sender runs out of retries, the
        bootloader's window reopens because the flag is still set, closes, and the old firmware starts."""
        u = self.unit
        u.power_on_with('app')
        self.this_firmware_should_be_running()
        u.request_install('stock')
        u.run_until("link == 'transfer' and percent >= 40", 30000)
        u.mcu_loses_power()
        u.state_should_be('byte(FLAG) == 0xFF')
        u.run_until("link == 'ended'", 40000)
        u.state_should_be("sender == 'stopped' and error == 'no-reply' and started == 1")
        # The window (about 20 s) has closed or closes now; then the old firmware is back, unchanged.
        u.run_until('byte(FLAG) == 0', 30000)
        self.this_firmware_should_be_running()
        u.state_should_be("not slot('staging', 'stock')")
        u.request_install('stock')
        self.transfer_should_complete()
        self.stock_application_should_be_running(copied=True)
        u.bootloader_sectors_should_be_untouched()

    def test_mcu_power_cut_during_the_copy_still_ends_with_the_new_firmware(self):
        """STOCK_BOOTLOADER.md section 7: the copy from staging can be cut at any point; staging is not modified by
        it, so a later start finishes the job."""
        u = self.unit
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.request_install('app')
        self.transfer_should_complete()
        # The bootloader resets, checks the staging slot, erases the primary slot and copies. The processor is
        # held at its write to the middle of the image, the same point as in the Robot suite. The bootloader
        # acknowledged the end of the transmission and reset; it waits 100 ms before it looks at the slots, so
        # there is time to arm. The erases come before that write.
        u.mcu.trap(COPY_MIDDLE)
        u.run_until('trapped() == 1', 2000 + ERASES_MS)
        u.state_should_be("slot('staging', 'app') and not slot('primary', 'app') and not slot('primary', 'stock')")
        u.mcu_loses_power()
        self.this_firmware_should_be_running(copied=True)
        u.slot_should_hold('staging', 'app')
        u.bootloader_sectors_should_be_untouched()

    def test_esp32_restart_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds(self):
        """docs/MCU_UPDATE.md, "Transfer breaks off": the receiver gives up after 32 waits, goes back to polling,
        its window closes and the old firmware starts. A second transfer waits for that."""
        u = self.unit
        u.power_on_with('stock')
        self.stock_application_should_be_running()
        u.request_install('app')
        u.run_until("link == 'transfer' and percent >= 30", 30000)
        u.esp32_restarts()
        u.mark()
        # 32 waits of 500 ms, three cancel bytes, the rest of the window, the reset.
        u.run_until("sent.count(b'\\x18') >= 3", 20000)
        u.run_until('byte(FLAG) == 0', 30000)
        self.stock_application_should_be_running()
        u.state_should_be("not slot('staging', 'app')")
        u.request_install('app')
        self.transfer_should_complete()
        self.this_firmware_should_be_running(copied=True)
        u.bootloader_sectors_should_be_untouched()


if __name__ == '__main__':
    unittest.main()
