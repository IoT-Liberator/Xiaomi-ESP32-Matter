"""MIIO LAN, the client side: the framing of main/miio_wire.c and one unit at one address.

Used by tools/matter-onboarding.py. Standard library only.
The AES below is for this protocol's packets, not a general implementation: it is not
constant-time. Nothing here discovers, broadcasts or resolves a name; a Unit talks to the one
address it was given.
"""
import hashlib
import itertools
import json
import socket
import struct
import time

PORT = 54321
HELLO = bytes.fromhex('21310020') + b'\xff' * 28


class MiioError(Exception):
    """What a unit answered, or that it did not. `code` is the unit's error code, if it gave one."""

    def __init__(self, message, code=None):
        super().__init__(message)
        self.code = code


# A unit refuses a request id it saw from the same address in the last 120 seconds, so the ids
# of one process never repeat, and those of the next process start higher.
_request_ids = itertools.count(int(time.time() * 1000) % 2_000_000_000 + 1)


# ---- AES-128 in CBC mode (FIPS 197), enough for the MIIO framing ----
def _tables():
    box, p, q = [0] * 256, 1, 1
    while True:
        p ^= ((p << 1) ^ (0x1B if p & 0x80 else 0)) & 0xFF
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        rotated = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4)
        box[p] = (rotated ^ 0x63) & 0xFF
        if p == 1:
            break
    box[0] = 0x63
    inverse = [0] * 256
    for index, value in enumerate(box):
        inverse[value] = index
    return box, inverse


SBOX, INVERSE_SBOX = _tables()


def _multiply(a, b):
    result = 0
    while b:
        if b & 1:
            result ^= a
        a = ((a << 1) ^ (0x1B if a & 0x80 else 0)) & 0xFF
        b >>= 1
    return result


def _round_keys(key):
    words = [list(key[i:i + 4]) for i in range(0, 16, 4)]
    constant = 1
    for index in range(4, 44):
        word = list(words[index - 1])
        if index % 4 == 0:
            word = [SBOX[byte] for byte in word[1:] + word[:1]]
            word[0] ^= constant
            constant = _multiply(constant, 2)
        words.append([a ^ b for a, b in zip(words[index - 4], word)])
    return [sum(words[4 * r:4 * r + 4], []) for r in range(11)]


def _shift(state, inverse=False):
    # The state is column-major: byte r + 4c is row r of column c.
    return [state[(r + 4 * ((c - r if inverse else c + r) % 4))] for c in range(4) for r in range(4)]


def _mix(state, factors):
    result = []
    for column in range(0, 16, 4):
        for row in range(4):
            value = 0
            for k in range(4):
                value ^= _multiply(state[column + k], factors[(k - row) % 4])
            result.append(value)
    return result


def _encrypt_block(keys, block):
    state = [a ^ b for a, b in zip(block, keys[0])]
    for round_number in range(1, 11):
        state = _shift([SBOX[byte] for byte in state])
        if round_number < 10:
            state = _mix(state, (2, 3, 1, 1))
        state = [a ^ b for a, b in zip(state, keys[round_number])]
    return bytes(state)


def _decrypt_block(keys, block):
    state = [a ^ b for a, b in zip(block, keys[10])]
    for round_number in range(9, -1, -1):
        state = [INVERSE_SBOX[byte] for byte in _shift(state, inverse=True)]
        state = [a ^ b for a, b in zip(state, keys[round_number])]
        if round_number:
            state = _mix(state, (14, 11, 13, 9))
    return bytes(state)


def cbc(key, iv, data, encrypt):
    if len(key) != 16 or len(iv) != 16 or len(data) % 16:
        raise ValueError('AES-128-CBC needs a 16-byte key and vector and whole blocks')
    keys, previous, result = _round_keys(key), iv, b''
    for offset in range(0, len(data), 16):
        block = data[offset:offset + 16]
        if encrypt:
            previous = _encrypt_block(keys, bytes(a ^ b for a, b in zip(block, previous)))
            result += previous
        else:
            result += bytes(a ^ b for a, b in zip(_decrypt_block(keys, block), previous))
            previous = block
    return result


# ---- MIIO LAN framing: main/miio_wire.c is the unit's side of the same bytes ----
def _keys(token):
    key = hashlib.md5(token).digest()
    return key, hashlib.md5(key + token).digest()


def encode(token, device_id, stamp, text):
    plain = text.encode()
    padding = 16 - len(plain) % 16
    key, iv = _keys(token)
    body = cbc(key, iv, plain + bytes([padding]) * padding, True)
    header = struct.pack('>HHQI', 0x2131, 32 + len(body), device_id, stamp & 0xFFFFFFFF)
    return header + hashlib.md5(header + token + body).digest() + body


