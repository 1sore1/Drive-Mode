# SPDX-License-Identifier: MPL-2.0
"""Retry transient Windows process creation failures without changing commands."""
import subprocess
import time

def run(*args, **kwargs):
    for attempt in range(4):
        try:
            return subprocess.run(*args, **kwargs)
        except PermissionError:
            if attempt == 3: raise
            time.sleep(0.25)
