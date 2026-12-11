#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Assemble the two tested packages, public key, source, licences and reports. Never includes private keys."""
from pathlib import Path
import hashlib
import json
import zipfile
ROOT = Path(__file__).resolve().parents[1]


def make():
    validation = json.loads((ROOT / 'build/validation.json').read_text())
    if not validation['passed']: raise ValueError('Validation did not pass')
    files = [ROOT / name for name in ['README.md', 'Makefile', 'LICENSE', 'DISCLAIMER.md', '.gitignore', 'requirements-test.txt']]
    for folder in ['src', 'tests', 'tools', 'docs', 'legal', 'LICENSES', 'release', 'preview', '.github']:
        files += [p for p in (ROOT / folder).rglob('*') if p.is_file() and '__pycache__' not in p.parts and p.suffix != '.pyc']
    binaries = ['drivemode-basic-0.0.1.nbt', 'drivemode-live-0.0.1.nbt', 'drivemode-simulator.elf',
                'validation.json', 'release-checks.json', 'test-results.txt',
                'drivemode-basic-build.json', 'drivemode-live-build.json']
    files += [ROOT / 'build' / name for name in binaries]
    files += sorted((ROOT / 'build').glob('car-log-analysis-*.json'))
    output = ROOT / 'dist/DriveMode-Basic-Live-0.0.1.zip'
    output.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(output, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(set(files)):
            relative = path.relative_to(ROOT).as_posix()
            if relative.startswith(('.tools/', 'reference/', '.git/')) or 'private.pem' in path.name or path.suffix in ('.key', '.p12'):
                raise ValueError(f'Forbidden bundle input: {relative}')
            if path.suffix == '.pem' and relative != 'release/developer-public.pem': raise ValueError('Unexpected key')
            archive.write(path, relative)
        checksums = ''.join(hashlib.sha256((ROOT / 'build' / name).read_bytes()).hexdigest() + '  build/' + name + '\n' for name in binaries)
        archive.writestr('SHA256SUMS.txt', checksums)
    secret = (ROOT / '.tools/keys/drivemode-private.pem').read_bytes()
    with zipfile.ZipFile(output) as archive:
        if archive.testzip() is not None: raise ValueError('Corrupted archive')
        for name in archive.namelist():
            if secret in archive.read(name): raise ValueError('Private key in archive')
        if not {'build/drivemode-basic-0.0.1.nbt', 'build/drivemode-live-0.0.1.nbt', 'release/developer-public.pem'}.issubset(archive.namelist()):
            raise ValueError('Missing install files')
    output.with_suffix('.sha256').write_text(hashlib.sha256(output.read_bytes()).hexdigest() + '  ' + output.name + '\n')
    print(output, output.stat().st_size, 'bytes; archive verified; private key excluded')


if __name__ == '__main__': make()
