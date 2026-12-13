"""The MCU link sources of main/CMakeLists.txt: MIIO in every image, the MIIO extensions, the
UART port and the MCU updater only where the MCU runs this project's firmware."""

from pathlib import Path
import unittest


def body():
    text = Path("main/CMakeLists.txt").read_text()
    include = 'include("${CMAKE_CURRENT_LIST_DIR}/platform_sources.cmake")'
    text = text.replace(include, Path("main/platform_sources.cmake").read_text())
    return "\n".join(line for line in text.splitlines() if not line.strip().startswith("#"))


def option_block(text):
    """The first `if(CONFIG_MCU_MIIO_EXT)` block, to its endif()."""
    start = text.find("if(CONFIG_MCU_MIIO_EXT)")
    return start, text.find("endif()", start)


class McuLinkCmakeTest(unittest.TestCase):
    def test_miio_sources_are_unconditional(self):
        text = body()
        start, _ = option_block(text)
        self.assertGreater(start, 0)
        for source in ("miot_protocol.c", "miot_uart.c", "miot_lifecycle.c", "miot_map_3h.c",
                       "mcu_link_miio.c"):
            self.assertEqual(text.count(source), 1, source)
            self.assertLess(text.find(source), start, source)
        self.assertNotIn("mlink", text)

    def test_extension_and_update_sources_are_only_in_the_image_for_our_mcu_firmware(self):
        text = body()
        start, end = option_block(text)
        self.assertGreater(end, start)
        ours = ("miot_ext.c", "mcu_port.c", "autocurve_link.c", "stm32_update_store.c",
                "stm32_update_sender.c", "stm32_update_fetch.cpp", "stm32_update_job.cpp",
                "stm32_update_link.c")
        for source in ours:
            self.assertEqual(text.count(source), 1, source)
            self.assertIn(source, text[start:end], source)
        # Every source of that kind is in the list: nothing reaches a stock-MCU image by a glob
        # or a second list.
        sources = sorted(path.name for path in Path("main").glob("stm32_update*.c*"))
        self.assertEqual(sources, sorted(ours[3:]))


if __name__ == "__main__":
    unittest.main()
