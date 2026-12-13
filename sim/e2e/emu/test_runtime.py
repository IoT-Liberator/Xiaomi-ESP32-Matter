"""Contract of the external MCU interface. No ESP-IDF build or Renode installation needed."""
import socket
import unittest
from unittest.mock import Mock, patch

from sim.e2e.emu.runtime import EspEmu


class RuntimeTest(unittest.TestCase):
    def setUp(self):
        self.esp = EspEmu('esp-emu', 'unit.bin', 'unit.efuse', 'another_product.elf')
        self.addCleanup(self.esp.close)

    def test_external_mcu_needs_no_lan_forward(self):
        args = self.esp.command
        self.assertEqual(args[args.index('--elf') + 1], 'another_product.elf')
        self.assertEqual(args[args.index('--net') + 1], 'user,net=10.0.2.0/24,restrict=yes,dns=127.0.0.1')
        lan = EspEmu('emu', 'flash', 'efuse', 'app', miio_port=12345, download=True)
        self.assertIn('user,net=10.0.2.0/24,dns=127.0.0.1,hostfwd=udp:127.0.0.1:12345-:54321', lan.command)

    def test_macos_downloads_keep_http_local(self):
        with patch('sys.platform', 'darwin'):
            mac = EspEmu('/path with spaces/emu', 'flash', 'efuse', 'app', download=True)
            plain = EspEmu('emu', 'flash', 'efuse', 'app')
        self.assertEqual(mac.command[:2], ['/usr/bin/sandbox-exec', '-p'])
        self.assertIn('(deny network-bind (local udp "*:5353"))', mac.command[2])
        self.assertIn('(deny network-outbound (require-not (remote ip "localhost:*")))', mac.command[2])
        self.assertEqual(mac.command[3], '/path with spaces/emu')
        self.assertEqual(plain.command[0], 'emu')
        with patch('sys.platform', 'linux'):
            linux = EspEmu('emu', 'flash', 'efuse', 'app', download=True)
        self.assertEqual(linux.command[0], 'emu')

    def test_duplex_uart_preserves_fragments(self):
        self.esp.uart1, peer = socket.socketpair()
        self.esp.uart1.setblocking(False)
        with peer:
            self.esp.send(b'get_down\r')
            self.assertEqual(peer.recv(9), b'get_down\r')
            self.assertEqual(self.esp.recv(), b'')
            for fragment in [b'down get_', b'properties 2 1\r']:
                peer.sendall(fragment)
                self.assertEqual(self.esp.recv(), fragment)
        with self.assertRaises(ConnectionError):
            self.esp.recv()

    def test_clock_waits_for_each_grant(self):
        wire = self.esp.wire = Mock()
        wire.recv.side_effect = [('ack', b''), ('time', b'a'), ('status', b''), ('time', b'b'), (None, None)]
        wire.time_waiting.side_effect = [None, 1562, None, 2_501_562]
        self.esp._wait_for_clock()
        self.assertEqual(self.esp.now_ns, 1562)
        self.esp.advance(0)
        self.esp.advance(0.0000001)
        wire.send.assert_not_called()
        self.esp.advance(2.5)
        wire.time_grant.assert_called_once_with(2_500_000)
        wire.send.assert_called_once_with(self.esp.cosim, wire.time_grant.return_value)
        self.assertEqual(self.esp.now_ns, 2_501_562)
        with self.assertRaises(ConnectionError):
            self.esp.advance(1)

    def test_product_controller_is_local_to_one_simulation(self):
        args = ['python', '-m', 'test.radio', 'directory with spaces/observation']
        esp = EspEmu('emu', 'flash', 'efuse', 'app', ble_controller=args)
        controller = Mock()
        controller.stdout.readline.return_value = b'controller on tcp-server:127.0.0.1:10013\n'
        with patch('sim.e2e.emu.runtime._cosim'), patch('subprocess.Popen',
                side_effect=[controller, FileNotFoundError('esp-emu')]) as spawn:
            with self.assertRaises(FileNotFoundError):
                esp.start()
        self.assertEqual(spawn.call_args_list[0].args[0], args)
        self.assertIn('tcp:127.0.0.1:10013', spawn.call_args_list[1].args[0])
        self.assertTrue(self.esp.ble_command[1].endswith('ble_controller.py'))
        self.assertEqual(self.esp.ble_command[-1], '0')
        controller.terminate.assert_called_once()

    def test_failed_launch_stops_controller(self):
        controller = Mock()
        controller.stdout.readline.return_value = b'controller on tcp-server:127.0.0.1:9544\n'
        with patch('sim.e2e.emu.runtime._cosim'), patch('subprocess.Popen',
                side_effect=[controller, FileNotFoundError('esp-emu')]):
            with self.assertRaises(FileNotFoundError):
                self.esp.start()
        controller.terminate.assert_called_once()
        controller.wait.assert_called_once()
        controller.stdout.close.assert_called_once()
