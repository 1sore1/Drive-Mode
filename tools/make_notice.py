#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Writes legal/NOTICE.txt: the notices the application's package carries.

Ours (MPL-2.0), the third-party notices of the NBT App SDK it links
(NBT_SDK_DIR, default ../sdk), and picolibc, which the NBT toolchain's
runtime links statically (NBT_TOOLCHAIN, default the SDK's installed
release). Add to `parts` the licence and the notices of what the application
bundles (an upstream project, a library), read from the submodule's own
files, never retyped. Run again (`make notice`) when a dependency, the SDK or
the toolchain changes; with --check (`make test`), fails when the file is out
of date.
"""
import os
import importlib.util
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SDK = Path(os.environ.get("NBT_SDK_DIR", ROOT.parent / "sdk"))
RULE = "\n" + "=" * 72 + "\n\n"

HEADER = """DriveMode

DriveMode experimental monitor, based on NBTFoundry/template.
Template copyright (c) 2026 Fabien Poussin.
DriveMode additions: MPL-2.0. SDK and UI kit: see notices below.
This software comes WITHOUT ANY WARRANTY, to the extent permitted by law.
Source: supplied with this distribution; see README.md.
Not affiliated with BMW AG or xAutomotive. QNX is a trademark of BlackBerry Limited.
When redistributing binaries, include applicable notices and the required source.
"""


def toolchain() -> Path:
    if os.environ.get("NBT_TOOLCHAIN"):
        return Path(os.environ["NBT_TOOLCHAIN"])
    version = re.search(r"^NBT_TOOLCHAIN_VERSION := (\S+)", (SDK / "module/flags.mk").read_text(), re.M)
    return SDK / "toolchain" / f"nbt-toolchain-{version.group(1)}"


def main():
    runtime = toolchain() / "share/licenses/llvm-project"
    if not runtime.is_dir():
        sys.exit(f"no LLVM runtime notices in {runtime}: run make toolchain in the SDK or set NBT_TOOLCHAIN")
    spec = importlib.util.spec_from_file_location("sdk_notices", SDK / "tools/third_party_notices.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    sdk_notices = ("\n\n" + "=" * 72 + "\n\n").join(module.sections()) + "\n"
    parts = [
        HEADER,
        "Head-unit risk and disclaimer\n\n" + (ROOT / "DISCLAIMER.md").read_text().split("\n", 2)[2],
        "MPL-2.0: this application and the NBT App SDK (https://github.com/NBTFoundry/sdk)\n\n"
        + (ROOT / "LICENSES/MPL-2.0.txt").read_text(),
        sdk_notices,
        "iDriveDeck: diagnostic reference, MIT\n\n" + (ROOT / "LICENSES/iDriveDeck-MIT.txt").read_text(),
        "LLVM compiler-rt, libc++, libc++abi and libunwind: native toolchain runtime\n\n"
        + RULE.join((runtime / component / "LICENSE.TXT").read_text() for component in
                    ["compiler-rt", "libcxx", "libcxxabi", "libunwind"]),
        "picolibc: used only by the distributed ARM simulation/test binary, not the native car application\n\n"
        + (toolchain() / "share/licenses/picolibc/COPYING.picolibc").read_text()
        + RULE + (toolchain() / "share/licenses/picolibc/COPYING.NEWLIB").read_text(),
    ]
    text = "\n\n" + RULE.join(p.rstrip("\n") + "\n" for p in parts)
    out = ROOT / "legal/NOTICE.txt"
    if "--check" in sys.argv:
        if not out.exists() or out.read_text() != text:
            sys.exit("legal/NOTICE.txt is out of date: run make notice")
        return
    out.parent.mkdir(exist_ok=True)
    out.write_text(text)
    print(f"legal/NOTICE.txt: {len(parts)} sections")


if __name__ == "__main__":
    main()
