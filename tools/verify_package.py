#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Independent local verification of a Drive Mode NBT package.

Checks signature, lengths, payload hash, ARM ELF header and diagnostic policy.
Does not replace NBT Manager's on-car verifier or validate car compatibility.
"""
from pathlib import Path
import hashlib
import io
import struct
import sys
import tarfile
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/emulator'))
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding


def unpack_frame(data, size, maximum):
    from compression import zstd

    if not 0 < size <= maximum:
        raise ValueError('Invalid decompressed size')
    decoder = zstd.ZstdDecompressor(options={zstd.DecompressionParameter.window_log_max: 23})
    result = decoder.decompress(data, max_length=size + 1)
    if len(result) != size or not decoder.eof or decoder.unused_data:
        raise ValueError('Invalid zstd frame')
    return result


def verify(data, public_pem, expected_icon=None):
    if len(data) < 24:
        raise ValueError('Truncated header')
    magic, manifest_size, signature_size, payload_size = struct.unpack('>8sIIQ', data[:24])
    if magic not in (b'NBTMGR1\n', b'NBTMGR2\n') or not 0 < manifest_size <= 2048 or signature_size != 384:
        raise ValueError('Invalid package header')
    split = 24 + manifest_size
    if len(data) != split + signature_size + payload_size or not 0 < payload_size <= 64 * 1024 * 1024:
        raise ValueError('Invalid package length')
    public = serialization.load_pem_public_key(public_pem)
    public.verify(data[split:split + signature_size], data[:split], padding.PKCS1v15(), hashes.SHA256())
    manifest = data[24:split].decode('ascii')
    fields = {}
    for line in manifest.splitlines():
        key, value = line.split('=', 1)
        if key in fields and key not in ('property', 'text', 'setting'):
            raise ValueError('Duplicate manifest field')
        fields[key] = value
    payload = data[split + signature_size:]
    if magic == b'NBTMGR2\n':
        if str(len(payload)) != fields['stored_size'] or hashlib.sha256(payload).hexdigest() != fields['stored_sha256']:
            raise ValueError('Stored payload hash mismatch')
        executable_end = int(fields['executable_stored'])
        if not 0 < executable_end < len(payload):
            raise ValueError('Invalid asset archive offset')
        assets = unpack_frame(payload[executable_end:], int(fields['assets_size']), 256 * 1024 * 1024)
        if hashlib.sha256(assets).hexdigest() != fields['assets_sha256']:
            raise ValueError('Asset archive hash mismatch')
        with tarfile.open(fileobj=io.BytesIO(assets), mode='r:') as archive:
            files = archive.getmembers()
            if [entry.name for entry in files] != ['nbt/icon.png', 'nbt/name.txt'] or not all(
                    entry.isfile() for entry in files):
                raise ValueError('Unexpected presentation assets')
            icon = archive.extractfile(files[0]).read()
            if not icon.startswith(b'\x89PNG\r\n\x1a\n') or (expected_icon is not None and icon != expected_icon):
                raise ValueError('Unexpected app icon')
            if archive.extractfile(files[1]).read() != b'Drive Mode\n':
                raise ValueError('Unexpected display name')
        payload = unpack_frame(payload[:executable_end], int(fields['size']), 64 * 1024 * 1024)
    elif expected_icon is not None:
        raise ValueError('Missing presentation assets')
    if str(len(payload)) != fields['size'] or hashlib.sha256(payload).hexdigest() != fields['sha256']:
        raise ValueError('Payload hash mismatch')
    policies = {'drivemode-basic': '19:read,29:read', 'drivemode-live': '19:read,29:read',
                'drivemode-diagnostics': '19:read+codes,29:read+codes'}
    if fields['app'] not in policies or fields['compat'] != 'nbt_6.5_armv7' or fields['platform'] != 'qnx6.5-armv7le':
        raise ValueError('Wrong application or platform')
    expected_policy = policies[fields['app']]
    if fields['app'] == 'drivemode-diagnostics' and fields.get('version') in ('0.0.5', '0.0.6'):
        expected_policy = '12:read,18:read,19:read+codes,29:read+codes+control'
    if fields['app'] == 'drivemode-diagnostics' and fields.get('version') in tuple(
            f'0.0.{patch}' for patch in range(7, 21)):
        expected_policy = '12:read,18:read,19:read+codes,29:read+codes+control+drive'
    release_sequences = {'0.1.0': '1000', '0.1.1': '1001', '0.1.2': '1002'}
    if fields['app'] == 'drivemode-diagnostics' and fields.get('version') in release_sequences:
        if magic != b'NBTMGR2\n' or fields['sequence'] != release_sequences[fields['version']]:
            raise ValueError('Wrong release format or sequence')
        expected_policy = '12:read,18:read,19:read+codes,29:read+codes+control+drive'
    if fields['app'] == 'drivemode-diagnostics' and fields.get('version') == '0.0.6':
        properties = fields.get('bridge-cds', '').split(',')
        if 'driving.speedActual' not in properties:
            raise ValueError('AWD probe needs the manager speed subscription')
    if fields['bridge-diag'] != expected_policy or 'runner' in fields.get('bridge-uses', '').split(','):
        raise ValueError('Wrong diagnostic permissions / form')
    if len(payload) < 52 or payload[:7] != b'\x7fELF\x01\x01\x01' or payload[18:20] != b'\x28\x00':
        raise ValueError('Payload is not a little-endian 32-bit ARM ELF')
    return fields


if __name__ == '__main__':
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'build/drivemode-basic-0.0.1.nbt'
    fields = verify(path.read_bytes(), (ROOT / 'release/developer-public.pem').read_bytes())
    print(f"PASS: signature, payload hash, native ARM ELF, diagnostic policy; version {fields['version']}")
