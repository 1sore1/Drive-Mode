# SPDX-License-Identifier: MPL-2.0
from pathlib import Path
import sys
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.verify_package import verify
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import rsa

class PackageSecurity(unittest.TestCase):
    edition = "basic"
    version = "0.0.1"
    def setUp(self):
        package = ROOT / f'build/drivemode-{self.edition}-{self.version}.nbt'
        if not package.is_file():
            self.skipTest(f'{package.name} not built')
        self.data = package.read_bytes()
        self.public = (ROOT / 'release/developer-public.pem').read_bytes()

    def test_valid(self):
        self.assertEqual(verify(self.data, self.public)['app'], 'drivemode-' + self.edition)

    def test_tampering(self):
        for offset in [0, 8, 24, 50, len(self.data) - 1]:
            with self.subTest(offset=offset):
                changed = bytearray(self.data); changed[offset] ^= 1
                with self.assertRaises((ValueError, InvalidSignature)):
                    verify(bytes(changed), self.public)

    def test_truncation_and_append(self):
        for changed in [self.data[:10], self.data[:-1], self.data + b'\0']:
            with self.assertRaises(ValueError): verify(changed, self.public)

    def test_wrong_signer(self):
        wrong = rsa.generate_private_key(public_exponent=65537, key_size=3072).public_key()
        with self.assertRaises(InvalidSignature):
            verify(self.data, wrong.public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))

class LivePackageSecurity(PackageSecurity):
    edition = 'live'

class ReleasePackageSecurity(PackageSecurity):
    edition = 'diagnostics'
    version = '0.1.0'
    sequence = '1000'

    def test_release_artwork_and_sequence(self):
        icon = (ROOT / 'release/icon.png').read_bytes()
        fields = verify(self.data, self.public, expected_icon=icon)
        self.assertEqual((fields['version'], fields['sequence']), (self.version, self.sequence))
        with self.assertRaisesRegex(ValueError, 'Unexpected app icon'):
            verify(self.data, self.public, expected_icon=b'different artwork')

class CompatibilityReleaseSecurity(ReleasePackageSecurity):
    version = '0.1.1'
    sequence = '1001'

class FeedbackReleaseSecurity(ReleasePackageSecurity):
    version = '0.1.2'
    sequence = '1002'

if __name__ == '__main__': unittest.main()
