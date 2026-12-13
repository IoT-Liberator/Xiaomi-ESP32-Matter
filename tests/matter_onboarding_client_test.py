"""tools/matter-onboarding.py against a host-side stand-in for a unit, on the loopback address.

The stand-in (tests/miio_lan_loopback.cpp) is the firmware's own wire codec, replay rules and
dispatcher behind a UDP socket; tools/run-host-tests.sh builds it and names it in MIIO_LOOPBACK.
Nothing here leaves the host, and the token, device id and onboarding values are synthetic.
"""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('matter_onboarding', ROOT / 'tools' / 'matter-onboarding.py')
client = importlib.util.module_from_spec(spec)
spec.loader.exec_module(client)
import miio_lan  # noqa: E402  (tools/ is on the path once the tool is loaded)

TOKEN = '000102030405060708090a0b0c0d0e0f'
DEVICE_ID = 0x12345678AABBCCDD
QR, MANUAL = 'MT:634J0GSY00KA0648G00', '34970112332'  # the SDK's example passcode and discriminator
LOOPBACK = os.environ.get('MIIO_LOOPBACK')


class CodecTest(unittest.TestCase):
    def test_aes_is_the_standards(self):
        # FIPS 197, appendix C.1.
        keys = miio_lan._round_keys(bytes(range(16)))
        block = bytes.fromhex('00112233445566778899aabbccddeeff')
        self.assertEqual(miio_lan._encrypt_block(keys, block).hex(), '69c4e0d86a7b0430d8cdb78070b4c55a')
        self.assertEqual(miio_lan._decrypt_block(keys, miio_lan._encrypt_block(keys, block)), block)
        # NIST SP 800-38A, F.2.1: CBC with chaining over two blocks.
        key = bytes.fromhex('2b7e151628aed2a6abf7158809cf4f3c')
        iv = bytes(range(16))
        plain = bytes.fromhex('6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51')
        cipher = bytes.fromhex('7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2')
        self.assertEqual(miio_lan.cbc(key, iv, plain, True), cipher)
        self.assertEqual(miio_lan.cbc(key, iv, cipher, False), plain)
        with self.assertRaises(ValueError):
            miio_lan.cbc(key, iv, plain[:-1], True)

    def test_packets_are_the_firmwares(self):
        # The golden packet of tests/miio_wire_test.c, which the unit's codec must produce.
        source = (ROOT / 'tests' / 'miio_wire_test.c').read_text()
        golden = bytes(int(value, 16) for value in re.findall(
            r'0x([0-9a-f]{2})', source.split('golden[] = {', 1)[1].split('};', 1)[0]))
        text = '{"id":7,"method":"miIO.info","params":[]}'
        self.assertEqual(miio_lan.encode(bytes(range(16)), 1234, 100, text), golden)
        self.assertEqual(miio_lan.decode(bytes(range(16)), 1234, golden), text)
        for index in range(len(golden)):
            damaged = bytearray(golden)
            damaged[index] ^= 1
            with self.assertRaises(client.MiioError):
                miio_lan.decode(bytes(range(16)), 1234, bytes(damaged))
        with self.assertRaises(client.MiioError):
            miio_lan.decode(bytes(16), 1234, golden)
        self.assertEqual(client.grouped(MANUAL), '3497-011-2332')

    def test_nothing_is_contacted_without_an_address_and_a_token(self):
        for arguments in ([], ['--address', '127.0.0.1'], ['--token', TOKEN],
                          ['--address', '127.0.0.1', '--token', 'abcd'],
                          ['--address', 'unit.example', '--token', TOKEN],
                          ['--address', '127.1', '--token', TOKEN],
                          ['--address', '127.0.0.1', '--token', TOKEN, '--keep-fabrics']):
            with mock.patch.object(socket, 'socket', side_effect=AssertionError('a socket was opened')), \
                    contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as stopped:
                client.main(arguments)
            self.assertEqual(stopped.exception.code, 2, arguments)
        # The tool and the protocol module it shares with the installer.
        text = (ROOT / 'tools' / 'matter-onboarding.py').read_text() + (ROOT / 'tools' / 'miio_lan.py').read_text()
        for word in ('SO_BROADCAST', '255.255.255.255', 'getaddrinfo', 'gethostbyname', 'urllib', 'http'):
            self.assertNotIn(word, text)
        # One UDP socket, and the only destination is the peer built from the arguments.
        self.assertEqual(text.count('socket.socket('), 1)
        self.assertEqual(text.count('.sendto('), 1)
        self.assertIn('self.socket.sendto(packet, self.peer)', text)