def decode(token, device_id, packet):
    """The JSON text of a packet from this unit, or MiioError when it is not authentic."""
    if len(packet) < 48 or (len(packet) - 32) % 16:
        raise MiioError('Malformed answer')
    magic, length, sender, _stamp = struct.unpack('>HHQI', packet[:16])
    if magic != 0x2131 or length != len(packet) or sender != device_id:
        raise MiioError('Malformed answer')
    if hashlib.md5(packet[:16] + token + packet[32:]).digest() != packet[16:32]:
        raise MiioError('The answer is not authenticated with this token')
    key, iv = _keys(token)
    plain = cbc(key, iv, packet[32:], False)
    padding = plain[-1]
    if not 1 <= padding <= 16 or plain[-padding:] != bytes([padding]) * padding:
        raise MiioError('Malformed answer')
    return plain[:-padding].rstrip(b'\0').decode()


class Unit:
    """One unit at one address. Nothing is sent before hello()."""

    def __init__(self, address, token, port=PORT, timeout=3.0, bind=None):
        if len(token) != 16:
            raise ValueError('The LAN token has 16 bytes')
        self.peer, self.token, self.timeout = (address, port), token, timeout
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.settimeout(timeout)
        if bind:
            # The unit downloads only from the address its caller has: send from that one.
            self.socket.bind((bind, 0))
        self.device_id = self.stamp = self.since = self.request_id = None

    def close(self):
        self.socket.close()

    def exchange(self, packet):
        self.socket.sendto(packet, self.peer)
        try:
            while True:
                answer, sender = self.socket.recvfrom(4096)
                if sender[0] == self.peer[0]:
                    return answer
        except socket.timeout:
            raise MiioError('No answer') from None

    def hello(self):
        answer = self.exchange(HELLO)
        if len(answer) != 32 or answer[:4] != bytes.fromhex('21310020'):
            raise MiioError('Not a MIIO device')
        self.device_id, self.stamp = struct.unpack('>QI', answer[4:16])
        self.since = time.monotonic()

    def call(self, method, params=None):
        if self.device_id is None:
            self.hello()
        self.request_id = next(_request_ids) % 0x7FFFFFFF + 1
        request = {'id': self.request_id, 'method': method}
        if params is not None:
            request['params'] = params
        stamp = self.stamp + int(time.monotonic() - self.since)
        text = self.exchange_text(encode(self.token, self.device_id, stamp, json.dumps(request, separators=(',', ':'))))
        answer = json.loads(text)
        if answer.get('id') != self.request_id:
            raise MiioError('The answer belongs to another request')
        if 'error' in answer:
            error = answer['error']
            raise MiioError(f'{error.get("message", "error")} ({error.get("code")})', error.get('code'))
        return answer.get('result')

    def exchange_text(self, packet):
        return decode(self.token, self.device_id, self.exchange(packet))


def onboarding(unit):
    """The Matter onboarding payload of a unit (`matter.get_onboarding`, docs/MIIO_LAN.md)."""
    result = unit.call('matter.get_onboarding')
    if (not isinstance(result, dict) or not isinstance(result.get('qr'), str) or not result['qr'].startswith('MT:')
            or not isinstance(result.get('manual'), str) or not result['manual'].isdigit()):
        raise MiioError('Unexpected answer')
    return result


def grouped(manual):
    """An 11-digit manual pairing code as commissioners show it: 4-3-4."""
    return f'{manual[:4]}-{manual[4:7]}-{manual[7:]}' if len(manual) == 11 else manual


def reset_onboarding(unit, current, keep_fabrics=False):
    """Ask the unit for a new onboarding payload (`matter.reset_onboarding`, docs/MIIO_LAN.md).

    `current` is the payload just read from the unit: its manual code is the confirmation the unit
    asks for. A commissioned unit refuses unless `keep_fabrics` is set; its fabrics stay either
    way. The unit restarts and draws the new values at that start. Returns its answer:
    {'fabrics': n, 'restart': seconds until the restart}.
    """
    params = {'confirm': current['manual']}
    if keep_fabrics:
        params['keep_fabrics'] = True
    result = unit.call('matter.reset_onboarding', params)
    if not isinstance(result, dict) or not isinstance(result.get('restart'), int):
        raise MiioError('Unexpected answer')
    return result


def await_onboarding(connect, before, restart, timeout=180.0, poll=2.0, clock=None, sleep=None):
    """After reset_onboarding(): wait for the restart and read the new payload.

    `connect()` gives a fresh Unit for every look: after its restart the unit has a new clock and
    a new request cache. Returns the new payload. MiioError when the unit is not back in time, or
    is back with the payload it had (code 'unchanged'): its start could not draw a new record,
    and it tries again at every start.
    """
    clock, sleep = clock or time.monotonic, sleep or time.sleep
    asked = clock()
    sleep(restart)
    deadline = asked + restart + timeout
    while True:
        unit = connect()
        try:
            payload = onboarding(unit)
            if payload['manual'] != before['manual'] or payload['qr'] != before['qr']:
                return payload
            info = unit.call('miIO.info')
            life = info.get('life') if isinstance(info, dict) else None
            if isinstance(life, int) and not isinstance(life, bool) and life < clock() - asked:
                raise MiioError('The unit restarted and still has the payload it had: its start could not '
                                'draw a new record. It tries again at every start.', 'unchanged')
        except MiioError as error:
            if error.code is not None:
                raise
        finally:
            unit.close()
        if clock() >= deadline:
            raise MiioError('The unit did not come back with a new payload in time')
        sleep(poll)
