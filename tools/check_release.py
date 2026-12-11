#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Verify binary/source metadata, package payloads, native ABI shape and no app constructors."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/emulator'))
try:
    from .verify_package import verify
except ImportError:
    from verify_package import verify
from elftools.elf.elffile import ELFFile


def check(editions=('basic', 'live'), version='0.0.1'):
    report = {}
    for edition in editions:
        app_dir = ROOT / ('src/report' if edition == 'diagnostics' else 'src')
        binary = ROOT / f'build/nbt-drivemode-{edition}-native'
        metadata = json.loads((ROOT / f'build/drivemode-{edition}-build.json').read_text())
        digest = hashlib.sha256(binary.read_bytes()).hexdigest()
        if digest != metadata['binary_sha256']: raise ValueError('Binary metadata mismatch')
        expected = {p.relative_to(ROOT).as_posix() for pattern in ('*.cpp', '*.hpp') for p in app_dir.glob(pattern)}
        if edition == 'diagnostics':
            expected.update(('src/core.cpp', 'src/core.hpp'))
        if set(metadata['sources']) != expected: raise ValueError('Incomplete source metadata')
        for name, recorded in metadata['sources'].items():
            if hashlib.sha256((ROOT / name).read_bytes()).hexdigest() != recorded:
                raise ValueError(f'Source changed since build: {name}')
        with binary.open('rb') as f:
            elf = ELFFile(f)
            if elf['e_machine'] != 'EM_ARM' or elf.elfclass != 32 or not elf.little_endian:
                raise ValueError('Not ARM32 little endian')
            if elf.get_section_by_name('.note.nbt') is not None: raise ValueError('Unexpected runner payload')
            dynamic = elf.get_section_by_name('.dynamic')
            libraries = sorted(t.needed for t in dynamic.iter_tags() if t.entry.d_tag == 'DT_NEEDED')
            if set(libraries) != {'libc.so.3', 'libscreen.so.1', 'libEGL.so.1', 'libGLESv2.so.1', 'libsocket.so.3', 'libm.so.2'}:
                raise ValueError(f'Unexpected library dependencies: {libraries}')
            if 'kdMain' not in {s.name for s in elf.get_section_by_name('.dynsym').iter_symbols()}:
                raise ValueError('Missing kdMain')
        for obj in (ROOT / f'build/native/app-{edition}').rglob('*.o'):
            with obj.open('rb') as f:
                elf = ELFFile(f)
                if any(s.name in ('.init_array', '.ctors') and s['sh_size'] for s in elf.iter_sections()):
                    raise ValueError(f'Unexpected static constructor: {obj}')
        path = ROOT / f'build/drivemode-{edition}-{version}.nbt'
        icon = (ROOT / 'release/icon.png').read_bytes() if edition == 'diagnostics' and version in (
            '0.0.17', '0.0.18', '0.0.19', '0.0.20', '0.1.0', '0.1.1', '0.1.2') else None
        fields = verify(path.read_bytes(), (ROOT / 'release/developer-public.pem').read_bytes(), expected_icon=icon)
        if fields['app'] != 'drivemode-' + edition or fields['sha256'] != digest:
            raise ValueError('Package is not the final binary')
        report[edition] = {'binary_sha256': digest, 'package_sha256': hashlib.sha256(path.read_bytes()).hexdigest(),
                           'libraries': libraries, 'source_match': True, 'native_shape': True,
                           'no_app_static_constructors': True, 'package_valid': True}
    name = 'diagnostics-release-checks.json' if editions == ('diagnostics',) else 'release-checks.json'
    (ROOT / 'build' / name).write_text(json.dumps(report, indent=2) + '\n')
    print('PASS: packages match final sources/binaries; signatures, permissions, native ABI shape and app constructors checked')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('editions', nargs='*')
    parser.add_argument('--version', default='0.0.1')
    args = parser.parse_args()
    check(tuple(args.editions) or ('basic', 'live'), args.version)
