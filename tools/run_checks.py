#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Run available offline checks and record exact passes and skips."""
from pathlib import Path
import io
import json
import os
import sys
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.test_arm import run as arm_tests
from tools.check_release import check


def run():
    os.environ['NBT_SDK_DIR'] = str(ROOT / 'reference/sdk')
    os.environ['NBT_TOOLCHAIN'] = str(ROOT / '.tools/nbt/nbt-toolchain-1.3.0')
    arm = {'release_checks': arm_tests(False), 'ubsan_trap_checks': arm_tests(True)}
    packages = check()
    output = io.StringIO()
    suite = unittest.defaultTestLoader.discover(str(ROOT / 'tests'))
    result = unittest.TextTestRunner(stream=output, verbosity=2).run(suite)
    log = output.getvalue()
    (ROOT / 'build/test-results.txt').write_text(log, encoding='utf-8')
    print(log)
    forbidden_skips = [t.id() for t, _ in result.skipped if 'test_simulator' in t.id() or 'test_package_security' in t.id()]
    report = {'date': '2026-12-10', 'arm': arm, 'unittest': {'run': result.testsRun,
              'failures': len(result.failures), 'errors': len(result.errors),
              'skipped': [{'test': t.id(), 'reason': why} for t, why in result.skipped]},
              'packages': packages, 'passed': result.wasSuccessful() and not forbidden_skips}
    (ROOT / 'build/validation.json').write_text(json.dumps(report, indent=2) + '\n')
    if not report['passed']: raise SystemExit(1)


if __name__ == '__main__': run()
