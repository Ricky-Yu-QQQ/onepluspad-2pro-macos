#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Materialize exact revisions from pr-check's local git stores."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from build import PINS, checkout

if __name__ == '__main__':
    name, store, dest = sys.argv[1:]
    checkout(Path(store).resolve(strict=True), PINS[name]['commit'], Path(dest).resolve(strict=True) / name)
