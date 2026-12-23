"""The 3H's MCU as a unit holds it: bootloader, mode flag, two slots. Used with a Lockstep class.

The bootloader and the stock application are the STAND-INS of the MCU repository (sim/standin), because the
manufacturer's images are not in a repository. Its own packer builds the flash.
"""
import os
from pathlib import Path
import struct
import sys

from sim.cortexsim.lockstep import MCU_ROOT

sys.path.insert(0, str(MCU_ROOT / 'sim/stock-bootloader'))
from stockboot import image, standin  # noqa: E402  (packer and flash builder; no emulator)
from cortexsim_cosim import binary  # noqa: E402  (its path is set by lockstep)

FLAG = image.FLAG
APP_VECTORS = image.PRIMARY + 0x200
# A byte of the primary slot that the copy of this firmware reaches about half way: offset 0x9C00.
COPY_MIDDLE = 0x08015C00
ROOM = {'primary': (image.PRIMARY, 0x34000), 'staging': (image.SECONDARY, 0x40000)}

# After the transfer the bootloader erases the primary slot's three sectors and programs the image a byte at
# a time, with nothing on the UART. Renode's flash takes no time; CortexSim's takes the datasheet's typical
# one (its docs/COSIM.md, "How long an update is silent"). A limit that spans a copy grows by exactly this.
ERASES_MS = 3 * 1200
PROGRAM_US_PER_BYTE = 16


class Unit3H:
    """Mixin for Lockstep: images, slots and the checks on them."""

    def prepare_images(self, standin_dir, app_slot_image):
        """Reads the stand-ins (ELF files) and this project's packed MCU firmware."""
        directory = Path(standin_dir)
        self.images = {
            'boot': standin.bootloader((directory / standin.BOOT_NAME).read_bytes()),
            'stock': standin.slot((directory / standin.APP_NAME).read_bytes()),
            'app': Path(app_slot_image).read_bytes(),
        }
        for name in ('stock', 'app'):
            crc, length = struct.unpack_from('<II', self.images[name])
            assert length == len(self.images[name]) and crc == image.crc(self.images[name][8:]), name
        assert self.images['app'] != self.images['stock']
        self.stock_slot = Path(self.scratch.name) / 'stock-standin.slot.bin'
        self.stock_slot.write_bytes(self.images['stock'])

    def prepare_images_from_environment(self):
        self.prepare_images(os.environ['E2E_STANDIN_DIR'], os.environ['E2E_APP_SLOT'])

    def power_on_with(self, primary):
        """A unit whose primary slot holds `primary` (`stock`: the stand-in stock application; `app`: this
        project's firmware), started from its reset vector: the bootloader verifies the slot and hands off."""
        flash = Path(self.scratch.name) / 'flash.bin'
        flash.write_bytes(image.build_flash(self.images['boot'], 0, self.images[primary], b''))
        # The stand-ins read the UART once per tick and count on a receiver that queues, as Renode's does.
        self.open_mcu('3h', [binary(flash, image.FLASH_BASE)], link_uart=1, rx_fifo=[1])

    def copy_ms(self, name):
        """How long the bootloader is silent while it puts the image `name` in the primary slot."""
        return ERASES_MS + -(-len(self.images[name]) * PROGRAM_US_PER_BYTE // 1000)

    def names(self):
        values, lazy = super().names()
        values.update(slot=self.slot_holds, FLAG=FLAG, APP_VECTORS=APP_VECTORS)
        return values, lazy

    # ------------------------------------------------------------------ flash
    def _slot(self, slot, name):
        """(what the slot holds, what it holds if that is the image `name`). In the staging slot the last
        128-byte block of the transfer is filled up with 0x1A first, as sent."""
        base, room = ROOM[slot]
        content = self.images[name]
        if slot == 'staging':
            content += b'\x1a' * (-len(content) % 128)
        return self.mcu.read(base, room), content + b'\xff' * (room - len(content))

    def slot_holds(self, slot, name):
        actual, expected = self._slot(slot, name)
        return actual == expected

    def slot_should_hold(self, slot, name):
        actual, expected = self._slot(slot, name)
        differing = [i for i, (a, b) in enumerate(zip(actual, expected)) if a != b]
        assert not differing, 'the %s slot does not hold the %s image: %d bytes differ, from offset 0x%X to 0x%X' % (
            slot, name, len(differing), differing[0], differing[-1])

    def slot_should_be_erased(self, slot):
        base, room = ROOM[slot]
        assert self.mcu.read(base, room) == b'\xff' * room, 'the %s slot is not erased' % slot

    def bootloader_sectors_should_be_untouched(self):
        """Nothing writes sectors 0-1; in sector 2 only the flag byte is ever programmed."""
        assert self.mcu.read(image.FLASH_BASE, 0x8000) == self.images['boot'], 'sectors 0-1 changed'
        assert self.mcu.read(FLAG + 1, 0x3FFF) == b'\xff' * 0x3FFF, 'sector 2 holds more than the flag'
