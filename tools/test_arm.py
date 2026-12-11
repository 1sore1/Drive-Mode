#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Compile the actual C++ unit tests for ARM and execute under Unicorn.

This verifies parser/profile code, not QNX, graphics, sockets or a real ECU.
Dependencies: unicorn, pyelftools. The NBT toolchain is checksum-pinned by SDK.
"""
import argparse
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
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC


def run(sanitize=False):
    tc = ROOT / '.tools/nbt/nbt-toolchain-1.3.0'
    rt = tc / 'armv7a-nbt/aligned'
    exe = '.exe' if sys.platform == 'win32' else ''
    out = ROOT / 'build' / ('core-test-ubsan.elf' if sanitize else 'core-test.elf')
    out.parent.mkdir(exist_ok=True)
    flags = ['--target=armv7a-none-eabi', '-marm', '-march=armv7-a', '-mfpu=vfpv3-d16',
             '-mfloat-abi=softfp', '-mno-unaligned-access', '-ffreestanding', '-fno-builtin',
             '-std=c++11', '-O2', '-Wall', '-Wextra', '-Werror', '-fno-exceptions', '-fno-rtti',
             '-nostdlibinc', '-nostdinc++', '-isystem', str(rt / 'picolibc/include'),
             '-I' + str(ROOT / 'src'), '-I' + str(ROOT / 'tests'), '-I' + str(ROOT / 'reference/sdk/include'),
             '-ffunction-sections', '-fdata-sections', '-DDRIVEMODE_ARM_TEST']
    if sanitize:
        flags += ['-fsanitize=undefined', '-fsanitize-trap=undefined']
    objs = []
    for source in ['src/core.cpp', 'src/presentation.cpp', 'reference/sdk/ui/text.cpp', 'tests/core_test.cpp', 'tests/presentation_test.cpp', 'tests/arm_test_shim.cpp']:
        obj = out.parent / (Path(source).stem + ('-ubsan' if sanitize else '') + '.test.o')
        run_process([str(tc / ('bin/clang++' + exe)), *flags, '-c', str(ROOT / source), '-o', str(obj)], check=True)
        objs.append(str(obj))
    run_process([str(tc / ('bin/ld.lld' + exe)), '-static', '-e', 'main', '--gc-sections', '--image-base=0x100000',
                    *objs, str(rt / 'picolibc/lib/libc.a'), str(rt / 'builtins/libclang_rt.builtins.a'), '-o', str(out)], check=True)
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.mem_map(0x100000, 0x400000)
    uc.mem_map(0x800000, 0x200000)
    with out.open('rb') as f:
        elf = ELFFile(f)
        for segment in elf.iter_segments():
            if segment['p_type'] == 'PT_LOAD':
                uc.mem_write(segment['p_vaddr'], segment.data())
        symbols = {s.name: s['st_value'] for s in elf.get_section_by_name('.symtab').iter_symbols()}
        entry = elf['e_entry']
    uc.reg_write(UC_ARM_REG_SP, 0x9FF000)
    uc.reg_write(UC_ARM_REG_LR, 0x4FF000)
    uc.reg_write(UC_ARM_REG_C1_C0_2, 0xF00000)
    uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
    state = {'pass': False, 'failed': False, 'checks': 0, 'returned': False}

    def cstring(ptr):
        result = bytearray()
        for i in range(1024):
            b = uc.mem_read(ptr + i, 1)[0]
            if not b: break
            result.append(b)
        return result.decode(errors='replace')

    def hook(cpu, address, size, data):
        if address == symbols['printf']:
            fmt = cstring(cpu.reg_read(UC_ARM_REG_R0))
            if fmt.startswith('PASS:'):
                state['pass'] = True
                state['checks'] = cpu.reg_read(UC_ARM_REG_R1)
        elif address == symbols['fprintf']:
            state['failed'] = True
            print('FAIL line', cpu.reg_read(UC_ARM_REG_R2), cstring(cpu.reg_read(UC_ARM_REG_R3)))
        elif address == symbols['exit']:
            state['failed'] = True
            cpu.emu_stop()
        elif address == 0x4FF000:
            state['returned'] = True
            state['failed'] |= cpu.reg_read(UC_ARM_REG_R0) != 0
            cpu.emu_stop()
    uc.hook_add(UC_HOOK_CODE, hook)
    uc.emu_start(entry, 0x4FF004, timeout=30_000_000, count=10_000_000)
    if not state['returned'] or not state['pass'] or state['failed']:
        raise RuntimeError(f'ARM test did not pass: {state}, PC={uc.reg_read(UC_ARM_REG_PC):x}')
    print(f"ARM {'UBSan traps' if sanitize else 'release'}: PASS, {state['checks']} checks")
    return state['checks']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    run(parser.parse_args().sanitize)
