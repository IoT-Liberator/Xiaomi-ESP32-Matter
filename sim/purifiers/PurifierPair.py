"""Robot library for ESP32 + the actual Embassy app-purifier firmware in Renode."""

import hashlib
import json
import os
from pathlib import Path
import socket
import sys

from robot.api import logger

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from sim.e2e.E2eEmu import E2eEmu, MCU_ROOT  # noqa: E402
from sim.e2e.emu import runtime, unit  # noqa: E402
from sim.purifiers.peer import PRODUCTS, application_name, startup  # noqa: E402
from MiioHost import MiioHost  # noqa: E402
from tools.release_policy import app_descriptor  # noqa: E402


def verified_controller(profile, transfer, work):
    """Reuse the MCU repository's verifier and load only the bytes it returned."""
    sys.path.insert(0, str(MCU_ROOT / "tools"))
    try:
        import product_transfer
    finally:
        sys.path.pop(0)
    path = Path(transfer) / f"{profile}.sim.bin"
    image = product_transfer.receive(
        profile,
        [path.read_bytes()],
        path.with_suffix(".json").read_bytes(),
        path.with_suffix(".sig"),
        Path(os.environ["MCU_SIGNING_PUBKEY"]),
    )
    logger.console(f"Verified MCU transfer sha256={hashlib.sha256(image).hexdigest()}")
    binary = work / "controller.bin"
    binary.write_bytes(product_transfer.payload(profile, image))
    return binary


