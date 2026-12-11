#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Compile and execute the real Basic/Live C++ presentation under ARM emulation.

No JavaScript copy of the drive logic, no QNX OS, no automotive connection.
"""
from pathlib import Path
import subprocess
try:
    from .process import run as run_process
except ImportError:
    from process import run as run_process
import sys
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/emulator'))
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC

EXPORTS = ['init', 'choose', 'dismiss', 'title', 'status', 'line', 'count', 'item', 'value', 'dialog_title', 'dialog_text']


def build():
    tc = ROOT / '.tools/nbt/nbt-toolchain-1.3.0'
    rt = tc / 'armv7a-nbt/aligned'
    exe = '.exe' if sys.platform == 'win32' else ''
    flags = ['--target=armv7a-none-eabi', '-marm', '-march=armv7-a', '-mfpu=vfpv3-d16',
             '-mfloat-abi=softfp', '-mno-unaligned-access', '-ffreestanding', '-fno-builtin',
             '-std=c++11', '-O2', '-Wall', '-Wextra', '-Werror', '-fno-exceptions', '-fno-rtti',
             '-nostdlibinc', '-nostdinc++', '-isystem', str(rt / 'picolibc/include'),
             '-I' + str(ROOT / 'src'), '-I' + str(ROOT / 'reference/sdk/include'),
             '-ffunction-sections', '-fdata-sections']
    objs = []
    (ROOT / 'build').mkdir(exist_ok=True)
    for source in ['src/core.cpp', 'src/presentation.cpp', 'reference/sdk/ui/text.cpp', 'tests/arm_test_shim.cpp', 'tests/simulator_bridge.cpp']:
        obj = ROOT / 'build' / (Path(source).stem + '.sim.o')
        run_process([str(tc / ('bin/clang++' + exe)), *flags, '-c', str(ROOT / source), '-o', str(obj)], check=True)
        objs.append(str(obj))
    run_process([str(tc / ('bin/ld.lld' + exe)), '-static', '-e', 'main', '--gc-sections', '--image-base=0x100000',
                    *['--undefined=bridge_' + name for name in EXPORTS], *objs,
                    str(rt / 'picolibc/lib/libc.a'), str(rt / 'builtins/libclang_rt.builtins.a'),
                    '-o', str(ROOT / 'build/drivemode-simulator.elf')], check=True)


class Simulator:
    def __init__(self):
        self.uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.uc.mem_map(0x100000, 0x400000)
        self.uc.mem_map(0x800000, 0x200000)
        with (ROOT / 'build/drivemode-simulator.elf').open('rb') as f:
            elf = ELFFile(f)
            for segment in elf.iter_segments():
                if segment['p_type'] == 'PT_LOAD': self.uc.mem_write(segment['p_vaddr'], segment.data())
            self.symbols = {s.name: s['st_value'] for s in elf.get_section_by_name('.symtab').iter_symbols()}
        self.uc.reg_write(UC_ARM_REG_C1_C0_2, 0xF00000)
        self.uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
        self.reset('basic')

    def call(self, name, *args):
        self.uc.reg_write(UC_ARM_REG_SP, 0x9FF000)
        self.uc.reg_write(UC_ARM_REG_LR, 0x4FF000)
        for reg, value in zip([UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3], args):
            self.uc.reg_write(reg, value)
        self.uc.emu_start(self.symbols['bridge_' + name], 0x4FF000, timeout=1_000_000, count=1_000_000)
        if self.uc.reg_read(UC_ARM_REG_PC) != 0x4FF000:
            raise RuntimeError('ARM operation did not return within the execution limit')
        return self.uc.reg_read(UC_ARM_REG_R0)

    def text(self, name, *args):
        pointer = self.call(name, *args)
        if not pointer: return ''
        data = bytearray()
        for i in range(1024):
            value = self.uc.mem_read(pointer + i, 1)[0]
            if not value: return data.decode('utf-8')
            data.append(value)
        raise ValueError('Unterminated UI text')

    def reset(self, edition, demo=True):
        if edition not in ('basic', 'live'): raise ValueError('Invalid edition')
        self.edition = edition
        self.call('init', int(edition == 'live'))
        if demo: self.call('choose', 3 if edition == 'basic' else 6)
        return self.state()

    def state(self):
        count = self.call('count')
        if count > 9: raise ValueError('Invalid UI item count')
        return {'edition': self.edition, 'title': self.text('title'), 'status': self.text('status'),
                'lines': [self.text('line', i) for i in range(4)],
                'items': [{'text': self.text('item', i), 'value': self.text('value', i), 'index': i} for i in range(count)],
                'dialog': {'title': self.text('dialog_title'), 'text': self.text('dialog_text')}}

    def choose(self, index):
        if not isinstance(index, int) or not 0 <= index < 9: raise ValueError('Invalid action')
        self.call('choose', index)
        return self.state()

    def dismiss(self):
        self.call('dismiss')
        return self.state()


if __name__ == '__main__':
    build()
    import json
    simulator = Simulator()
    print(json.dumps(simulator.state(), indent=2))
