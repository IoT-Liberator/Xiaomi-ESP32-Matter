#!/usr/bin/env python3
"""A passive virtual Bluetooth LE controller for esp-emu (`--ble-hci tcp:127.0.0.1:PORT`).

The ESP32 image needs a controller behind its VHCI driver: without one esp-emu does not intercept
the controller and the image panics in the controller task. This one only answers the host's
commands (Google Bumble's Controller); nobody scans, connects or reads, so the image's heap is the
heap of an idle unit. Requires `pip install bumble` (version pinned in sim/e2e/emu/requirements.txt).
The four LL-privacy commands NimBLE sends at start are not implemented by Bumble; they are
acknowledged with success, as esp-emu's own tools/bumble_test.py does.
"""
import asyncio
import sys

from bumble import hci
from bumble.controller import Controller
from bumble.link import LocalLink
from bumble.transport import open_transport


def _ack(self, command):
    params = hci.HCI_GenericReturnParameters(data=bytes([0]))
    if isinstance(command, hci.HCI_SyncCommand):
        return params
    self.send_hci_packet(hci.HCI_Command_Complete_Event(
        num_hci_command_packets=1, command_opcode=command.op_code, return_parameters=params))
    return None


async def main(port, controller_class=Controller):
    transport = await open_transport('tcp-server:127.0.0.1:%d' % port)
    for name in ('on_hci_le_set_privacy_mode_command', 'on_hci_le_clear_resolving_list_command',
                 'on_hci_le_add_device_to_resolving_list_command',
                 'on_hci_le_remove_device_from_resolving_list_command'):
        if not hasattr(controller_class, name):
            setattr(controller_class, name, _ack)
    controller_class('esp-emu', host_source=transport.source, host_sink=transport.sink,
                     link=LocalLink(), public_address='00:11:22:33:44:55')
    port = transport.server.sockets[0].getsockname()[1]
    print('controller on tcp-server:127.0.0.1:%d' % port, flush=True)
    await asyncio.Event().wait()


if __name__ == '__main__':
    asyncio.run(main(int(sys.argv[1]) if len(sys.argv) > 1 else 9544))