class PurifierPair(E2eEmu):
    """Reuse the 3H lockstep bridge without its update or bootloader fixtures."""

    ROBOT_LIBRARY_SCOPE = "TEST"

    def start_pair(self, profile, build, mcu_elf):
        if profile not in ("meb1", "mb5", "vb4", "za1"):
            raise ValueError("use sim/e2e for a 3H")
        self.profile = profile
        build = Path(build)
        work = Path(self.scratch.name)
        flash = work / "flash.bin"
        efuse = work / "unit.efuse"
        inputs = {k: build / name for k, name in unit.BUILD_FILES.items()}
        project = application_name(profile, os.getenv("PURIFIER_VARIANT", "sim"))
        inputs["app"] = build / f"{project}.bin"
        _, self.firmware_version = app_descriptor(inputs["app"].read_bytes())
        transfer = os.getenv("MCU_TRANSFER_ROOT")
        controller = (
            verified_controller(profile, transfer, work) if transfer else Path(mcu_elf)
        )
        for label, path in (("ESP32", inputs["app"]), ("MCU", controller)):
            logger.console(f"{label} sha256={hashlib.sha256(path.read_bytes()).hexdigest()}")
        unit.make_flash(
            **inputs, flash=flash, efuse=efuse, model=PRODUCTS[profile].model
        )
        self.start_esp_emu(
            os.environ["ESP_EMU"], flash, efuse, inputs["app"].with_suffix(".elf")
        )
        # Start the MCU after UART1 is listening. From here the clocks step together.
        self.esp.advance(5000)
        self.esp.recv()
        base = MCU_ROOT / "sim/renode"
        models = ["ProductDevices", "CompareZeroFix", "Sht3xModel", "Ee24Model"]
        if profile == "za1":
            models.append("ProductDma")
        for model in models:
            path = base / "models" / f"{model}.cs"
            self._renode(f"include @{self.monitor_path(path)}", quiet=True)
        self._renode("mach create")
        platform = base / "platforms" / f"{profile}.repl"
        self._renode(
            f"machine LoadPlatformDescription @{self.monitor_path(platform)}",
            quiet=True,
        )
        self._renode("emulation SetAdvanceImmediately true")
        vectors = "0x08002000" if profile == "za1" else "0x08008000"
        image = self.monitor_path(controller)
        if transfer:
            self._renode(f"sysbus LoadBinary @{image} {vectors}", quiet=True)
        else:
            self._renode(f"sysbus LoadELF @{image}", quiet=True)
        self._renode(f"cpu VectorTableOffset {vectors}")
        bus = "i2c2" if profile == "vb4" else "i2c1"
        nv = f"sysbus.{bus}.nv"
        self._renode(f"{nv} Blank")
        if profile in ("mb5", "vb4"):
            for i, b in enumerate(b"smartmi_air_va2\0"):
                self._renode(f"{nv} Poke {32 + i} {b}")
        link = {"vb4": "uart4", "za1": "usart2"}.get(profile, "usart1")
        port = runtime._free_port()
        self._renode(f'emulation CreateServerSocketTerminal {port} "mculink" false')
        self._renode(f"connector Connect sysbus.{link} mculink")
        self.link = socket.create_connection(("127.0.0.1", port), timeout=2)
        self.link.setblocking(False)

    def verify_pair(self):
        product = PRODUCTS[self.profile]
        self.run_ms(8500)
        lines = bytes(self.sent).decode("ascii").split("\r")
        if not lines or not lines[0]:
            raise AssertionError(f"no MCU UART frames for {self.profile}")
        versions = [
            s.removeprefix("mcu_version ")
            for s in lines
            if s.startswith("mcu_version ")
        ]
        if not versions or len(versions[0]) != 4 or not versions[0].isdigit():
            raise AssertionError(f"missing MCU version for {self.profile}")
        announcements = startup(self.profile, versions[0])
        if lines[: len(announcements)] != announcements:
            raise AssertionError(f"startup mismatch for {self.profile}")
        if lines.count("get_down") < 3 or b"down get_properties " not in self.heard:
            raise AssertionError("UART polling failed")
        if (
            b"down get_properties 91 1\r" not in self.heard
            or "result 91 1 0 1" not in lines
        ):
            raise AssertionError("service 91 probe failed")
        info = self.miio_call("miIO.info")
        if info["model"] != product.model or info.get("mcu_fw_ver") != versions[0]:
            raise AssertionError("wrong miIO model or controller version")
        if info.get("fw_ver") != self.firmware_version:
            raise AssertionError("running ESP32 version differs from application descriptor")
        logger.console(f"miIO.info ESP32 {self.firmware_version}, MCU {versions[0]}")
        mode = (2, 5) if self.profile == "za1" else (2, 4)
        settings = {(2, 1): True, product.favorite: product.levels - 1, mode: 2}
        writes = [{"siid": s, "piid": p, "value": v} for (s, p), v in settings.items()]
        self.mark()
        result = self.miio_call("set_properties", writes)
        if len(result) != len(writes) or any(row["code"] != 0 for row in result):
            raise AssertionError("LAN control refused")
        keys = [f"{s} {p}" for s, p in settings]
        sets = [
            f"{key} {json.dumps(value)}" for key, value in zip(keys, settings.values())
        ]
        self._expect("down set_properties", sets, [f"{key} 0" for key in keys])
        self._readback(settings)
        # Borrow the same particle fixture as the STM32 products suite. Never
        # start MiioHost as a host or attach it to the ESP32-facing UART.
        sensor = MiioHost()
        sensor.send_particle_sample(self.profile)
        if self.profile == "vb4":
            self.run_ms(30)
            sensor.send_particle_sample(self.profile, index=39)
        self.run_ms(60)
        particles = {(3, 6) if self.profile == "za1" else (3, 4): 20}
        if self.profile in ("meb1", "vb4"):
            particles[3, 8] = 8 if self.profile == "meb1" else 39
            particles[3, 9] = 0 if self.profile == "meb1" else 4
        self._readback(particles)
        if self.profile != "za1":
            self.mark()
            result = self.miio_call("action", {"siid": 9, "aiid": 1, "in": []})
            if result["code"] != 0:
                raise AssertionError("next mode action refused")
            self._expect("down action", ["9 1"], ["9 1 0"])
            self._readback({mode: 0})  # Favorite cycles to Auto.
        logger.console(
            f"PASS {self.profile} paired ESP32 and Embassy UART startup, service 91, LAN SET, GET and particles"
        )

    def _readback(self, settings):
        keys = [f"{s} {p}" for s, p in settings]
        reads = [{"siid": s, "piid": p} for s, p in settings]
        self.mark()
        result = self.miio_call("get_properties", reads)
        values = [
            f"{key} 0 {json.dumps(value)}"
            for key, value in zip(keys, settings.values())
        ]
        self._expect("down get_properties", keys, values)
        if len(result) != len(reads):
            raise AssertionError("missing LAN readback")
        for row, (address, value) in zip(result, settings.items()):
            if (
                (row["siid"], row["piid"]) != address
                or row["code"] != 0
                or type(row["value"]) is not type(value)
                or row["value"] != value
            ):
                raise AssertionError(f"controller readback mismatch for {address}")

    def _expect(self, command, arguments, values):
        """Check the exact transaction on the wire, even if a cached value agrees."""
        query = " ".join([command, *arguments]).encode("ascii")
        answer = " ".join(["result", *values]).encode("ascii")
        if query not in self.heard.split(b"\r"):
            raise AssertionError(f"missing UART request for {command}")
        if answer not in self.sent.split(b"\r"):
            raise AssertionError(f"missing UART result for {command}")
