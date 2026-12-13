#!/usr/bin/env python3
"""Write main/attestation_common_data.c: the test attestation every stock-layout unit presents.

Units that generate their own factory record (docs/FACTORY_DATA.md) carry no per-device
attestation. They all present one chain, taken unchanged from the pinned connectedhomeip
(sdk-versions.json): the development device attestation certificate that tree publishes for
this project's test vendor and product id, with its private key, the test product attestation
intermediate above it and the test certification declaration. That intermediate chains to the
SDK's test product attestation authority ("Matter Test PAA", no vendor id).

THE PRIVATE KEY IS PUBLIC. It is in every copy of connectedhomeip and, through this file, in
every image of the stock layout. The chain says "development firmware for this vendor and
product id", never which unit, and never that anything was certified.

Nothing is drawn at random: the output is a function of the SDK files, so running this again on
the pinned tree reproduces the committed file byte for byte (--check). It refuses any chain that
does not verify up to the test authority, whose identity is fixed below, so it cannot be pointed
at a production authority by accident.

    tools/gen-common-attestation.py --sdk "$ESP_MATTER_PATH/connectedhomeip/connectedhomeip" [--check]
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'main' / 'attestation_common_data.c'
ATTESTATION = 'credentials/test/attestation'
DECLARATIONS = 'credentials/test/certification-declaration'
# SHA-256 of the DER certificate of the SDK's test product attestation authority. A chain that
# does not end there is refused.
TEST_PAA_SHA256 = '178632f8f235c0fa6a820de1d4c9b69568e2d16b7c2912b22f056136df75babc'
TEST_PAA_SUBJECT_KEY_ID = '785ce705b86b8f4e6fc793aa60cb43ea696882d5'
# The first of the development certificates the SDK publishes per product id; it is the one its
# own example credentials provider presents for this product id.
DAC_SERIAL = '0008'
P256_OID = bytes.fromhex('06082a8648ce3d030107')


def openssl(*arguments, data=None):
    result = subprocess.run(('openssl',) + arguments, input=data, capture_output=True)
    if result.returncode:
        raise ValueError(f'openssl {arguments[0]} failed: {result.stderr.decode(errors="replace").strip()}')
    return result.stdout


def project_ids(defaults_text):
    """Vendor and product id of the image, as four upper-case hexadecimal digits each."""
    ids = []
    for option in ('CONFIG_DEVICE_VENDOR_ID', 'CONFIG_DEVICE_PRODUCT_ID'):
        match = re.search(rf'^{option}=(\S+)$', defaults_text, re.MULTILINE)
        if not match:
            raise ValueError(f'{option} is not set in sdkconfig.defaults')
        ids.append(f'{int(match.group(1), 0):04X}')
    return tuple(ids)


def raw_key(der):
    """Private scalar and uncompressed public point of a SEC 1 P-256 private key file."""
    if (len(der) != 121 or der[:7] != bytes.fromhex('30770201010420') or der[39:41] != b'\xa0\x0a'
            or der[41:51] != P256_OID or der[51:56] != bytes.fromhex('a144034200') or der[56] != 4):
        raise ValueError('Not a SEC 1 P-256 private key with its public key')
    return der[7:39], der[56:121]


def pem(kind, der):
    return openssl('x509' if kind == 'cert' else 'ec', '-inform', 'DER', '-outform', 'PEM', data=der)


def subject_ids(certificate_der):
    """Matter vendor and product id attributes of a certificate subject, upper case."""
    text = openssl('x509', '-inform', 'DER', '-noout', '-subject', '-nameopt', 'oid,sep_comma_plus',
                   data=certificate_der).decode()
    vendor = re.search(r'1\.3\.6\.1\.4\.1\.37244\.2\.1=([0-9A-Fa-f]{4})', text)
    product = re.search(r'1\.3\.6\.1\.4\.1\.37244\.2\.2=([0-9A-Fa-f]{4})', text)
    return (vendor.group(1).upper() if vendor else None, product.group(1).upper() if product else None)


def key_id(certificate_der, which):
    """Subject ('subject') or authority ('authority') key identifier as lower-case hex."""
    text = openssl('x509', '-inform', 'DER', '-noout', '-ext', f'{which}KeyIdentifier',
                   data=certificate_der).decode()
    match = re.search(r'((?:[0-9A-F]{2}:){19}[0-9A-F]{2})', text)
    if not match:
        raise ValueError(f'Certificate has no {which} key identifier')
    return match.group(1).replace(':', '').lower()


def public_point(certificate_der):
    """Uncompressed P-256 public key of a certificate."""
    spki = openssl('pkey', '-pubin', '-outform', 'DER',
                   data=openssl('x509', '-inform', 'DER', '-noout', '-pubkey', data=certificate_der))
    if len(spki) != 91 or spki[26] != 4:
        raise ValueError('Certificate does not carry a P-256 public key')
    return spki[26:]


def key_matches(private, public):
    """The public point is the one the private scalar yields."""
    # From the scalar alone: a public key stored beside it would not be checked against it.
    scalar_only = bytes.fromhex('30310201010420') + private + b'\xa0\x0a' + P256_OID
    derived = openssl('ec', '-inform', 'DER', '-pubout', '-outform', 'DER', data=scalar_only)
    return derived[-65:] == public


def verify_chain(leaf_der, issuers_der):
    """True when each certificate is signed by the next; the last of `issuers_der` is the anchor."""
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        (folder / 'leaf.pem').write_bytes(pem('cert', leaf_der))
        (folder / 'anchor.pem').write_bytes(pem('cert', issuers_der[-1]))
        (folder / 'between.pem').write_bytes(b''.join(pem('cert', der) for der in issuers_der[:-1]))
        command = ['openssl', 'verify', '-partial_chain', '-no_check_time', '-CAfile', str(folder / 'anchor.pem')]
        if len(issuers_der) > 1:
            command += ['-untrusted', str(folder / 'between.pem')]
        return subprocess.run(command + [str(folder / 'leaf.pem')], capture_output=True).returncode == 0


def declaration_content(declaration_der):
    """The TLV payload of a certification declaration (CMS signed data), signature not checked."""
    with tempfile.TemporaryDirectory() as temporary:
        source = Path(temporary) / 'declaration.der'
        source.write_bytes(declaration_der)
        asn1 = openssl('asn1parse', '-inform', 'DER', '-in', str(source)).decode()
    # The encapsulated content is the first OCTET STRING of the structure.
    match = re.search(r'OCTET STRING\s+\[HEX DUMP\]:([0-9A-F]+)', asn1)
    if not match:
        raise ValueError('Certification declaration has no content')
    return bytes.fromhex(match.group(1))


def declaration_covers(content, vendor, product):
    """Vendor id (context tag 1) and product id (in the array of context tag 2) of the TLV."""
    vendor_le = bytes.fromhex(vendor)[::-1]
    product_le = bytes.fromhex(product)[::-1]
    start = content.find(b'\x36\x02')
    end = content.find(b'\x18', start)
    return (b'\x25\x01' + vendor_le in content and start >= 0 and end > start
            and b'\x05' + product_le in content[start:end])


def check(parts, vendor, product, authority_der=None):
    """Problems of a chain as text lines; none when it is the test chain for these ids."""
    problems = []
    private, public = parts['dac_private_key'], parts['dac_public_key']
    if len(private) != 32 or len(public) != 65 or public[0] != 4:
        return ['The key is not a raw P-256 key pair']
    if subject_ids(parts['dac']) != (vendor, product):
        problems.append(f'The device certificate is not for vendor {vendor}, product {product}')
    if subject_ids(parts['pai'])[0] != vendor or subject_ids(parts['pai'])[1] not in (None, product):
        problems.append(f'The intermediate certificate is not for vendor {vendor}, product {product}')
    if public_point(parts['dac']) != public:
        problems.append('The public key is not the one in the device certificate')
    if not key_matches(private, public):
        problems.append('The private key does not belong to the public key')
    if not verify_chain(parts['dac'], [parts['pai']]):
        problems.append('The device certificate is not signed by the intermediate')
    if key_id(parts['pai'], 'authority') != TEST_PAA_SUBJECT_KEY_ID:
        problems.append('The intermediate is not issued by the SDK test authority')
    if authority_der is not None:
        if hashlib.sha256(authority_der).hexdigest() != TEST_PAA_SHA256:
            problems.append('The authority is not the SDK test authority')
        elif not verify_chain(parts['dac'], [parts['pai'], authority_der]):
            problems.append('The chain does not verify up to the SDK test authority')
    if not declaration_covers(declaration_content(parts['cd']), vendor, product):
        problems.append(f'The certification declaration does not cover vendor {vendor}, product {product}')
    return problems


def from_sdk(sdk, vendor, product):
    attestation = sdk / ATTESTATION
    stem = f'Chip-Test-DAC-{vendor}-{product}-{DAC_SERIAL}'
    private, public = raw_key((attestation / f'{stem}-Key.der').read_bytes())
    parts = {'dac': (attestation / f'{stem}-Cert.der').read_bytes(),
             'pai': (attestation / f'Chip-Test-PAI-{vendor}-{product}-Cert.der').read_bytes(),
             'cd': (sdk / DECLARATIONS / f'Chip-Test-CD-{vendor}-{product}.der').read_bytes(),
             'dac_private_key': private, 'dac_public_key': public}
    return parts, (attestation / 'Chip-Test-PAA-NoVID-Cert.der').read_bytes()


def array(name, data):
    lines = [f'const uint8_t attestation_common_{name}[] = {{']
    for offset in range(0, len(data), 12):
        lines.append('    ' + ', '.join(f'0x{byte:02x}' for byte in data[offset:offset + 12]) + ',')
    lines.append('};')
    lines.append(f'const size_t attestation_common_{name}_size = sizeof(attestation_common_{name});')
    return '\n'.join(lines)


def render(parts, vendor, product, sdk_commit):
    digest = {name: hashlib.sha256(data).hexdigest() for name, data in parts.items()}
    return f'''/* Generated by tools/gen-common-attestation.py. Do not edit: run the tool again
 * (docs/FACTORY_DATA.md). Source: connectedhomeip {sdk_commit}.
 *
 * TEST ATTESTATION, COMMON TO ALL UNITS. THE PRIVATE KEY BELOW IS PUBLIC.
 *
 * Every image built for the stock partition layout contains this chain and this key, and so
 * does every copy of connectedhomeip: it is the development certificate that SDK publishes for
 * vendor 0x{vendor}, product 0x{product} ("Matter Test DAC {DAC_SERIAL}"). Any unit, and anyone who has
 * the image or the SDK, can present it. It tells a commissioner "development firmware of this
 * vendor and product id", never which unit, and it certifies nothing: commissioners warn about
 * an uncertified device (docs/SECURITY_NOTES.md, SEC-03). It chains to the SDK's test product
 * attestation authority and must never be replaced by, or signed under, a production one.
 *
 * SHA-256 of each item:
 *   dac              {digest['dac']}
 *   pai              {digest['pai']}
 *   cd               {digest['cd']}
 *   dac_public_key   {digest['dac_public_key']}
 * The test authority above them, which is not in the image:
 *                    {TEST_PAA_SHA256}
 */
#include "attestation_common.h"

/* clang-format off */

/* Device attestation certificate, DER. */
{array('dac', parts['dac'])}

/* Product attestation intermediate certificate, DER. */
{array('pai', parts['pai'])}

/* Certification declaration, CMS. */
{array('cd', parts['cd'])}

/* Public key of the device attestation certificate, uncompressed point. */
{array('dac_public_key', parts['dac_public_key'])}

/* Private key of the device attestation certificate. Public knowledge: see above. */
{array('dac_private_key', parts['dac_private_key'])}
/* clang-format on */
'''


def parse(text):
    """The arrays of a generated file as bytes, by name."""
    parts = {}
    for name, body in re.findall(r'const uint8_t attestation_common_(\w+)\[\] = \{([^}]*)\};', text):
        parts[name] = bytes(int(token, 16) for token in re.findall(r'0x([0-9a-f]{2})', body))
    return parts


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--sdk', type=Path, required=True, help='connectedhomeip checkout at the pinned commit')
    parser.add_argument('--check', action='store_true', help='fail when the committed file differs; write nothing')
    args = parser.parse_args()
    vendor, product = project_ids((ROOT / 'sdkconfig.defaults').read_text())
    try:
        parts, authority = from_sdk(args.sdk, vendor, product)
        problems = check(parts, vendor, product, authority)
    except (OSError, ValueError) as error:
        raise SystemExit(f'Common attestation: {error}')
    if problems:
        raise SystemExit('Common attestation refused:\n' + '\n'.join(problems))
    commit = json.loads((ROOT / 'sdk-versions.json').read_text())['connectedhomeip']['commit']
    text = render(parts, vendor, product, commit)
    if args.check:
        if OUTPUT.read_text() != text:
            raise SystemExit(f'{OUTPUT.relative_to(ROOT)} is not what the pinned SDK yields; run this tool without --check')
        print('Common attestation: the committed file is what the SDK yields')
        return
    OUTPUT.write_text(text)
    print(f'Wrote {OUTPUT.relative_to(ROOT)}')


if __name__ == '__main__':
    sys.exit(main())
