#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Windows-capable native build using the SDK's checksum-pinned NBT toolchain.

No QNX SDP or shell is required. Implements the native flags from toolchain
1.3.0 and SDK 0ea6d572. For Linux, the upstream-derived Makefile is also provided.
All SDK sources remain unmodified. Link stubs do not prove car ABI compatibility.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import sys
import time
try:
    from .process import run as run_process
except ImportError:
    from process import run as run_process

ROOT = Path(__file__).resolve().parents[1]


def build(jobs=1, edition="basic"):
    if edition not in ("basic", "live", "diagnostics"): raise ValueError("Invalid edition")
    sdk = ROOT / 'reference/sdk'
    tc = ROOT / '.tools/nbt/nbt-toolchain-1.3.0'
    qnx = tc / 'armv7a-nbt/qnx'
    output = ROOT / 'build/native'
    output.mkdir(parents=True, exist_ok=True)
    exe = '.exe' if sys.platform == 'win32' else ''
    cc, cxx = (str(tc / ('bin/' + tool + exe)) for tool in ('clang', 'clang++'))
    common = ['--target=armv7a-none-eabi', '-marm', '-march=armv7-a', '-mfpu=neon',
              '-mfloat-abi=softfp', '-fno-short-enums', '-fPIC', '-femulated-tls',
              '-D__QNXNTO__', '-D__QNX__', '-D__unix__', '-D__unix', '-D__ELF__',
              '-D__ARM__', '-D__LITTLEENDIAN__', '-D_QNX_SOURCE',
              '-D_LIBCPP_HAS_NO_C11_ALIGNED_ALLOC', '-DEGL_NO_PLATFORM_SPECIFIC_TYPES',
              '-nostdlibinc', '-isystem', str(qnx / 'include'),
              '-I' + str(sdk / 'include'), '-I' + str(sdk / 'src'),
              '-I' + str(sdk / 'third_party/libretro-common/include'),
              '-I' + str(sdk / 'third_party/font8x8'),
              '-I' + str(sdk / 'third_party/EGL-Registry/api'),
              '-I' + str(sdk / 'third_party/OpenGL-Registry/api'),
              '-I' + str(sdk / 'ui/lvgl'), '-isystem', str(sdk / 'third_party/lvgl'),
              '-DLV_CONF_INCLUDE_SIMPLE', '-DLV_LVGL_H_INCLUDE_SIMPLE',
              '-O2', '-ffunction-sections', '-fdata-sections']
    sources = sorted(set(list((sdk / 'src').glob('*.cpp')) + list((sdk / 'src').glob('*.c')) +
                         list((sdk / 'src/readers').glob('*.cpp')) + list((sdk / 'ui').glob('*.cpp')) +
                         list((sdk / 'ui/fonts').glob('*.c')) + list((sdk / 'third_party/lvgl/src').rglob('*.c'))))
    if not (sdk / 'third_party/lvgl/lvgl.h').is_file():
        raise RuntimeError('Initialize SDK LVGL and Khronos submodules first')
    app_dir = ROOT / ('src/report' if edition == 'diagnostics' else 'src')
    app_sources = sorted(app_dir.glob('*.cpp'))
    app_headers = sorted(app_dir.glob('*.hpp'))
    if edition == 'diagnostics':
        app_sources.append(ROOT / 'src/core.cpp')
        app_headers.append(ROOT / 'src/core.hpp')
    stamp = hashlib.sha256(json.dumps(common).encode()).hexdigest()

    def compile_one(source):
        is_app = source in app_sources
        relative = source.relative_to(ROOT if is_app else sdk)
        obj = output / ('app-' + edition if is_app else 'sdk') / relative.with_suffix('.o')
        obj.parent.mkdir(parents=True, exist_ok=True)
        flags = list(common)
        if source.suffix == '.cpp':
            flags = ['-isystem', str(qnx / 'cxx/include/c++/v1')] + flags
            flags += ['-std=c++11', '-nostdinc++', '-fno-exceptions', '-fno-rtti']
        else:
            flags += ['-std=gnu99']
        flags += ['-Wall', '-Wextra', '-Werror'] if is_app else ['-w']
        if is_app: flags += ['-I' + str(ROOT / 'src'), '-DDRIVEMODE_LIVE=' + ('1' if edition == 'live' else '0')]
        command = [cxx if source.suffix == '.cpp' else cc, *flags, '-c', str(source), '-o', str(obj)]
        command_hash = hashlib.sha256(json.dumps(command).encode()).hexdigest()
        record = obj.with_suffix('.command')
        if edition == 'diagnostics' and is_app:
            for header in sorted(app_dir.glob('*.hpp')):
                command_hash += hashlib.sha256(header.read_bytes()).hexdigest()
        # Include hashes of every project/SDK header for correctness when edited.
        if obj.is_file() and record.is_file() and record.read_text() == stamp + command_hash and obj.stat().st_mtime >= source.stat().st_mtime:
            return obj
        for attempt in range(4):
            try:
                result = run_process(command, capture_output=True, text=True)
                # Windows can terminate a compiler process before it writes diagnostics.
                status = result.returncode & 0xFFFFFFFF
                if sys.platform == 'win32' and status in (0xC0000005, 0xC0000142) and attempt < 3:
                    time.sleep(0.25)
                    continue
                break
            except PermissionError as error:
                if attempt == 3:
                    raise RuntimeError(f'Cannot compile {source} using {command[0]}: {error}') from error
                time.sleep(0.25)
        if result.returncode:
            raise RuntimeError(f'{source}: compiler exit {result.returncode}\n{result.stderr}')
        record.write_text(stamp + command_hash)
        return obj

    print(f'Building {len(sources)} SDK and {len(app_sources)} app sources', flush=True)
    # Header edits invalidate cached objects as a group.
    header_digest = hashlib.sha256()
    for folder in [ROOT / 'src', sdk / 'include', sdk / 'src', sdk / 'ui', sdk / 'third_party/lvgl', qnx / 'include']:
        headers = folder.glob if folder == ROOT / 'src' else folder.rglob
        for header in sorted(headers('*.h')) + sorted(headers('*.hpp')):
            header_digest.update(str(header.relative_to(ROOT)).encode())
            header_digest.update(header.read_bytes())
    stamp += header_digest.hexdigest()
    if jobs == 1:
        sdk_objects = list(map(compile_one, sources))
        app_objects = list(map(compile_one, app_sources))
    else:
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            sdk_objects = list(pool.map(compile_one, sources))
            app_objects = list(pool.map(compile_one, app_sources))
    archive = output / 'libdrivemode-sdk.a'
    response = output / 'archive.rsp'
    response.write_text('\n'.join('"' + str(p).replace('\\', '/') + '"' for p in sdk_objects))
    archive.unlink(missing_ok=True)
    run_process([str(tc / ('bin/llvm-ar' + exe)), 'rcs', str(archive), '@' + str(response)], check=True)
    target = ROOT / f'build/nbt-drivemode-{edition}-native-unstripped'
    flags = ['--no-rosegment', '--disable-new-dtags', '--hash-style=both', '-z', 'norelro',
             '-z', 'max-page-size=4096', '--image-base=0x100000', '--eh-frame-hdr',
             '-e', '_start', '--gc-sections', '--build-id', '--target2=got-rel',
             '-L' + str(qnx / 'lib'), str(qnx / 'lib/crt1.o')]
    libs = [str(archive), str(qnx / 'cxx/lib/libc++.a'), str(qnx / 'cxx/lib/libc++abi.a'),
            str(qnx / 'cxx/lib/libunwind.a'), str(qnx / 'lib/libnbtqnx.a'), '-lc',
            str(qnx / 'lib/libclang_rt.builtins.a')]
    run_process([str(tc / ('bin/ld.lld' + exe)), *flags, *map(str, app_objects),
                    '--start-group', *libs, '--end-group',
                    '--dynamic-list=' + str(sdk / 'qnx/exports.list'),
                    '-lscreen', '-lEGL', '-lGLESv2', '-lsocket', '-lm', '-o', str(target)], check=True)
    run_process([str(tc / ('bin/llvm-strip' + exe)), '-o', str(ROOT / f'build/nbt-drivemode-{edition}-native'), str(target)], check=True)
    metadata = {
        'edition': edition,
        'sdk': (ROOT / 'release/sdk.ref').read_text().strip(),
        'toolchain': '1.3.0',
        'sources': {str(p.relative_to(ROOT)).replace('\\', '/'): hashlib.sha256(p.read_bytes()).hexdigest()
                    for p in app_sources + app_headers},
        'binary_sha256': hashlib.sha256((ROOT / f'build/nbt-drivemode-{edition}-native').read_bytes()).hexdigest(),
    }
    (ROOT / f'build/drivemode-{edition}-build.json').write_text(json.dumps(metadata, indent=2) + '\n')
    print(f'Built build/nbt-drivemode-{edition}-native')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=1)
    parser.add_argument('--edition', choices=['basic', 'live', 'diagnostics'], default='basic')
    args = parser.parse_args()
    build(args.jobs, args.edition)