@unittest.skipUnless(LOOPBACK, 'MIIO_LOOPBACK names the stand-in built by tools/run-host-tests.sh')
class LoopbackTest(unittest.TestCase):
    def device(self, fabrics='0'):
        process = subprocess.Popen([LOOPBACK, TOKEN, str(DEVICE_ID), fabrics], stdout=subprocess.PIPE, text=True)
        port = int(process.stdout.readline())

        def stop():
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
                control.sendto(b'quit', ('127.0.0.1', port))
            try:
                process.wait(timeout=10)
            finally:
                process.kill()
                process.stdout.close()
        self.addCleanup(stop)
        return process, port

    def dispatched(self, process, port):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
            control.sendto(b'quit', ('127.0.0.1', port))
        return int(re.search(r'dispatched (\d+)', process.stdout.read()).group(1))

    def run_tool(self, port, *extra, token=TOKEN):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = client.main(['--address', '127.0.0.1', '--token', token, '--port', str(port),
                                '--timeout', '0.5', *extra])
        return code, out.getvalue(), err.getvalue()

    def test_prints_the_payload_of_an_uncommissioned_unit(self):
        _, port = self.device()
        code, out, err = self.run_tool(port)
        self.assertEqual((code, err), (0, ''))
        self.assertIn(f'QR code text:        {QR}\n', out)
        self.assertIn('Manual pairing code: 3497-011-2332\n', out)
        self.assertIn('Discriminator:       3840\n', out)
        self.assertIn('Commissioned:        no (0 fabric(s))\n', out)
        code, out, _ = self.run_tool(port, '--json')
        self.assertEqual(json.loads(out), {'qr': QR, 'manual': MANUAL, 'discriminator': 3840,
                                           'commissioned': False, 'fabrics': 0})

    def test_a_commissioned_unit_still_answers_its_owner(self):
        _, port = self.device('3')
        code, out, _ = self.run_tool(port)
        self.assertEqual(code, 0)
        self.assertIn('Commissioned:        yes (3 fabric(s))\n', out)
        self.assertIn(QR, out)

    def test_a_unit_without_a_payload_says_the_method_does_not_exist(self):
        _, port = self.device('none')
        code, out, err = self.run_tool(port)
        self.assertEqual((code, out), (1, ''))
        self.assertIn('Method not implemented (-32601)', err)
        self.assertIn('no payload to give', err)

    def test_the_wrong_token_gets_no_answer_and_nothing_is_dispatched(self):
        process, port = self.device()
        code, out, err = self.run_tool(port, token='ff' + TOKEN[2:])
        self.assertEqual((code, out), (1, ''))
        self.assertIn('No answer', err)
        self.assertNotIn('MT:', err)
        self.assertEqual(self.dispatched(process, port), 0)

    def test_discovery_gives_neither_token_nor_payload(self):
        _, port = self.device()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(2)
            sock.sendto(miio_lan.HELLO, ('127.0.0.1', port))
            answer = sock.recv(4096)
        self.assertEqual(len(answer), 32)
        self.assertEqual(answer[4:12], DEVICE_ID.to_bytes(8, 'big'))
        self.assertEqual(answer[16:], b'\xff' * 16)
        self.assertNotIn(bytes.fromhex(TOKEN), answer)

    def reset(self, port, *extra):
        # The unit's restart is played by the stand-in at once; nothing is waited for here.
        with mock.patch.object(miio_lan.time, 'sleep', lambda seconds: None):
            return self.run_tool(port, '--reset', '--json', *extra)

    def test_reset_gives_a_new_payload(self):
        process, port = self.device()
        code, out, err = self.reset(port)
        self.assertEqual(code, 0, err)
        self.assertIn('restarts in 4 s', err)
        new = json.loads(out)
        self.assertNotEqual(new['manual'], MANUAL)
        self.assertNotEqual(new['qr'], QR)
        self.assertEqual((new['discriminator'], new['fabrics']), (3841, 0))
        # The old payload is gone; reading again gives the new one.
        code, out, _ = self.run_tool(port, '--json')
        self.assertEqual(json.loads(out), new)
        # Read, reset, read the new one, read again.
        self.assertEqual(self.dispatched(process, port), 4)

    def test_a_commissioned_unit_needs_keep_fabrics_and_keeps_them(self):
        _, port = self.device('2')
        code, out, err = self.reset(port)
        self.assertEqual((code, out), (1, ''))
        self.assertIn('-32602', err)
        self.assertIn('--keep-fabrics', err)
        code, out, _ = self.run_tool(port, '--json')
        self.assertEqual(json.loads(out)['manual'], MANUAL)  # nothing changed
        code, out, err = self.reset(port, '--keep-fabrics')
        self.assertEqual(code, 0, err)
        self.assertIn('Its 2 fabric(s) stay', err)
        self.assertEqual(json.loads(out)['fabrics'], 2)
        self.assertNotEqual(json.loads(out)['manual'], MANUAL)

    def test_a_unit_that_comes_back_with_the_old_payload(self):
        _, port = self.device('0:stuck')
        unit = client.Unit('127.0.0.1', bytes.fromhex(TOKEN), port, timeout=0.5)
        self.addCleanup(unit.close)
        before = miio_lan.onboarding(unit)
        self.assertEqual(miio_lan.reset_onboarding(unit, before)['restart'], 4)
        now = [0.0]

        def sleep(seconds):
            now[0] += seconds
        connect = lambda: client.Unit('127.0.0.1', bytes.fromhex(TOKEN), port, timeout=0.5)  # noqa: E731
        with self.assertRaises(client.MiioError) as failed:
            miio_lan.await_onboarding(connect, before, 4, timeout=30, clock=lambda: now[0], sleep=sleep)
        self.assertEqual(failed.exception.code, 'unchanged')
        # A unit that does not answer at all: the wait ends at its deadline.
        silent = lambda: client.Unit('127.0.0.1', bytes.fromhex('ff' + TOKEN[2:]), port, timeout=0.05)  # noqa: E731
        now[0] = 0.0
        with self.assertRaises(client.MiioError) as failed:
            miio_lan.await_onboarding(silent, before, 4, timeout=10, poll=5, clock=lambda: now[0], sleep=sleep)
        self.assertIsNone(failed.exception.code)
        self.assertIn('in time', str(failed.exception))

    def test_replay_and_stale_requests(self):
        process, port = self.device()
        unit = client.Unit('127.0.0.1', bytes.fromhex(TOKEN), port, timeout=0.5)
        self.addCleanup(unit.close)
        unit.hello()
        request = lambda number, stamp: miio_lan.encode(  # noqa: E731
            unit.token, unit.device_id, stamp,
            json.dumps({'id': number, 'method': 'matter.get_onboarding'}, separators=(',', ':')))
        first = request(41, unit.stamp)
        answer = unit.exchange(first)
        self.assertEqual(json.loads(miio_lan.decode(unit.token, unit.device_id, answer))['result']['qr'], QR)
        # The same datagram again: the stored answer, byte for byte, and no second dispatch.
        self.assertEqual(unit.exchange(first), answer)
        # After another request, the old datagram is refused as a repetition.
        other = json.loads(unit.exchange_text(request(42, unit.stamp)))
        self.assertEqual(other['result']['manual'], MANUAL)
        refused = json.loads(unit.exchange_text(first))
        self.assertEqual(refused['error']['code'], -32001)
        self.assertNotIn('result', refused)
        # The same request id in a new datagram is a new request, as from a client that started
        # again and counts its ids from 1 once more.
        again = json.loads(unit.exchange_text(request(41, unit.stamp + 1)))
        self.assertEqual(again['result']['qr'], QR)
        # An old datagram that only reads is answered again: two clients started in the same second
        # send the same miIO.info.
        info = miio_lan.encode(unit.token, unit.device_id, unit.stamp,
                               '{"id":1,"method":"miIO.info","params":[]}')
        self.assertIn('result', json.loads(miio_lan.decode(unit.token, unit.device_id, unit.exchange(info))))
        unit.exchange_text(request(43, unit.stamp))
        self.assertIn('result', json.loads(miio_lan.decode(unit.token, unit.device_id, unit.exchange(info))))
        # A request stamped outside the unit's 30-second window is not answered at all.
        for stale in (unit.stamp - 31, unit.stamp + 120):
            with self.assertRaises(client.MiioError):
                unit.exchange(request(50, stale))
        # A request for another device id, or damaged in transit, is not answered either.
        foreign = miio_lan.encode(unit.token, unit.device_id + 1, unit.stamp,
                                '{"id":51,"method":"matter.get_onboarding"}')
        with self.assertRaises(client.MiioError):
            unit.exchange(foreign)
        damaged = bytearray(request(52, unit.stamp))
        damaged[-1] ^= 1
        with self.assertRaises(client.MiioError):
            unit.exchange(bytes(damaged))
        self.assertEqual(self.dispatched(process, port), 6)


if __name__ == '__main__':
    unittest.main()
