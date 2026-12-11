#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Run NBT Manager's official packager with local RSA signing via cryptography.

Generates an RSA-3072 developer key once, outside distributable sources.
Uses the upstream packager for format, validation and package generation.
"""
from pathlib import Path
import argparse
import hashlib
import importlib.util
import os
import shutil
import subprocess
import sys
from functools import partial
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/emulator'))
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa


def package(version='0.0.1', sequence=1, edition='basic'):
    if edition not in ('basic', 'live', 'diagnostics'): raise ValueError('Invalid edition')
    tools = ROOT / 'reference/manager/tools'
    sys.path.insert(0, str(tools))
    spec = importlib.util.spec_from_file_location('upstream_packager', tools / 'package.py')
    upstream = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(upstream)
    keypath = ROOT / '.tools/keys/drivemode-private.pem'
    keypath.parent.mkdir(parents=True, exist_ok=True)
    if keypath.exists():
        key = serialization.load_pem_private_key(keypath.read_bytes(), password=None)
    else:
        key = rsa.generate_private_key(public_exponent=65537, key_size=3072)
        with keypath.open('xb') as f:
            f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    if not isinstance(key, rsa.RSAPrivateKey) or key.key_size != 3072:
        raise ValueError('Expected an RSA-3072 private key')
    public = key.public_key()
    public_path = ROOT / 'release/developer-public.pem'
    public_path.write_bytes(public.public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
    fingerprint = hashlib.sha256(public.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)).hexdigest()
    output = ROOT / 'build' / f'drivemode-{edition}-{version}.nbt'
    if output.exists():
        raise FileExistsError(f'{output} already exists; choose a new version/sequence or remove this build explicitly')
    with_artwork = edition == 'diagnostics'
    if with_artwork and not shutil.which('zstd'):
        from compression import zstd

        def compress(source, output):
            source.seek(0)
            options = {zstd.CompressionParameter.compression_level: 19,
                       zstd.CompressionParameter.window_log: 23}
            with zstd.ZstdFile(output, 'w', options=options) as stream:
                shutil.copyfileobj(source, stream)

        upstream.zstd_compress = compress
    argv = [str(tools / 'package.py'), '@' + str(ROOT / f'release/{edition}.args'),
            '--version', version, '--sequence', str(sequence), '--key', str(keypath),
            '--compress', 'zstd' if with_artwork else 'none',
            '--output', str(output), str(ROOT / f'build/nbt-drivemode-{edition}-native')]
    original_run, original_argv = subprocess.run, sys.argv
    original_directory = Path.cwd()
    presentation_tempfile = upstream.presentation.tempfile

    def sign_only(command, *args, **kwargs):
        if command == ['openssl', 'dgst', '-sha256', '-sign', str(keypath)]:
            signature = key.sign(kwargs['input'], padding.PKCS1v15(), hashes.SHA256())
            return subprocess.CompletedProcess(command, 0, signature, b'')
        return original_run(command, *args, **kwargs)

    try:
        if with_artwork and sys.platform == 'win32':
            # The packager reopens the temporary name asset by path.
            upstream.presentation.tempfile = SimpleNamespace(NamedTemporaryFile=partial(
                presentation_tempfile.NamedTemporaryFile, delete_on_close=False))
        os.chdir(ROOT)
        upstream.subprocess.run = sign_only
        sys.argv = argv
        upstream.main()
    finally:
        upstream.presentation.tempfile = presentation_tempfile
        os.chdir(original_directory)
        subprocess.run, sys.argv = original_run, original_argv
    print('Developer key fingerprint:', ' '.join(fingerprint[i:i+4] for i in range(0, 16, 4)))
    print('Private key retained locally in .tools/keys; do not share it.')
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version', default='0.0.1')
    parser.add_argument('--sequence', type=int, default=1)
    parser.add_argument('--edition', choices=['basic', 'live', 'diagnostics'], default='basic')
    args = parser.parse_args()
    package(args.version, args.sequence, args.edition)
