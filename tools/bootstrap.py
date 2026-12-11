#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Fetch pinned upstream sources and checksum-verified NBT toolchain into this project."""
from pathlib import Path
import hashlib
import io
import subprocess
import sys
import urllib.request
import zipfile
ROOT = Path(__file__).resolve().parents[1]
try:
    from .process import run
except ImportError:
    from process import run

PINS = [
    ('NBTFoundry/sdk', '0ea6d572efcde40a8f32a22d41b224fd50cd980b', 'reference/sdk'),
    ('NBTFoundry/manager', '83a597a385f740b68adea860f808ebd790b9a133', 'reference/manager'),
    ('lvgl/lvgl', '80ca777e37a2b176770726a02e07a6fb79ef0b39', 'reference/sdk/third_party/lvgl'),
    ('KhronosGroup/EGL-Registry', '00de6df1cc738a7a9e138680273363cde5345123', 'reference/sdk/third_party/EGL-Registry'),
    ('KhronosGroup/OpenGL-Registry', '6af574a14089ccfee87efe230ebcdd8742859813', 'reference/sdk/third_party/OpenGL-Registry'),
    ('dhepper/font8x8', '8e279d2d864e79128e96188a6b9526cfa3fbfef9', 'reference/sdk/third_party/font8x8'),
    ('libretro/libretro-common', 'd9597c359a5ca8399a4e244f816e7e975a92a2aa', 'reference/sdk/third_party/libretro-common'),
]


def fetch(repo, revision, relative):
    destination = ROOT / relative
    marker = destination / '.drivemode-revision'
    if marker.is_file() and marker.read_text().strip() == revision:
        print(relative, 'already fetched'); return
    if destination.exists() and any(destination.iterdir()):
        if (destination / '.git').exists():
            result = run(['git', '-C', str(destination), 'rev-parse', 'HEAD'], capture_output=True, text=True, check=True)
            if result.stdout.strip() == revision:
                print(relative, 'pinned git checkout'); return
        raise FileExistsError(f'{destination} exists without the expected pin; preserve it and use a clean source directory')
    data = urllib.request.urlopen(f'https://codeload.github.com/{repo}/zip/{revision}', timeout=60).read()
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        for entry in archive.infolist():
            parts = Path(entry.filename).parts[1:]
            if not parts or entry.is_dir(): continue
            if any(part in ('..', '') for part in parts) or Path(*parts).is_absolute():
                raise ValueError('Unsafe archive entry')
            target = destination.joinpath(*parts)
            if not target.resolve().is_relative_to(destination.resolve()): raise ValueError('Archive path escaped destination')
            target.parent.mkdir(parents=True, exist_ok=True)
            with target.open('xb') as f: f.write(archive.read(entry))
    marker.write_text(revision + '\n')
    print(relative, 'fetched', hashlib.sha256(data).hexdigest(), flush=True)


if __name__ == '__main__':
    for pin in PINS: fetch(*pin)
    run([sys.executable, str(ROOT / 'reference/sdk/tools/get_toolchain.py'), '1.3.0',
         str(ROOT / 'reference/sdk/module/toolchain.sha256'), str(ROOT / '.tools/nbt')], check=True)
